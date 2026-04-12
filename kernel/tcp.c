/*
 * tcp.c - Minimal TCP server-side state machine + socket API.
 *
 * NTCB-entry pool, BSD-style accept that returns a new fd backed
 * by a connection TCB while the listener stays open. Server-only
 * (no SACK, no Nagle, no PAWS, no out-of-order reassembly, no
 * fragmentation, no retransmit timer yet -- that's the next
 * follow-on). Active open via tcp_socket_connect for clients.
 *
 * State machine: LISTEN → SYN_RCVD → ESTABLISHED → CLOSE_WAIT →
 * LAST_ACK → CLOSED. Active open adds CLOSED → SYN_SENT →
 * ESTABLISHED. Connection TCBs are freed back to the pool when
 * they reach CLOSED; listener TCBs are freed when their fd closes.
 *
 * Demultiplexing: inbound segments first try a 5-tuple match
 * against the established connection set. If none matches, a SYN
 * to a port we're listening on allocates a new connection TCB,
 * sends SYN+ACK, and parents it to the listener so the eventual
 * ESTABLISHED transition pushes it onto the listener's accept
 * queue.
 */

#include "types.h"
#include "x86.h"
#include "string.h"
#include "printf.h"
#include "klog.h"
#include "proc.h"
#include "timer.h"
#include "net.h"

enum tcp_state {
    TCP_CLOSED,
    TCP_LISTEN,
    TCP_SYN_SENT,
    TCP_SYN_RCVD,
    TCP_ESTABLISHED,
    TCP_CLOSE_WAIT,
    TCP_LAST_ACK,
};

#define NTCB         16
#define TX_BUF_SIZE  8192
#define RX_BUF_SIZE  8192
#define ACCEPT_Q_SIZE 8

/* Retransmit slot per TCB. We track at most one in-flight segment
 * (the most recently sent one with data, SYN or FIN) and resend it
 * if no ACK has arrived by the deadline. Doubling backoff up to a
 * fixed retry cap, after which we abort the connection. */
#define RT_SEG_MAX      1500
#define RTO_INITIAL_MS  1000      /* RFC 6298 §2.1 default */
#define RT_MAX_ATTEMPTS 6

struct tcb {
    enum tcp_state state;
    int     in_use;
    uint16  local_port;
    uint32  remote_ip;
    uint16  remote_port;

    uint32  iss;
    uint32  snd_una;
    uint32  snd_nxt;
    uint32  snd_wnd;
    uint32  irs;
    uint32  rcv_nxt;

    uint8   tx_buf[TX_BUF_SIZE];
    int     tx_len;
    uint8   rx_buf[RX_BUF_SIZE];
    int     rx_len;

    int     peer_closed;

    /* Retransmit slot. */
    int     rt_pending;
    uint8   rt_flags;
    uint32  rt_seq;
    int     rt_len;
    uint8   rt_buf[RT_SEG_MAX];
    uint32  rt_deadline_us;
    int     rt_attempts;

    /* For connection TCBs spawned by a listener: pointer back to
     * the listener so we know whose accept queue to wake. NULL for
     * listener TCBs themselves and for active-open TCBs. */
    struct tcb *parent;

    /* For listener TCBs: queue of ESTABLISHED connection TCBs
     * waiting for accept(). Indexed mod ACCEPT_Q_SIZE. */
    struct tcb *accept_q[ACCEPT_Q_SIZE];
    int     accept_q_head;
    int     accept_q_tail;

    /* If nonzero, 0x03 (Ctrl-C) in the rx stream delivers SIGINT
     * to this pid instead of being returned as data. Used by the
     * shell to make Ctrl-C work over telnet sessions. */
    int     tty_pid;
};

static struct tcb tcb_pool[NTCB];

uint32 tcp_pool_bytes(void) { return (uint32)sizeof(tcb_pool); }

/* ---- TCB pool ------------------------------------------------- */

