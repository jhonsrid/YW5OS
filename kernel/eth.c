/*
 * eth.c - Ethernet input dispatch and output framing.
 *
 * eth_input() is called by the NE2000 IRQ handler with a pbuf whose
 * head/len describe the full received frame including the 14-byte
 * Ethernet header. We dispatch by ethertype, strip the header, and
 * pass the payload up to ARP or IP.
 *
 * eth_output() prepends the 14-byte header (dst MAC, our MAC, type)
 * and hands the frame to ne2000_send().
 *
 * Our cached MAC address is initialised by net_init() so each
 * outbound frame doesn't have to call ne2000_get_mac() again.
 */

#include "types.h"
#include "string.h"
#include "printf.h"
#include "klog.h"
#include "net.h"
#include "ne2000.h"

static mac_t our_mac;

/* Runtime IP configuration. Defaults to QEMU SLIRP statics, then
 * dhcp.c overwrites these once a lease is in hand. */
uint32 net_our_ip      = ((10u << 24) | (0u << 16) | (2u << 8) | 15u);
uint32 net_gateway_ip  = ((10u << 24) | (0u << 16) | (2u << 8) |  2u);
uint32 net_netmask     = 0xFFFFFF00u;
uint32 net_dns_server  = ((10u << 24) | (0u << 16) | (2u << 8) |  3u);

void net_init(void)
{
    ne2000_get_mac(our_mac);
    tcp_init();
    dhcp_init();

    /* Try DHCP synchronously with a 3-second budget. If the server
       doesn't reply (no DHCP service on the link, or detached), we
       fall back to the static defaults already loaded into the
       net_* variables. */
    dhcp_start();
    if (dhcp_wait(3000) < 0)
        klog("net", "DHCP timed out, using static fallback");

    klog("net", "ip=%d.%d.%d.%d mask=%d.%d.%d.%d gw=%d.%d.%d.%d",
         (net_our_ip >> 24) & 0xFF, (net_our_ip >> 16) & 0xFF,
         (net_our_ip >>  8) & 0xFF,  net_our_ip        & 0xFF,
         (net_netmask >> 24) & 0xFF, (net_netmask >> 16) & 0xFF,
         (net_netmask >>  8) & 0xFF,  net_netmask        & 0xFF,
         (net_gateway_ip >> 24) & 0xFF, (net_gateway_ip >> 16) & 0xFF,
         (net_gateway_ip >>  8) & 0xFF,  net_gateway_ip        & 0xFF);

    uint32 lease = dhcp_get_lease();
    if (lease)
        klog("net", "dns=%d.%d.%d.%d lease=%us",
             (net_dns_server >> 24) & 0xFF, (net_dns_server >> 16) & 0xFF,
             (net_dns_server >>  8) & 0xFF,  net_dns_server        & 0xFF,
             lease);
    else
        klog("net", "dns=%d.%d.%d.%d lease=static",
             (net_dns_server >> 24) & 0xFF, (net_dns_server >> 16) & 0xFF,
             (net_dns_server >>  8) & 0xFF,  net_dns_server        & 0xFF);
}

void eth_input(struct pbuf *p)
{
    if (p->len < ETH_HDR_LEN)
        return;

    struct eth_hdr *eh = (struct eth_hdr *)pbuf_payload(p);
    uint16 type = ntohs(eh->ethertype);

    /* Strip the 14-byte header so the next layer sees its own
     * payload at p->head. */
    pbuf_pull(p, ETH_HDR_LEN);

    switch (type) {
    case ETH_TYPE_ARP:
        arp_input(p);
        break;
    case ETH_TYPE_IPV4:
        ip_input(p);
        break;
    default:
        /* Unknown ethertype -- silently drop. */
        break;
    }
}

int eth_output(struct pbuf *p, const mac_t dst, uint16 ethertype)
{
    uint8 *h = pbuf_push(p, ETH_HDR_LEN);
    memmove(h,     dst,     ETH_ALEN);
    memmove(h + 6, our_mac, ETH_ALEN);
    h[12] = (uint8)(ethertype >> 8);
    h[13] = (uint8)(ethertype & 0xFF);
    return ne2000_send(p);
}
