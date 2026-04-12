#pragma once

/*
 * net.h - Common network types and packet buffer for the in-kernel
 * TCP/IP stack.
 *
 * pbuf model: a single fixed-size byte array per packet with a head
 * offset that protocol layers move backwards as they prepend headers
 * on output, or forwards as they strip headers on input. No allocator
 * on the data path; pbufs are stack-allocated or pulled from a small
 * static pool. Inspired by uIP and lwIP's PBUF_RAM mode but simpler.
 *
 *   Outbound (top-down):
 *     - app fills payload at &p->data[PBUF_HEADROOM]
 *     - tcp prepends header: p->head -= sizeof(tcp_hdr); p->len += ...
 *     - ip prepends, eth prepends
 *     - driver writes &p->data[p->head], p->len bytes onto the wire
 *
 *   Inbound (bottom-up):
 *     - driver fills from offset 0, sets p->len
 *     - eth_input strips: p->head += 14; p->len -= 14
 *     - ip strips, tcp strips
 *     - app sees payload at &p->data[p->head]
 */

#include "types.h"

#define PBUF_SIZE       1600        /* enough for 1500-MTU eth + headroom */
#define PBUF_HEADROOM   60          /* room for outbound eth+ip+tcp = 54 */

struct pbuf {
    int    head;        /* current offset of first useful byte    */
    int    len;         /* number of useful bytes from head       */
    uint8  data[PBUF_SIZE];
};

static inline void pbuf_reset_for_tx(struct pbuf *p)
{
    p->head = PBUF_HEADROOM;
    p->len  = 0;
}

static inline void pbuf_reset_for_rx(struct pbuf *p)
{
    p->head = 0;
    p->len  = 0;
}

static inline uint8 *pbuf_payload(struct pbuf *p)
{
    return &p->data[p->head];
}

/* Prepend `n` bytes of header space; the caller fills it. */
static inline uint8 *pbuf_push(struct pbuf *p, int n)
{
    p->head -= n;
    p->len  += n;
    return &p->data[p->head];
}

/* Strip `n` bytes from the front (advance head). */
static inline uint8 *pbuf_pull(struct pbuf *p, int n)
{
    p->head += n;
    p->len  -= n;
    return &p->data[p->head];
}

/* Append `n` bytes of payload at the tail; the caller fills them.
 * Used by upper layers BEFORE pushing their header -- payload first
 * extends forward into the headroom, then pbuf_push prepends header
 * bytes backwards from `head`. */
static inline uint8 *pbuf_extend(struct pbuf *p, int n)
{
    uint8 *r = &p->data[p->head + p->len];
    p->len += n;
    return r;
}

/* ---- Byte order ---- *
 *
 * x86 is little-endian; network byte order is big-endian. These are
 * symmetric so htons==ntohs and htonl==ntohl. We give both names so
 * call sites read naturally. */
static inline uint16 htons(uint16 v)
{
    return (uint16)((v >> 8) | (v << 8));
}
static inline uint32 htonl(uint32 v)
{
    return ((v >> 24) & 0x000000FFu) |
           ((v >>  8) & 0x0000FF00u) |
           ((v <<  8) & 0x00FF0000u) |
           ((v << 24) & 0xFF000000u);
}
#define ntohs(x) htons(x)
#define ntohl(x) htonl(x)

/* ---- Ethernet ---- */

#define ETH_ALEN        6
#define ETH_HDR_LEN     14
#define ETH_TYPE_IPV4   0x0800
#define ETH_TYPE_ARP    0x0806

typedef uint8 mac_t[ETH_ALEN];

struct eth_hdr {
    mac_t  dst;
    mac_t  src;
    uint16 ethertype;       /* big-endian on the wire */
};

/* Stack entry points. eth_input is called by the driver IRQ for each
 * received frame. eth_output prepends the 14-byte header and sends
 * via the NE2000 driver. */
void eth_input(struct pbuf *p);
int  eth_output(struct pbuf *p, const mac_t dst, uint16 ethertype);

/* ---- IPv4 configuration (runtime variables) ---- *
 *
 * Default to QEMU SLIRP's static address (10.0.2.15 / 10.0.2.2 / /24)
 * so the network works even if DHCP fails. dhcp.c overwrites these
 * once it has a lease. Code uses the OUR_IP / GATEWAY_IP / NETMASK
 * macros which simply read the current value of the variable. */
extern uint32 net_our_ip;
extern uint32 net_gateway_ip;
extern uint32 net_netmask;
extern uint32 net_dns_server;
#define OUR_IP        (net_our_ip)
#define GATEWAY_IP    (net_gateway_ip)
#define NETMASK       (net_netmask)

/* ---- ARP ---- */

