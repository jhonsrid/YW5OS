/*
 * dhcp.c - Tiny DHCPv4 client.
 *
 * State machine:  INIT → SELECTING → REQUESTING → BOUND
 *
 *   INIT       :  no exchange in progress
 *   SELECTING  :  sent DISCOVER, waiting for OFFER
 *   REQUESTING :  sent REQUEST, waiting for ACK
 *   BOUND      :  net_our_ip / net_gateway_ip / net_netmask /
 *                 net_dns_server are now the lease values
 *
 * Driven from net_init() at boot via dhcp_start() + dhcp_wait().
 * dhcp_input() is called from udp_input() for any packet arriving
 * on UDP port 68 and advances the state machine.
 *
 * No lease renewal yet -- once BOUND we keep the address forever.
 * No NAK handling, no DECLINE, no fallback to a different OFFER.
 * Single magic xid, no random source.
 */

#include "types.h"
#include "x86.h"
#include "string.h"
#include "printf.h"
#include "timer.h"
#include "ne2000.h"
#include "net.h"

/* DHCP message types (option 53). */
#define DHCP_DISCOVER 1
#define DHCP_OFFER    2
#define DHCP_REQUEST  3
#define DHCP_DECLINE  4
#define DHCP_ACK      5
#define DHCP_NAK      6

/* Option tags. */
#define OPT_PAD       0
#define OPT_SUBNET    1
#define OPT_ROUTER    3
#define OPT_DNS       6
#define OPT_REQ_IP    50
#define OPT_LEASE     51
#define OPT_MSG_TYPE  53
#define OPT_SERVER_ID 54
#define OPT_PARAM_REQ 55
#define OPT_END       255

#define DHCP_MAGIC    0x63825363u

/* BOOTP-derived header -- fixed 240 bytes (236 BOOTP + 4 magic). */
struct dhcp_hdr {
    uint8  op;            /* 1 = boot request, 2 = boot reply */
    uint8  htype;         /* 1 = ethernet                     */
    uint8  hlen;          /* 6                                */
    uint8  hops;
    uint32 xid;
    uint16 secs;
    uint16 flags;         /* 0x8000 = ask for broadcast reply */
    uint32 ciaddr;
    uint32 yiaddr;        /* "your" IP -- server's offer       */
    uint32 siaddr;
    uint32 giaddr;
    uint8  chaddr[16];    /* MAC + zero pad                   */
    uint8  sname[64];
    uint8  file[128];
    uint32 magic;         /* 0x63825363                       */
} __attribute__((packed));

enum dhcp_state {
    DHCP_INIT,
    DHCP_SELECTING,
    DHCP_REQUESTING,
    DHCP_BOUND,
};

static enum dhcp_state state;
static uint32 xid;
static uint32 offered_ip;
static uint32 offered_mask;
static uint32 offered_router;
static uint32 offered_dns;
static uint32 offered_lease;
static uint32 offered_server;

void dhcp_init(void)
{
    state = DHCP_INIT;
}

uint32 dhcp_get_lease(void)
{
    return (state == DHCP_BOUND) ? offered_lease : 0;
}

/* Append a TLV option (tag, len, data) to a pbuf via pbuf_extend. */
static void put_opt(struct pbuf *pb, uint8 tag, uint8 len, const uint8 *data)
{
    uint8 *o = pbuf_extend(pb, 2 + len);
    o[0] = tag;
    o[1] = len;
    for (int i = 0; i < len; i++)
        o[2 + i] = data[i];
}

static void put_ip_opt(struct pbuf *pb, uint8 tag, uint32 ip)
{
    uint8 d[4];
    d[0] = (ip >> 24) & 0xFF;
    d[1] = (ip >> 16) & 0xFF;
    d[2] = (ip >>  8) & 0xFF;
    d[3] =  ip        & 0xFF;
    put_opt(pb, tag, 4, d);
}

static void dhcp_send(uint8 msg_type)
{
    static struct pbuf pb;
    pbuf_reset_for_tx(&pb);

    struct dhcp_hdr *dh = (struct dhcp_hdr *)pbuf_extend(&pb, sizeof(*dh));
    memset(dh, 0, sizeof(*dh));
    dh->op    = 1;
    dh->htype = 1;
    dh->hlen  = 6;
    dh->xid   = htonl(xid);
    dh->flags = htons(0x8000);   /* ask the server to broadcast its reply */
    ne2000_get_mac(dh->chaddr);
    dh->magic = htonl(DHCP_MAGIC);

    /* Required: message type. */
    uint8 mt = msg_type;
    put_opt(&pb, OPT_MSG_TYPE, 1, &mt);

    /* For REQUEST: tell the server which OFFER we accepted. */
    if (msg_type == DHCP_REQUEST) {
        put_ip_opt(&pb, OPT_REQ_IP, offered_ip);
        put_ip_opt(&pb, OPT_SERVER_ID, offered_server);
    }

    /* What we'd like in the OFFER/ACK. */
    uint8 params[] = { OPT_SUBNET, OPT_ROUTER, OPT_DNS, OPT_LEASE };
    put_opt(&pb, OPT_PARAM_REQ, sizeof(params), params);

    /* End marker. */
    uint8 *end = pbuf_extend(&pb, 1);
    end[0] = OPT_END;

    /* Source 0.0.0.0 (we don't have an IP yet) → broadcast 67. */
    udp_output(&pb, 0, 68, 0xFFFFFFFFu, 67);
}

