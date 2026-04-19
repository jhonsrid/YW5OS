/*
 * http.c - Minimal HTTP/1.0 client library.
 *
 * Part of libc.so. Provides URL parsing, IP address conversion,
 * and HTTP GET with response parsing. Uses the kernel DNS resolver
 * for hostname lookup.
 */

#include "ulib.h"
#include "tls.h"

/* Hostname from the last http_parse_url call, used for the Host header. */
char http_hostname[64];
int  http_is_https;  /* set by http_parse_url */

/* Parse "1.2.3.4" into a uint32 IP address.
 * If the string isn't a valid dotted-quad, falls back to DNS.
 * Returns 0 on failure. */
uint32 inet_addr(const char *s)
{
    /* Try dotted-quad first. */
    const char *p = s;
    uint32 addr = 0;
    int ok = 1;
    for (int i = 0; i < 4 && ok; i++) {
        uint32 octet = 0;
        if (*p < '0' || *p > '9') { ok = 0; break; }
        while (*p >= '0' && *p <= '9')
            octet = octet * 10 + (*p++ - '0');
        if (octet > 255) { ok = 0; break; }
        addr = (addr << 8) | octet;
        if (i < 3) {
            if (*p != '.') { ok = 0; break; }
            p++;
        }
    }
    if (ok && (*p == 0 || *p == '/' || *p == ':'))
        return addr;

    /* Not a dotted-quad -- try DNS. */
    return resolve(s);
}

/* Parse a URL into host IP, port, and path components.
 * url:  "http://1.2.3.4[:port]/path"
 * Returns 0 on success, -1 on error. */
int http_parse_url(const char *url, uint32 *host_ip, int *port,
                   char *path, int pathmax)
{
    /* Skip scheme. */
    http_is_https = 0;
    if (strncmp(url, "https://", 8) == 0) {
        http_is_https = 1;
        url += 8;
    } else if (strncmp(url, "http://", 7) == 0) {
        url += 7;
    }

    /* Extract host (up to ':', '/', or end). */
    char hostbuf[64];
    int hlen = 0;
    while (*url && *url != ':' && *url != '/' && hlen < 63)
        hostbuf[hlen++] = *url++;
    hostbuf[hlen] = 0;

    memmove(http_hostname, hostbuf, hlen + 1);

    *host_ip = inet_addr(hostbuf);
    if (*host_ip == 0) return -1;

    /* Optional port. */
    *port = http_is_https ? 443 : 80;
    if (*url == ':') {
        url++;
        *port = atoi(url);
        while (*url >= '0' && *url <= '9') url++;
    }

    /* Path (default "/"). */
    if (*url == '/') {
        int plen = strlen(url);
        if (plen >= pathmax) plen = pathmax - 1;
        memmove(path, url, plen);
        path[plen] = 0;
    } else {
        path[0] = '/';
        path[1] = 0;
    }

    return 0;
}

/* Find a header value in the raw header block. Case-insensitive name match.
 * Copies value (up to vmax-1 chars) into val. Returns 1 if found. */
static int find_header(const char *hdr, const char *name, char *val, int vmax)
{
    int nlen = strlen(name);
    const char *p = hdr;
    while (*p) {
        /* Match "Name:" at start of line (case-insensitive). */
        int match = 1;
        for (int i = 0; i < nlen && p[i]; i++) {
            char a = p[i], b = name[i];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) { match = 0; break; }
        }
        if (match && p[nlen] == ':') {
            p += nlen + 1;
            while (*p == ' ') p++;
            int i = 0;
            while (*p && *p != '\r' && *p != '\n' && i < vmax - 1)
                val[i++] = *p++;
            val[i] = 0;
            return 1;
        }
        /* Skip to next line. */
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return 0;
}

/* Perform an HTTP GET and write the response body to out_fd.
 * Follows up to 5 redirects (301, 302, 307, 308).
 * Returns: number of body bytes written, or -1 on error.
 * If status_out is non-NULL, the final HTTP status code is stored there. */