#define ARP_HTYPE_ETH   1
#define ARP_OP_REQUEST  1
#define ARP_OP_REPLY    2

struct arp_pkt {
    uint16 htype;
    uint16 ptype;
    uint8  hlen;
    uint8  plen;
    uint16 oper;
    mac_t  sender_mac;
    uint32 sender_ip;       /* big-endian on the wire */
    mac_t  target_mac;
    uint32 target_ip;
} __attribute__((packed));

void arp_input(struct pbuf *p);
int  arp_resolve(uint32 ip, mac_t out);    /* 0 = found, -1 = request sent */
void arp_request(uint32 ip);

/* ---- IPv4 ---- */

#define IP_PROTO_ICMP   1
#define IP_PROTO_TCP    6
#define IP_PROTO_UDP    17

struct ip_hdr {
    uint8  ver_ihl;         /* (4 << 4) | (header_len/4) */
    uint8  tos;
    uint16 total_len;
    uint16 id;
    uint16 frag_off;
    uint8  ttl;
    uint8  proto;
    uint16 checksum;
    uint32 src_ip;
    uint32 dst_ip;
} __attribute__((packed));

void ip_input(struct pbuf *p);
int  ip_output(struct pbuf *p, uint32 dst_ip, uint8 proto);
int  ip_output_from(struct pbuf *p, uint32 src_ip, uint32 dst_ip, uint8 proto);

/* Compute the standard 16-bit one's complement checksum used by IP,
 * ICMP, TCP, and UDP. The result is in network byte order (the
 * computation is symmetric so we don't byte-swap). */
uint16 ip_checksum(const void *data, int len);

/* ---- TCP ---- */

#define TCP_FIN  0x01
#define TCP_SYN  0x02
#define TCP_RST  0x04
#define TCP_PSH  0x08
#define TCP_ACK  0x10

struct tcp_hdr {
    uint16 src_port;
    uint16 dst_port;
    uint32 seq;
    uint32 ack;
    uint8  data_off;        /* upper 4 bits = header length in dwords */
    uint8  flags;
    uint16 window;
    uint16 checksum;
    uint16 urgent;
} __attribute__((packed));

void tcp_input(struct pbuf *p, uint32 src_ip);
void tcp_init(void);
void tcp_tick(void);    /* called from the timer IRQ to drive retransmits */

/* Socket-style API used by the syscall layer. The kernel currently
 * supports a single TCB so all socket operations route to it. */
struct tcb;
struct tcb *tcp_socket_open(void);
int  tcp_socket_bind(struct tcb *t, uint16 port);
int  tcp_socket_listen(struct tcb *t);
struct tcb *tcp_socket_accept(struct tcb *l);  /* returns new connection TCB */
int  tcp_socket_connect(struct tcb *t, uint32 dst_ip, uint16 dst_port);
int  tcp_socket_read(struct tcb *t, char *dst, int n);  /* blocks for data */
int  tcp_socket_write(struct tcb *t, const char *src, int n);
void tcp_socket_close(struct tcb *t);

/* ---- ICMP ---- */

#define ICMP_ECHO_REPLY    0
#define ICMP_ECHO_REQUEST  8

struct icmp_hdr {
    uint8  type;
    uint8  code;
    uint16 checksum;
    uint16 id;
    uint16 seq;
} __attribute__((packed));

void icmp_input(struct pbuf *p, uint32 src_ip);
int  kping(uint32 dst_ip, int seq);   /* blocks; returns RTT µs or -1 */

/* ---- UDP ---- */

#define UDP_HDR_LEN 8

struct udp_hdr {
    uint16 src_port;
    uint16 dst_port;
    uint16 length;          /* header + data */
    uint16 checksum;        /* optional in IPv4 (0 = absent) */
} __attribute__((packed));

void udp_input(struct pbuf *p, uint32 src_ip);
int  udp_output(struct pbuf *p, uint32 src_ip, uint16 src_port,
                                uint32 dst_ip, uint16 dst_port);

/* ---- DHCP client ---- *
 *
 * dhcp_start kicks off a DISCOVER → OFFER → REQUEST → ACK exchange.
 * dhcp_wait blocks (sti+busy-poll) until BOUND or the timeout
 * expires; intended to be called from kernel_main before scheduler
 * starts. dhcp_input is called from udp_input for port-68 traffic.
 */
void dhcp_init(void);
void dhcp_start(void);
int  dhcp_wait(int timeout_ms);
void dhcp_input(struct pbuf *p, uint32 src_ip, uint16 src_port);
uint32 dhcp_get_lease(void);   /* lease seconds, 0 if not bound */

/* Initialise the network stack -- sets up our cached MAC etc. Must
 * be called after ne2000_init so that ne2000_get_mac is valid. */
void net_init(void);