static struct tcb *tcb_alloc(void)
{
    for (int i = 0; i < NTCB; i++) {
        if (!tcb_pool[i].in_use) {
            struct tcb *t = &tcb_pool[i];
            memset(t, 0, sizeof(*t));
            t->in_use = 1;
            t->state  = TCP_CLOSED;
            return t;
        }
    }
    return 0;
}

static void tcb_free(struct tcb *t)
{
    if (!t || !t->in_use)
        return;
    /* Wake anyone blocked on this TCB so they bail out cleanly. */
    wakeup(&t->state);
    wakeup(&t->rx_buf);
    wakeup(&t->tx_buf);
    wakeup(&t->accept_q);
    t->in_use = 0;
    t->state  = TCP_CLOSED;
}

/* Find an existing connection TCB matching the 5-tuple of an
 * inbound segment. Skips listeners. */
static struct tcb *find_connection(uint16 local_port,
                                   uint32 remote_ip, uint16 remote_port)
{
    for (int i = 0; i < NTCB; i++) {
        struct tcb *t = &tcb_pool[i];
        if (!t->in_use) continue;
        if (t->state == TCP_LISTEN || t->state == TCP_CLOSED) continue;
        if (t->local_port == local_port &&
            t->remote_ip  == remote_ip  &&
            t->remote_port == remote_port)
            return t;
    }
    return 0;
}

/* Find a listener TCB on a given local port. */
static struct tcb *find_listener(uint16 local_port)
{
    for (int i = 0; i < NTCB; i++) {
        struct tcb *t = &tcb_pool[i];
        if (t->in_use && t->state == TCP_LISTEN &&
            t->local_port == local_port)
            return t;
    }
    return 0;
}

/* ---- Checksum (TCP pseudo-header + segment) ------------------- */

