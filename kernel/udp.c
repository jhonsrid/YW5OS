/*
 * udp.c - UDP/IPv4.
 *
 * Just enough to drive DHCP. No socket layer, no checksum on send
 * (the IPv4 spec makes UDP checksum optional and we set it to 0).
 * Inbound checksum is also not verified -- for DHCP traffic on a
 * lossless link this is fine, and any junk gets dropped at the
 * application layer (DHCP magic + xid match).
 */

#include "types.h"
#include "string.h"
#include "printf.h"
#include "net.h"

extern void dns_input(struct pbuf *p, uint32 src_ip);

void udp_input(struct pbuf *p, uint32 src_ip)
{
    if (p->len < UDP_HDR_LEN)
        return;

    struct udp_hdr *uh = (struct udp_hdr *)pbuf_payload(p);
    uint16 src_port = ntohs(uh->src_port);
    uint16 dst_port = ntohs(uh->dst_port);

    pbuf_pull(p, UDP_HDR_LEN);

    if (dst_port == 68)
        dhcp_input(p, src_ip, src_port);
    else if (dst_port == 10053)
        dns_input(p, src_ip);
}

int udp_output(struct pbuf *p, uint32 src_ip, uint16 src_port,
               uint32 dst_ip, uint16 dst_port)
{
    int data_len = p->len;
    struct udp_hdr *uh = (struct udp_hdr *)pbuf_push(p, UDP_HDR_LEN);
    uh->src_port = htons(src_port);
    uh->dst_port = htons(dst_port);
    uh->length   = htons((uint16)(UDP_HDR_LEN + data_len));
    uh->checksum = 0;       /* optional in IPv4 */
    return ip_output_from(p, src_ip, dst_ip, IP_PROTO_UDP);
}