int http_get(const char *url, int out_fd, int *status_out)
{
    char cur_url[512];
    int ulen = strlen(url);
    if (ulen >= (int)sizeof(cur_url)) ulen = sizeof(cur_url) - 1;
    memmove(cur_url, url, ulen);
    cur_url[ulen] = 0;

    for (int redirects = 0; redirects < 5; redirects++) {
        uint32 host_ip;
        int port;
        char path[256];

        if (http_parse_url(cur_url, &host_ip, &port, path, sizeof(path)) < 0)
            return -1;

        int fd = socket();
        if (fd < 0) return -1;
        if (connect(fd, host_ip, port) < 0) {
            close(fd);
            return -1;
        }

        /* TLS handshake for HTTPS */
        tls_conn_t *tls = 0;
        if (http_is_https) {
            tls = tls_connect(fd, http_hostname);
            if (!tls) { close(fd); return -1; }
        }

        char req[512];
        int rlen = snprintf(req, sizeof(req),
                            "GET %s HTTP/1.0\r\n"
                            "Host: %s\r\n"
                            "Connection: close\r\n"
                            "User-Agent: yw5os/yget\r\n"
                            "\r\n",
                            path, http_hostname);
        uint32 ht0 = uptime_us(), ht1;
        int wok = tls ? tls_write(tls, req, rlen)
                      : write(fd, req, rlen);
        if (wok != rlen) {
            if (tls) tls_close(tls); else close(fd);
            return -1;
        }
        ht1 = uptime_us();
        if (tls && tls_debug) printf("  tls: send request: %u ms\n", (ht1-ht0)/1000);
        ht0 = ht1;

        /* Read response headers in bulk, scanning for \r\n\r\n. */
        char hdr[2048];
        int hpos = 0;
        int header_done = 0;
        int status = 0;
        int body_start = 0;   /* offset in hdr where body begins */

        while (!header_done && hpos < (int)sizeof(hdr) - 1) {
            int n = tls ? tls_read(tls, hdr + hpos, (int)sizeof(hdr) - 1 - hpos)
                        : read(fd, hdr + hpos, (int)sizeof(hdr) - 1 - hpos);
            if (n <= 0) break;
            hpos += n;
            /* Scan for \r\n\r\n in what we have. */
            for (int i = (hpos - n > 3 ? hpos - n - 3 : 0); i <= hpos - 4; i++) {
                if (hdr[i]=='\r' && hdr[i+1]=='\n' &&
                    hdr[i+2]=='\r' && hdr[i+3]=='\n') {
                    header_done = 1;
                    body_start = i + 4;
                    break;
                }
            }
        }
        hdr[header_done ? body_start : hpos] = 0;
        ht1 = uptime_us();
        if (tls && tls_debug) printf("  tls: recv headers: %u ms\n", (ht1-ht0)/1000);
        ht0 = ht1;

        { char *sp = strchr(hdr, ' '); if (sp) status = atoi(sp + 1); }

        /* Handle redirects. */
        if (status == 301 || status == 302 ||
            status == 307 || status == 308) {
            char loc[512];
            if (find_header(hdr, "Location", loc, sizeof(loc))) {
                /* Drain and close this connection. */
                if (tls) tls_close(tls); else close(fd);
                /* Absolute URL? */
                if (strncmp(loc, "http://", 7) == 0 ||
                    strncmp(loc, "https://", 8) == 0) {
                    int ll = strlen(loc);
                    if (ll >= (int)sizeof(cur_url)) ll = sizeof(cur_url) - 1;
                    memmove(cur_url, loc, ll);
                    cur_url[ll] = 0;
                } else {
                    /* Relative URL: prepend scheme+host. */
                    snprintf(cur_url, sizeof(cur_url),
                             "http://%s%s", http_hostname, loc);
                }
                continue;  /* retry with new URL */
            }
            /* No Location header -- fall through to return body. */
        }

        if (status_out) *status_out = status;

        /* Write any body data that arrived with the header read. */
        char buf[4096];
        int body_total = 0;
        if (body_start < hpos) {
            int extra = hpos - body_start;
            write(out_fd, hdr + body_start, extra);
            body_total += extra;
        }

        /* Read remaining body. */
        int n;
        while ((n = tls ? tls_read(tls, buf, sizeof(buf))
                        : read(fd, buf, sizeof(buf))) > 0) {
            write(out_fd, buf, n);
            body_total += n;
        }

        ht1 = uptime_us();
        if (tls && tls_debug) printf("  tls: recv body: %u ms\n", (ht1-ht0)/1000);
        if (tls) tls_close(tls); else close(fd);
        return body_total;
    }

    return -1;  /* too many redirects */
}