static uint16 tcp_checksum(struct tcp_hdr *th, int seg_len,
                           uint32 src_ip, uint32 dst_ip)
{
    uint32 sum = 0;
    uint8 ph[12];
    ph[0] = (src_ip >> 24) & 0xFF;
    ph[1] = (src_ip >> 16) & 0xFF;
    ph[2] = (src_ip >>  8) & 0xFF;
    ph[3] =  src_ip        & 0xFF;
    ph[4] = (dst_ip >> 24) & 0xFF;
    ph[5] = (dst_ip >> 16) & 0xFF;
    ph[6] = (dst_ip >>  8) & 0xFF;
    ph[7] =  dst_ip        & 0xFF;
    ph[8] = 0;
    ph[9] = IP_PROTO_TCP;
    ph[10] = (seg_len >> 8) & 0xFF;
    ph[11] =  seg_len       & 0xFF;

    for (int i = 0; i < 12; i += 2)
        sum += ((uint16)ph[i] << 8) | ph[i + 1];

    const uint8 *p = (const uint8 *)th;
    int len = seg_len;
    while (len > 1) {
        sum += ((uint16)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len > 0)
        sum += (uint16)p[0] << 8;

    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return htons((uint16)~sum);
}

/* ---- Send ------------------------------------------------------ */

/* Build a TCP header into a pbuf and ship it via ip_output. seq is
 * the sequence number to put on the wire -- for fresh sends this is
 * t->snd_nxt; for retransmits the caller passes the saved rt_seq. */
static void tcp_emit(struct tcb *t, uint32 seq, uint8 flags,
                     const void *data, int data_len)
{
    static struct pbuf p;
    pbuf_reset_for_tx(&p);

    struct tcp_hdr *th = (struct tcp_hdr *)pbuf_push(&p, sizeof(*th));
    if (data_len > 0) {
        uint8 *payload = pbuf_extend(&p, data_len);
        memmove(payload, data, data_len);
    }

    th->src_port = htons(t->local_port);
    th->dst_port = htons(t->remote_port);
    th->seq      = htonl(seq);
    th->ack      = htonl(t->rcv_nxt);
    th->data_off = (5u << 4);
    th->flags    = flags;
    th->window   = htons(RX_BUF_SIZE - t->rx_len);
    th->checksum = 0;
    th->urgent   = 0;

    int seg_len = (int)sizeof(*th) + data_len;
    th->checksum = tcp_checksum(th, seg_len, OUR_IP, t->remote_ip);

    ip_output(&p, t->remote_ip, IP_PROTO_TCP);
}

static void tcp_send(struct tcb *t, uint8 flags, const void *data, int data_len)
{
    uint32 seq = t->snd_nxt;
    tcp_emit(t, seq, flags, data, data_len);

    /* Arm the retransmit slot for any segment that consumes a
     * sequence number (SYN, FIN, or data). Pure ACKs aren't
     * retransmitted -- we'll send a fresh ACK on the next event. */
    int needs_rt = (flags & (TCP_SYN | TCP_FIN)) || data_len > 0;
    if (needs_rt) {
        t->rt_pending     = 1;
        t->rt_flags       = flags;
        t->rt_seq         = seq;
        t->rt_len         = data_len;
        if (data_len > 0 && data_len <= RT_SEG_MAX)
            memmove(t->rt_buf, data, data_len);
        else if (data_len > RT_SEG_MAX)
            t->rt_len = RT_SEG_MAX;     /* truncate (shouldn't happen) */
        t->rt_deadline_us = uptime_us() + (uint32)RTO_INITIAL_MS * 1000u;
        t->rt_attempts    = 0;
    }

    if (flags & TCP_SYN) t->snd_nxt++;
    if (flags & TCP_FIN) t->snd_nxt++;
    t->snd_nxt += data_len;
}

static void tcp_resend(struct tcb *t)
{
    if (!t->rt_pending)
        return;
    tcp_emit(t, t->rt_seq, t->rt_flags, t->rt_buf, t->rt_len);
    klog("tcp", "retransmit (attempt %d, seq %u, len %d, flags 0x%x)",
           t->rt_attempts + 1, t->rt_seq, t->rt_len, t->rt_flags);
}

/* Called from the timer IRQ at ~10 Hz. Walks all TCBs and resends
 * the in-flight segment of any whose deadline has passed. After
 * RT_MAX_ATTEMPTS the connection is declared dead and the TCB is
 * freed (waking any blocked socket calls). */
void tcp_tick(void)
{
    uint32 now = uptime_us();
    for (int i = 0; i < NTCB; i++) {
        struct tcb *t = &tcb_pool[i];
        if (!t->in_use || !t->rt_pending)
            continue;
        if ((int32)(now - t->rt_deadline_us) < 0)
            continue;

        if (t->rt_attempts >= RT_MAX_ATTEMPTS) {
            klog("tcp", "giving up on connection (max retries)");
            tcb_free(t);
            continue;
        }

        tcp_resend(t);
        t->rt_attempts++;

        /* Doubling backoff: 200ms, 400ms, 800ms, 1.6s, 3.2s, 6.4s. */
        uint32 backoff_ms = (uint32)RTO_INITIAL_MS << t->rt_attempts;
        t->rt_deadline_us = now + backoff_ms * 1000u;
    }
}

static void tcp_clear_rt(struct tcb *t)
{
    t->rt_pending  = 0;
    t->rt_flags    = 0;
    t->rt_len      = 0;
    t->rt_attempts = 0;
    wakeup(&t->tx_buf);  /* unblock flush waiting for ACK */
}

/* Flush pending TX data. When called from process context (curproc
 * != NULL), waits for any in-flight retransmit to be ACK'd first so
 * we don't overwrite the single retransmit slot. When called from
 * IRQ context (tcp_input), sends immediately -- the retransmit slot
 * may be overwritten, but that's better than panicking on sleep. */
static void tcp_flush_tx(struct tcb *t)
{
    if (t->state != TCP_ESTABLISHED && t->state != TCP_CLOSE_WAIT)
        return;
    if (t->tx_len == 0)
        return;
    if (curproc) {
        while (t->rt_pending) {
            if (t->state != TCP_ESTABLISHED && t->state != TCP_CLOSE_WAIT)
                return;
            if (curproc->killed || curproc->pending_sig)
                return;
            sleep(&t->tx_buf);
        }
    }
    tcp_send(t, TCP_ACK | TCP_PSH, t->tx_buf, t->tx_len);
    t->tx_len = 0;
    wakeup(&t->tx_buf);
}

/* ---- Init ----------------------------------------------------- */

void tcp_init(void)
{
    memset(tcb_pool, 0, sizeof(tcb_pool));
}

/* ---- Input dispatch ------------------------------------------- */

void tcp_input(struct pbuf *p, uint32 src_ip)
{
    if (p->len < (int)sizeof(struct tcp_hdr))
        return;

    struct tcp_hdr *th = (struct tcp_hdr *)pbuf_payload(p);

    uint16 want = th->checksum;
    th->checksum = 0;
    uint16 got = tcp_checksum(th, p->len, src_ip, OUR_IP);
    th->checksum = want;
    if (got != want) {
        klog("tcp", "bad checksum want=%x got=%x", want, got);
        return;
    }

    int hlen = (th->data_off >> 4) * 4;
    if (hlen < 20 || p->len < hlen)
        return;

    uint16 src_port = ntohs(th->src_port);
    uint16 dst_port = ntohs(th->dst_port);
    uint32 seq      = ntohl(th->seq);
    uint32 ack      = ntohl(th->ack);
    uint8  flags    = th->flags;
    int    data_len = p->len - hlen;
    const uint8 *data = (const uint8 *)th + hlen;

    /* 5-tuple lookup first. */
    struct tcb *t = find_connection(dst_port, src_ip, src_port);

    /* No matching connection -- maybe a SYN to a listener. */
    if (!t) {
        if ((flags & TCP_SYN) && !(flags & TCP_ACK)) {
            struct tcb *l = find_listener(dst_port);
            if (!l)
                return;     /* nothing listening */
            t = tcb_alloc();
            if (!t) {
                klog("tcp", "SYN drop, TCB pool full");
                return;
            }
            t->local_port  = dst_port;
            t->remote_ip   = src_ip;
            t->remote_port = src_port;
            t->parent      = l;
            t->state       = TCP_LISTEN;     /* will go SYN_RCVD below */
        } else {
            return;     /* stray packet, drop */
        }
    }

    if (flags & TCP_RST) {
        klog("tcp", "RST received");
        if (t->parent)
            tcb_free(t);
        else if (t->state != TCP_LISTEN)
            tcb_free(t);
        return;
    }

    switch (t->state) {

    case TCP_LISTEN: {
        /* Reached only via the synthetic LISTEN→SYN_RCVD path
         * just above (we never reach here for the listener TCB
         * itself, because we don't put listeners in the 5-tuple
         * lookup result). */
        if (!(flags & TCP_SYN))
            return;
        t->irs         = seq;
        t->rcv_nxt     = seq + 1;
        t->iss         = 0x12345678;
        t->snd_una     = t->iss;
        t->snd_nxt     = t->iss;
        t->snd_wnd     = ntohs(th->window);

        klog("tcp", "SYN from %d.%d.%d.%d:%d (parent listener port %d)",
               (src_ip >> 24) & 0xFF, (src_ip >> 16) & 0xFF,
               (src_ip >>  8) & 0xFF,  src_ip        & 0xFF,
               src_port, dst_port);

        tcp_send(t, TCP_SYN | TCP_ACK, 0, 0);
        t->state = TCP_SYN_RCVD;
        return;
    }

    case TCP_SYN_SENT: {
        if (!((flags & TCP_SYN) && (flags & TCP_ACK)))
            return;
        if (ack != t->snd_nxt)
            return;
        t->irs     = seq;
        t->rcv_nxt = seq + 1;
        t->snd_una = ack;
        t->snd_wnd = ntohs(th->window);
        t->state   = TCP_ESTABLISHED;
        tcp_clear_rt(t);    /* SYN was acked */
        klog("tcp", "SYN+ACK received, ESTABLISHED");
        tcp_send(t, TCP_ACK, 0, 0);
        wakeup(&t->state);
        return;
    }

    case TCP_SYN_RCVD: {
        if (!(flags & TCP_ACK))
            return;
        if (ack != t->snd_nxt)
            return;
        t->snd_una = ack;
        t->snd_wnd = ntohs(th->window);
        t->state   = TCP_ESTABLISHED;
        tcp_clear_rt(t);    /* SYN+ACK was acked */
        klog("tcp", "ESTABLISHED");

        if (t->parent) {
            /* Push to parent's accept queue and wake the listener. */
            struct tcb *l = t->parent;
            int next = (l->accept_q_head + 1) % ACCEPT_Q_SIZE;
            if (next == l->accept_q_tail) {
                klog("tcp", "accept queue full, dropping connection");
                tcb_free(t);
                return;
            }
            l->accept_q[l->accept_q_head] = t;
            l->accept_q_head = next;
            wakeup(&l->accept_q);
        } else {
            wakeup(&t->state);
        }

        if (data_len == 0 && !(flags & TCP_FIN))
            return;
    }
    /* fall through */

    case TCP_ESTABLISHED:
    case TCP_CLOSE_WAIT: {
        if (flags & TCP_ACK) {
            if ((int32)(ack - t->snd_una) > 0 &&
                (int32)(ack - t->snd_nxt) <= 0) {
                t->snd_una = ack;
            }
            t->snd_wnd = ntohs(th->window);

            /* If this ACK covers the whole in-flight segment,
               clear the retransmit slot. */
            if (t->rt_pending) {
                uint32 rt_end = t->rt_seq + t->rt_len;
                if (t->rt_flags & TCP_SYN) rt_end++;
                if (t->rt_flags & TCP_FIN) rt_end++;
                if ((int32)(ack - rt_end) >= 0)
                    tcp_clear_rt(t);
            }
        }

        if (data_len > 0 && t->state == TCP_ESTABLISHED &&
            seq == t->rcv_nxt) {
            int copy = data_len;
            if (copy > RX_BUF_SIZE - t->rx_len)
                copy = RX_BUF_SIZE - t->rx_len;
            /* For tty sockets: intercept Ctrl-C (0x03) and strip
               telnet IAC sequences (0xFF ...) so they don't appear
               as garbage to the shell. */
            if (t->tty_pid > 0) {
                int out = 0;
                for (int i = 0; i < copy; i++) {
                    uint8 ch = (uint8)data[i];
                    if (ch == 0x03) {
                        sendsig(t->tty_pid, SIGINT);
                    } else if (ch == 0xFF && i + 1 < copy) {
                        /* IAC byte -- skip the command.
                           WILL/WONT/DO/DONT = 3 bytes total.
                           SB = variable (skip to IAC SE). */
                        uint8 cmd = (uint8)data[i + 1];
                        if (cmd >= 251 && cmd <= 254 && i + 2 < copy)
                            i += 2;   /* skip IAC + cmd + option */
                        else
                            i += 1;   /* skip IAC + cmd */
                    } else if (ch == 0xFF) {
                        /* Lone IAC at end of segment, skip it */
                    } else {
                        t->rx_buf[t->rx_len + out++] = data[i];
                    }
                }
                t->rx_len  += out;
                t->rcv_nxt += copy;
            } else {
                memmove(t->rx_buf + t->rx_len, data, copy);
                t->rx_len  += copy;
                t->rcv_nxt += copy;
            }
            wakeup(&t->rx_buf);
        }

        if ((flags & TCP_FIN) && t->state == TCP_ESTABLISHED &&
            seq + (uint32)data_len == t->rcv_nxt) {
            t->rcv_nxt++;
            t->state = TCP_CLOSE_WAIT;
            t->peer_closed = 1;
            klog("tcp", "peer FIN, CLOSE_WAIT");
            wakeup(&t->rx_buf);
            wakeup(&t->state);
        }

        if (t->tx_len > 0) {
            tcp_flush_tx(t);
        } else if (data_len > 0 || (flags & (TCP_FIN | TCP_SYN))) {
            tcp_send(t, TCP_ACK, 0, 0);
        }
        return;
    }

    case TCP_LAST_ACK: {
        if ((flags & TCP_ACK) && ack == t->snd_nxt) {
            klog("tcp", "connection closed");
            tcb_free(t);
        }
        return;
    }

    default:
        return;
    }
}

/* ---- Socket API (called by syscall layer) --------------------- */

struct tcb *tcp_socket_open(void)
{
    return tcb_alloc();
}

int tcp_socket_bind(struct tcb *t, uint16 port)
{
    if (!t || t->state != TCP_CLOSED)
        return -1;
    /* Reject if another TCB already owns this local port. */
    for (int i = 0; i < NTCB; i++) {
        struct tcb *o = &tcb_pool[i];
        if (o == t || !o->in_use) continue;
        if (o->local_port == port && o->state == TCP_LISTEN)
            return -1;
    }
    t->local_port = port;
    return 0;
}

int tcp_socket_listen(struct tcb *t)
{
    if (!t || t->local_port == 0)
        return -1;
    t->state         = TCP_LISTEN;
    t->accept_q_head = 0;
    t->accept_q_tail = 0;
    klog("tcp", "listening on port %d", t->local_port);
    return 0;
}

struct tcb *tcp_socket_accept(struct tcb *l)
{
    if (!l || l->state != TCP_LISTEN)
        return 0;

    while (l->accept_q_head == l->accept_q_tail) {
        if (curproc && (curproc->killed || curproc->pending_sig))
            return 0;
        if (!l->in_use)
            return 0;
        sleep(&l->accept_q);
    }
    struct tcb *c = l->accept_q[l->accept_q_tail];
    l->accept_q_tail = (l->accept_q_tail + 1) % ACCEPT_Q_SIZE;
    return c;
}

int tcp_socket_connect(struct tcb *t, uint32 dst_ip, uint16 dst_port)
{
    static uint16 next_eph = 49152;

    if (!t || t->state != TCP_CLOSED)
        return -1;

    if (t->local_port == 0) {
        t->local_port = next_eph++;
        if (next_eph == 0)
            next_eph = 49152;
    }

    t->remote_ip   = dst_ip;
    t->remote_port = dst_port;
    t->iss         = 0x12345678;
    t->snd_una     = t->iss;
    t->snd_nxt     = t->iss;
    t->rcv_nxt     = 0;
    t->snd_wnd     = 0;
    t->tx_len      = 0;
    t->rx_len      = 0;
    t->peer_closed = 0;
    t->parent      = 0;

    klog("tcp", "connecting to %d.%d.%d.%d:%d from local port %d",
           (dst_ip >> 24) & 0xFF, (dst_ip >> 16) & 0xFF,
           (dst_ip >>  8) & 0xFF,  dst_ip        & 0xFF,
           dst_port, t->local_port);

    tcp_send(t, TCP_SYN, 0, 0);
    t->state = TCP_SYN_SENT;

    while (t->state == TCP_SYN_SENT) {
        if (curproc && (curproc->killed || curproc->pending_sig))
            return -1;
        sleep(&t->state);
    }
    return (t->state == TCP_ESTABLISHED) ? 0 : -1;
}

int tcp_socket_read(struct tcb *t, char *dst, int n)
{
    if (!t)
        return -1;

    while (t->rx_len == 0) {
        if (t->peer_closed)
            return 0;
        if (t->state == TCP_LISTEN || t->state == TCP_CLOSED)
            return 0;
        if (curproc && (curproc->killed || curproc->pending_sig))
            return -1;
        sleep(&t->rx_buf);
    }

    int copy = (n < t->rx_len) ? n : t->rx_len;
    memmove(dst, t->rx_buf, copy);
    memmove(t->rx_buf, t->rx_buf + copy, t->rx_len - copy);
    int prev_len = t->rx_len;
    t->rx_len -= copy;

    /* Window update: if draining the buffer just freed a substantial
     * amount of space, push an ACK so the peer learns about the new
     * window without having to fall back on a zero-window probe.
     * Without this, a payload that exactly fills the rx buffer parks
     * the peer in zero-window state for a full RTO (~1 s) per chunk
     * -- which is what made hostfs reads of 4 KiB chunks crawl. */
    int half = RX_BUF_SIZE / 2;
    if (prev_len >= half && t->rx_len < half &&
        (t->state == TCP_ESTABLISHED || t->state == TCP_CLOSE_WAIT)) {
        tcp_send(t, TCP_ACK, 0, 0);
    }
    return copy;
}

void tcp_set_tty_pid(struct tcb *t, int pid)
{
    if (t) t->tty_pid = pid;
}

static int tcp_socket_write_raw(struct tcb *t, const char *src, int n)
{
    int written = 0;
    while (written < n) {
        while (t->tx_len >= TX_BUF_SIZE) {
            if (t->state != TCP_ESTABLISHED && t->state != TCP_CLOSE_WAIT)
                return written > 0 ? written : -1;
            if (curproc && (curproc->killed || curproc->pending_sig))
                return written > 0 ? written : -1;
            sleep(&t->tx_buf);
        }
        int chunk = n - written;
        if (chunk > TX_BUF_SIZE - t->tx_len)
            chunk = TX_BUF_SIZE - t->tx_len;
        memmove(t->tx_buf + t->tx_len, src + written, chunk);
        t->tx_len += chunk;
        written   += chunk;
        tcp_flush_tx(t);
    }
    return written;
}

int tcp_socket_write(struct tcb *t, const char *src, int n)
{
    if (!t)
        return -1;
    if (t->state != TCP_ESTABLISHED && t->state != TCP_CLOSE_WAIT)
        return -1;

    /* For tty sockets, translate bare \n to \r\n so remote terminals
       get proper carriage returns. Copy into a local buffer with the
       translation applied, then write in one shot to avoid per-line
       TCP segments. */
    if (t->tty_pid > 0) {
        char xlat[512];
        int i = 0;
        while (i < n) {
            int out = 0;
            while (i < n && out < (int)sizeof(xlat) - 1) {
                if (src[i] == '\n') {
                    xlat[out++] = '\r';
                    if (out < (int)sizeof(xlat))
                        xlat[out++] = '\n';
                } else {
                    xlat[out++] = src[i];
                }
                i++;
            }
            if (tcp_socket_write_raw(t, xlat, out) < 0)
                return i > 0 ? i : -1;
        }
        return n;
    }

    return tcp_socket_write_raw(t, src, n);
}

void tcp_socket_close(struct tcb *t)
{
    if (!t || !t->in_use)
        return;

    if (t->state == TCP_ESTABLISHED || t->state == TCP_CLOSE_WAIT) {
        if (t->tx_len > 0)
            tcp_flush_tx(t);
        tcp_send(t, TCP_FIN | TCP_ACK, 0, 0);
        t->state = TCP_LAST_ACK;
        klog("tcp", "app close, LAST_ACK");
        /* tcp_input will free the TCB once the peer ACKs our FIN. */
        return;
    }

    /* LISTEN, SYN_SENT, SYN_RCVD, LAST_ACK or CLOSED -- just drop
     * the slot. Pending accepts on this listener bail out. */
    tcb_free(t);
}
