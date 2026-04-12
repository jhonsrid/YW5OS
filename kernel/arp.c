/*
 * arp.c - Address Resolution Protocol (RFC 826) for IPv4 over Ethernet.
 *
 * Maintains a small fixed-size cache mapping IPv4 → MAC, learned
 * from any ARP packet we observe (request or reply, sender side).
 * When ip_output needs a MAC for an IP that isn't cached, it calls
 * arp_resolve which queues a broadcast request and returns -1; the
 * caller drops the outbound packet and a higher layer (TCP) will
 * retransmit. ICMP echo replies happen to find the entry already
 * in the cache because the ping host's earlier ARP request put it
 * there during the same exchange.
 */

#include "types.h"
#include "string.h"
#include "printf.h"
#include "net.h"
#include "ne2000.h"

#define ARP_CACHE_SIZE 16

struct arp_entry {
    int     valid;
    uint32  ip;             /* host byte order */
    mac_t   mac;
};

static struct arp_entry arp_cache[ARP_CACHE_SIZE];

static void arp_learn(uint32 ip, const mac_t mac)
{
    /* Update if already present. */
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            memmove(arp_cache[i].mac, mac, ETH_ALEN);
            return;
        }
    }
    /* Insert into first free slot. */
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (!arp_cache[i].valid) {
            arp_cache[i].valid = 1;
            arp_cache[i].ip    = ip;
            memmove(arp_cache[i].mac, mac, ETH_ALEN);
            return;
        }
    }
    /* Cache full -- silently drop. A real implementation would
     * evict LRU; we have 16 slots so this is unlikely to matter. */
}

int arp_resolve(uint32 ip, mac_t out)
{
    /* Limited broadcast destination -- no ARP needed, the link
     * always accepts ff:ff:ff:ff:ff:ff. DHCP DISCOVER and the like
     * use this. */
    if (ip == 0xFFFFFFFFu) {
        for (int i = 0; i < ETH_ALEN; i++) out[i] = 0xFF;
        return 0;
    }
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            memmove(out, arp_cache[i].mac, ETH_ALEN);
            return 0;
        }
    }
    arp_request(ip);
    return -1;
}

void arp_request(uint32 ip)
{
    static struct pbuf p;
    pbuf_reset_for_tx(&p);

    /* The ARP packet goes after the Ethernet header that eth_output
     * will prepend, so leave room for it. pbuf_reset_for_tx already
     * sets head to PBUF_HEADROOM. */
    struct arp_pkt *a = (struct arp_pkt *)pbuf_push(&p, sizeof(*a));
    a->htype  = htons(ARP_HTYPE_ETH);
    a->ptype  = htons(ETH_TYPE_IPV4);
    a->hlen   = ETH_ALEN;
    a->plen   = 4;
    a->oper   = htons(ARP_OP_REQUEST);
    ne2000_get_mac(a->sender_mac);
    a->sender_ip = htonl(OUR_IP);
    memset(a->target_mac, 0, ETH_ALEN);
    a->target_ip = htonl(ip);

    static const mac_t broadcast = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    eth_output(&p, broadcast, ETH_TYPE_ARP);
}

void arp_input(struct pbuf *p)
{
    if (p->len < (int)sizeof(struct arp_pkt))
        return;

    struct arp_pkt *a = (struct arp_pkt *)pbuf_payload(p);
    if (ntohs(a->htype) != ARP_HTYPE_ETH ||
        ntohs(a->ptype) != ETH_TYPE_IPV4 ||
        a->hlen != ETH_ALEN || a->plen != 4)
        return;

    uint32 sender_ip = ntohl(a->sender_ip);
    uint32 target_ip = ntohl(a->target_ip);

    /* Learn the sender unconditionally -- saves us a request later. */
    arp_learn(sender_ip, a->sender_mac);

    if (ntohs(a->oper) != ARP_OP_REQUEST)
        return;
    if (target_ip != OUR_IP)
        return;

    /* Build a reply in place: swap sender ↔ target, set our MAC,
     * change oper to REPLY, send back to the original sender. */
    mac_t their_mac;
    uint32 their_ip = a->sender_ip;     /* keep network byte order */
    memmove(their_mac, a->sender_mac, ETH_ALEN);

    a->oper = htons(ARP_OP_REPLY);
    memmove(a->target_mac, their_mac, ETH_ALEN);
    a->target_ip = their_ip;
    ne2000_get_mac(a->sender_mac);
    a->sender_ip = htonl(OUR_IP);

    eth_output(p, their_mac, ETH_TYPE_ARP);
}
