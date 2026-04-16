/*
 * ip.c - IPv4 input/output and the standard checksum.
 *
 * Receive: validate version + header length + checksum + destination,
 * dispatch by protocol number to icmp / tcp / udp handlers.
 * Transmit: prepend a 20-byte header (no options), compute checksum,
 * resolve next-hop MAC via ARP, hand to eth_output.
 *
 * Limitations (deliberate, for phase 2):
 *   - No IP options (header is always 20 bytes)
 *   - No fragmentation: we drop anything with MF set or offset != 0
 *     and never set DF/MF when sending -- application data must fit
 *     in a single MTU
 *   - No routing table: every destination is assumed to be on the
 *     local LAN. ARP requests go straight to dst_ip rather than to
 *     the gateway. QEMU's user-net plays along because the gateway
 *     answers ARP for everything in 10.0.2.0/24.
 */

#include "types.h"
#include "string.h"
#include "printf.h"
#include "net.h"

uint16 ip_checksum(const void *data, int len)
{
    const uint8 *p = (const uint8 *)data;
    uint32 sum = 0;
    while (len > 1) {
        uint16 w = ((uint16)p[0] << 8) | p[1];
        sum += w;
        p += 2;
        len -= 2;
    }
    if (len > 0)
        sum += (uint16)p[0] << 8;
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return htons((uint16)~sum);
}

void ip_input(struct pbuf *p)
{
    if (p->len < 20)
        return;

    struct ip_hdr *ih = (struct ip_hdr *)pbuf_payload(p);

    if ((ih->ver_ihl >> 4) != 4)
        return;
    int hlen = (ih->ver_ihl & 0x0F) * 4;
    if (hlen < 20 || p->len < hlen)
        return;

    /* Verify the header checksum. ip_checksum returns the value as
     * it would appear on the wire; for a valid header it should be
     * 0xFFFF when computed over the header (the embedded checksum
     * field, when included, makes the sum cancel out). We instead
     * zero the field, recompute, and compare against what was sent. */
    uint16 want = ih->checksum;
    ih->checksum = 0;
    uint16 got = ip_checksum(ih, hlen);
    ih->checksum = want;
    if (got != want)
        return;

    uint16 frag = ntohs(ih->frag_off);
    if (frag & 0x3FFF)              /* fragments unsupported */
        return;

    uint16 total = ntohs(ih->total_len);
    if (total > p->len)
        return;
    /* Trim trailing pad if the eth frame was padded out to 60. */
    p->len = total;

    uint32 dst_ip = ntohl(ih->dst_ip);
    uint32 src_ip = ntohl(ih->src_ip);
    uint8  proto  = ih->proto;

    /* For TCP/ICMP we require a strict destination match. UDP is
     * intentionally relaxed: DHCP replies arrive before we have an
     * IP, sometimes addressed to the offered IP, sometimes to the
     * broadcast, sometimes to 0.0.0.0. Filtering happens at the
     * UDP port level instead. */
    if (proto != IP_PROTO_UDP &&
        dst_ip != OUR_IP && dst_ip != 0xFFFFFFFFu)
        return;

    pbuf_pull(p, hlen);

    switch (proto) {
    case IP_PROTO_ICMP:
        icmp_input(p, src_ip);
        break;
    case IP_PROTO_TCP:
        tcp_input(p, src_ip);
        break;
    case IP_PROTO_UDP:
        udp_input(p, src_ip);
        break;
    default:
        break;
    }
}

int ip_output_from(struct pbuf *p, uint32 src_ip, uint32 dst_ip, uint8 proto)
{
    static uint16 ip_id;

    int payload_len = p->len;
    int total = payload_len + 20;

    struct ip_hdr *ih = (struct ip_hdr *)pbuf_push(p, 20);
    ih->ver_ihl   = (4u << 4) | 5u;
    ih->tos       = 0;
    ih->total_len = htons((uint16)total);
    ih->id        = htons(ip_id++);
    ih->frag_off  = 0;
    ih->ttl       = 64;
    ih->proto     = proto;
    ih->checksum  = 0;
    ih->src_ip    = htonl(src_ip);
    ih->dst_ip    = htonl(dst_ip);
    ih->checksum  = ip_checksum(ih, 20);

    /* If the destination is off-subnet, route through the gateway. */
    uint32 arp_ip = dst_ip;
    if ((dst_ip & net_netmask) != (src_ip & net_netmask))
        arp_ip = net_gateway_ip;

    mac_t dst_mac;
    if (arp_resolve(arp_ip, dst_mac) < 0)
        return -1;

    return eth_output(p, dst_mac, ETH_TYPE_IPV4);
}

int ip_output(struct pbuf *p, uint32 dst_ip, uint8 proto)
{
    return ip_output_from(p, OUR_IP, dst_ip, proto);
}
