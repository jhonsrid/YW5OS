/*
 * icmp.c - ICMPv4 echo (ping) reply.
 *
 * The only ICMP type we currently respond to is type 8 (Echo
 * Request). Other types are silently dropped. The reply is built
 * in place by changing the type byte from 8 to 0, recomputing the
 * checksum, and handing the buffer back to ip_output() with the
 * source IP as the new destination.
 */

#include "types.h"
#include "x86.h"
#include "string.h"
#include "printf.h"
#include "klog.h"
#include "proc.h"
#include "timer.h"
#include "net.h"

/* Single outstanding ping. The kping() syscall fills this in,
 * sends an echo request, and sleeps on `&ping_state.done` until
 * the matching reply arrives or a 1-second timeout fires. */
static struct {
    int    in_use;
    uint16 id;
    uint16 seq;
    uint32 dst_ip;
    uint32 send_us;
    uint32 recv_us;
    int    done;
} ping_state;

void icmp_input(struct pbuf *p, uint32 src_ip)
{
    if (p->len < (int)sizeof(struct icmp_hdr))
        return;

    struct icmp_hdr *ih = (struct icmp_hdr *)pbuf_payload(p);

    if (ih->type == ICMP_ECHO_REPLY) {
        if (ping_state.in_use && !ping_state.done &&
            ntohs(ih->id)  == ping_state.id &&
            ntohs(ih->seq) == ping_state.seq &&
            src_ip         == ping_state.dst_ip) {
            ping_state.recv_us = uptime_us();
            ping_state.done    = 1;
            wakeup(&ping_state.done);
        }
        return;
    }

    if (ih->type != ICMP_ECHO_REQUEST)
        return;

    klog("net", "ping from %d.%d.%d.%d seq=%d, replying",
           (src_ip >> 24) & 0xFF, (src_ip >> 16) & 0xFF,
           (src_ip >>  8) & 0xFF, (src_ip      ) & 0xFF,
           ntohs(ih->seq));

    /* Build echo reply in place. */
    ih->type     = ICMP_ECHO_REPLY;
    ih->code     = 0;
    ih->checksum = 0;
    ih->checksum = ip_checksum(ih, p->len);

    ip_output(p, src_ip, IP_PROTO_ICMP);
}

/* Send one ICMP echo request and block until the reply or timeout.
 * Returns the round-trip time in microseconds, or -1 on timeout /
 * resolve error. Single outstanding ping at a time. */
int kping(uint32 dst_ip, int seq)
{
    if (ping_state.in_use)
        return -1;          /* a ping is already in flight */

    /* Warm the ARP cache so the first request actually leaves the
       host. arp_resolve queues a broadcast request and returns -1
       on a cold cache; we yield with sti so the IRQ can deliver
       the reply, then resolve again. ICMP has no retransmit so
       this is the difference between a clean ping and a timeout. */
    {
        mac_t dummy;
        if (arp_resolve(dst_ip, dummy) < 0) {
            uint32 deadline = uptime_us() + 100000u;
            while ((int32)(uptime_us() - deadline) < 0) {
                if (curproc && (curproc->killed || curproc->pending_sig))
                    return -1;
                sti();
                yield();
            }
            if (arp_resolve(dst_ip, dummy) < 0)
                return -1;
        }
    }

    /* Build the request. */
    static struct pbuf p;
    pbuf_reset_for_tx(&p);
    struct icmp_hdr *ih = (struct icmp_hdr *)pbuf_push(&p, sizeof(*ih));
    uint8 *payload = pbuf_extend(&p, 32);
    for (int i = 0; i < 32; i++)
        payload[i] = (uint8)('A' + (i % 26));

    ih->type     = ICMP_ECHO_REQUEST;
    ih->code     = 0;
    ih->checksum = 0;
    ih->id       = htons(0xBEEF);
    ih->seq      = htons((uint16)seq);
    ih->checksum = ip_checksum(ih, p.len);

    /* Arm the outstanding-request slot BEFORE sending so a fast
       reply can find it. */
    ping_state.in_use  = 1;
    ping_state.id      = 0xBEEF;
    ping_state.seq     = (uint16)seq;
    ping_state.dst_ip  = dst_ip;
    ping_state.send_us = uptime_us();
    ping_state.done    = 0;

    if (ip_output(&p, dst_ip, IP_PROTO_ICMP) < 0) {
        ping_state.in_use = 0;
        return -1;
    }

    /* Wait for the reply with a 1-second timeout. */
    uint32 deadline = uptime_us() + 1000000u;
    while (!ping_state.done) {
        if ((int32)(uptime_us() - deadline) >= 0)
            break;
        if (curproc && (curproc->killed || curproc->pending_sig))
            break;
        sleep(&ping_state.done);
    }

    int rtt;
    if (ping_state.done)
        rtt = (int)(ping_state.recv_us - ping_state.send_us);
    else
        rtt = -1;
    ping_state.in_use = 0;
    return rtt;
}