void dhcp_start(void)
{
    if (state != DHCP_INIT)
        return;
    xid = uptime_us() ^ 0xCAFEBABEu;
    state = DHCP_SELECTING;
    dhcp_send(DHCP_DISCOVER);
}

int dhcp_wait(int timeout_ms)
{
    /* Synchronous, blocking-with-busy-poll wait. We're called from
     * net_init() before the scheduler exists, so there's no curproc
     * to sleep on. Enable interrupts and spin on uptime_us; the
     * NE2000 IRQ handler will call dhcp_input() and advance state. */
    uint32 deadline = uptime_us() + (uint32)timeout_ms * 1000u;
    sti();
    while (state != DHCP_BOUND) {
        if ((int32)(uptime_us() - deadline) >= 0)
            break;
        for (volatile int i = 0; i < 100; i++) (void)inb(0x80);
    }
    cli();
    return state == DHCP_BOUND ? 0 : -1;
}

/* Parse the option list inside an inbound DHCP packet. */
static int parse_opts(const uint8 *opts, int len,
                      uint8 *out_msg_type,
                      uint32 *out_server,
                      uint32 *out_mask,
                      uint32 *out_router,
                      uint32 *out_dns,
                      uint32 *out_lease)
{
    *out_msg_type = 0;
    *out_server = *out_mask = *out_router = *out_dns = *out_lease = 0;

    int i = 0;
    while (i < len) {
        uint8 tag = opts[i++];
        if (tag == OPT_END) break;
        if (tag == OPT_PAD) continue;
        if (i >= len) break;
        uint8 olen = opts[i++];
        if (i + olen > len) break;

        uint32 v = 0;
        if (olen >= 4)
            v = ((uint32)opts[i] << 24) | ((uint32)opts[i+1] << 16) |
                ((uint32)opts[i+2] << 8) |  (uint32)opts[i+3];

        switch (tag) {
        case OPT_MSG_TYPE: if (olen >= 1) *out_msg_type = opts[i]; break;
        case OPT_SERVER_ID: *out_server = v;  break;
        case OPT_SUBNET:    *out_mask   = v;  break;
        case OPT_ROUTER:    *out_router = v;  break;
        case OPT_DNS:       *out_dns    = v;  break;
        case OPT_LEASE:     *out_lease  = v;  break;
        }
        i += olen;
    }
    return 0;
}

void dhcp_input(struct pbuf *p, uint32 src_ip, uint16 src_port)
{
    (void)src_ip;
    (void)src_port;

    if (state == DHCP_INIT || state == DHCP_BOUND)
        return;
    if (p->len < (int)sizeof(struct dhcp_hdr) + 1)
        return;

    struct dhcp_hdr *dh = (struct dhcp_hdr *)pbuf_payload(p);
    if (dh->op != 2) return;
    if (ntohl(dh->magic) != DHCP_MAGIC) return;
    if (ntohl(dh->xid) != xid) return;

    const uint8 *opts = (const uint8 *)pbuf_payload(p) + sizeof(*dh);
    int opt_len = p->len - sizeof(*dh);

    uint8  mt = 0;
    uint32 srv, mask, router, dns, lease;
    parse_opts(opts, opt_len, &mt, &srv, &mask, &router, &dns, &lease);

    if (state == DHCP_SELECTING && mt == DHCP_OFFER) {
        offered_ip     = ntohl(dh->yiaddr);
        offered_server = srv;
        offered_mask   = mask;
        offered_router = router;
        offered_dns    = dns;
        offered_lease  = lease;
        state = DHCP_REQUESTING;
        dhcp_send(DHCP_REQUEST);
        return;
    }

    if (state == DHCP_REQUESTING && mt == DHCP_ACK) {
        net_our_ip = offered_ip;
        if (offered_mask)   net_netmask     = offered_mask;
        if (offered_router) net_gateway_ip  = offered_router;
        if (offered_dns)    net_dns_server  = offered_dns;
        state = DHCP_BOUND;
        return;
    }
}
