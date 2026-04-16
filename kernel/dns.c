/*
 * dns.c - Minimal DNS resolver (A records only).
 *
 * Sends a UDP query to net_dns_server:53 and waits for the response.
 * Includes a small cache (8 entries, LRU) so repeated lookups for
 * the same name don't hit the network.
 */

#include "types.h"
#include "x86.h"
#include "net.h"
#include "string.h"
#include "proc.h"
#include "klog.h"
#include "printf.h"

static int streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

static void strcopy(char *dst, const char *src, int max)
{
    int i;
    for (i = 0; i < max - 1 && src[i]; i++)
        dst[i] = src[i];
    dst[i] = 0;
}

#define DNS_PORT       53
#define DNS_LOCAL_PORT 10053
#define DNS_TIMEOUT_MS 500
#define DNS_RETRIES    4

/* DNS header (RFC 1035 section 4.1.1). */
struct dns_hdr {
    uint16 id;
    uint16 flags;
    uint16 qdcount;
    uint16 ancount;
    uint16 nscount;
    uint16 arcount;
} __attribute__((packed));

#define DNS_QR      0x8000
#define DNS_RCODE   0x000F
#define DNS_RD      0x0100  /* recursion desired */

/* Cache. */
#define DNS_CACHE_SIZE 8
#define DNS_NAME_MAX   64

struct dns_cache_entry {
    char   name[DNS_NAME_MAX];
    uint32 ip;
    uint32 when;  /* ticks at resolve time */
};

static struct dns_cache_entry dns_cache[DNS_CACHE_SIZE];

/* Pending response state (single outstanding query). */
static volatile uint32 dns_reply_ip;
static volatile int    dns_reply_ready;
static uint16          dns_txid;

/* Encode a hostname into DNS wire format (labels). Returns length. */
static int dns_encode_name(const char *name, uint8 *out, int max)
{
    int pos = 0;
    while (*name && pos < max - 2) {
        int label_start = pos++;
        int label_len = 0;
        while (*name && *name != '.' && pos < max - 1) {
            out[pos++] = *name++;
            label_len++;
        }
        out[label_start] = (uint8)label_len;
        if (*name == '.') name++;
    }
    if (pos < max) out[pos++] = 0;  /* root label */
    return pos;
}

/* Build a DNS A query into a pbuf. Returns total query length. */
static int dns_build_query(struct pbuf *p, const char *name, uint16 id)
{
    pbuf_reset_for_tx(p);

    /* Reserve space for UDP+IP+ETH headers (pbuf_push'd by lower layers). */
    uint8 *buf = pbuf_payload(p);

    struct dns_hdr *hdr = (struct dns_hdr *)buf;
    hdr->id      = htons(id);
    hdr->flags   = htons(DNS_RD);
    hdr->qdcount = htons(1);
    hdr->ancount = 0;
    hdr->nscount = 0;
    hdr->arcount = 0;

    int off = sizeof(struct dns_hdr);
    off += dns_encode_name(name, buf + off, 256 - off);

    /* QTYPE = A (1), QCLASS = IN (1) */
    buf[off++] = 0; buf[off++] = 1;  /* type A */
    buf[off++] = 0; buf[off++] = 1;  /* class IN */

    p->len = off;
    return off;
}

/* Called from udp_input when a packet arrives on our DNS port. */
void dns_input(struct pbuf *p, uint32 src_ip)
{
    (void)src_ip;
    if (p->len < (int)sizeof(struct dns_hdr))
        return;

    struct dns_hdr *hdr = (struct dns_hdr *)pbuf_payload(p);
    if (ntohs(hdr->id) != dns_txid)
        return;
    if (!(ntohs(hdr->flags) & DNS_QR))
        return;  /* not a response */
    if (ntohs(hdr->flags) & DNS_RCODE)
        return;  /* error */
    if (ntohs(hdr->ancount) == 0)
        return;  /* no answers */

    /* Skip the question section. */
    uint8 *data = (uint8 *)pbuf_payload(p) + sizeof(struct dns_hdr);
    uint8 *end = (uint8 *)pbuf_payload(p) + p->len;

    /* Skip QNAME (label sequence ending with 0 or pointer). */
    while (data < end && *data != 0) {
        if ((*data & 0xC0) == 0xC0) { data += 2; goto past_qname; }
        data += *data + 1;
    }
    data++;  /* skip the terminating 0 */
past_qname:
    data += 4;  /* skip QTYPE + QCLASS */

    /* Parse answer RRs looking for type A. */
    int ancount = ntohs(hdr->ancount);
    for (int i = 0; i < ancount && data + 12 <= end; i++) {
        /* Skip NAME (could be pointer or labels). */
        if ((*data & 0xC0) == 0xC0) {
            data += 2;
        } else {
            while (data < end && *data != 0) data += *data + 1;
            data++;
        }

        if (data + 10 > end) break;
        uint16 rtype  = (uint16)((data[0] << 8) | data[1]);
        /* uint16 rclass = (uint16)((data[2] << 8) | data[3]); */
        /* uint32 ttl is at data[4..7] */
        uint16 rdlen  = (uint16)((data[8] << 8) | data[9]);
        data += 10;

        if (rtype == 1 && rdlen == 4 && data + 4 <= end) {
            /* A record: 4-byte IPv4 address. */
            dns_reply_ip = ((uint32)data[0] << 24) |
                           ((uint32)data[1] << 16) |
                           ((uint32)data[2] << 8)  |
                            (uint32)data[3];
            dns_reply_ready = 1;
            wakeup((void *)&dns_reply_ready);
            return;
        }
        data += rdlen;
    }
}

/* Resolve a hostname to an IPv4 address. Returns 0 on failure. */
uint32 dns_resolve(const char *name)
{
    if (net_dns_server == 0)
        return 0;

    /* Check cache. */
    extern volatile uint32 ticks;
    for (int i = 0; i < DNS_CACHE_SIZE; i++) {
        if (dns_cache[i].ip && streq(dns_cache[i].name, name)) {
            /* Expire after 5 minutes. */
            if (ticks - dns_cache[i].when < 300000)
                return dns_cache[i].ip;
            dns_cache[i].ip = 0;
        }
    }

    struct pbuf pkt;

    for (int attempt = 0; attempt < DNS_RETRIES; attempt++) {
        dns_txid = (uint16)(ticks & 0xFFFF) ^ (uint16)(ticks >> 16);
        dns_reply_ready = 0;
        dns_reply_ip = 0;

        dns_build_query(&pkt, name, dns_txid);
        udp_output(&pkt, net_our_ip, DNS_LOCAL_PORT,
                   net_dns_server, DNS_PORT);

        /* Wait for response with timeout. Set sleep_until so the
           timer wakes us even if the DNS response never arrives. */
        uint32 deadline = ticks + DNS_TIMEOUT_MS;
        while (!dns_reply_ready) {
            if ((int)(ticks - deadline) >= 0)
                break;
            if (curproc && (curproc->killed || curproc->pending_sig))
                return 0;
            curproc->sleep_until = deadline;
            sleep((void *)&dns_reply_ready);
            curproc->sleep_until = 0;
        }

        if (dns_reply_ready && dns_reply_ip != 0) {
            /* Cache the result. */
            int slot = -1;
            uint32 oldest = 0xFFFFFFFF;
            for (int i = 0; i < DNS_CACHE_SIZE; i++) {
                if (dns_cache[i].ip == 0) { slot = i; break; }
                if (dns_cache[i].when < oldest) {
                    oldest = dns_cache[i].when;
                    slot = i;
                }
            }
            if (slot >= 0) {
                strcopy(dns_cache[slot].name, name, DNS_NAME_MAX);
                dns_cache[slot].ip = dns_reply_ip;
                dns_cache[slot].when = ticks;
            }

            klog("dns", "%s -> %u.%u.%u.%u",
                 name,
                 (dns_reply_ip >> 24) & 0xFF,
                 (dns_reply_ip >> 16) & 0xFF,
                 (dns_reply_ip >> 8) & 0xFF,
                  dns_reply_ip & 0xFF);
            return dns_reply_ip;
        }
    }

    klog("dns", "%s: resolve failed", name);
    return 0;
}
