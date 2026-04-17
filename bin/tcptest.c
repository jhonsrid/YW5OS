/*
 * tcptest - TCP/IP test suite.
 *
 * Tests DNS, ICMP, TCP, and HTTP against the host test server
 * (tools/tcptest.py) running on the QEMU/86Box host.
 *
 * Usage:  tcptest [host_ip]
 *         Default host is 10.0.2.2 (QEMU SLIRP gateway).
 *
 * Run the host server first:  ./tools/tcptest.py
 */

#include "ulib.h"

#define HTTP_PORT 7770
#define ECHO_PORT 7771

static uint32 host_ip;
static int pass_count, fail_count;

static void pass(const char *name)
{
    printf("  PASS  %s\n", name);
    pass_count++;
}

static void fail(const char *name, const char *reason)
{
    printf("  FAIL  %s: %s\n", name, reason);
    fail_count++;
}

/* ---- Test: ICMP ping ---- */

static void test_ping(void)
{
    int rtt = ping(host_ip, 1);
    if (rtt >= 0)
        pass("ping");
    else
        fail("ping", "timeout");
}

/* ---- Test: DNS resolve ---- */

static void test_dns(void)
{
    /* Resolve the QEMU SLIRP built-in name. SLIRP's DNS
       resolves any name, so this tests the DNS path. */
    uint32 ip = resolve("gateway.slirp");
    if (ip != 0)
        pass("dns_resolve");
    else {
        /* Try resolving the gateway IP as a fallback test. */
        ip = resolve("example.com");
        if (ip != 0)
            pass("dns_resolve (example.com)");
        else
            fail("dns_resolve", "returned 0");
    }
}

/* ---- Test: TCP echo ---- */

static void test_tcp_echo(void)
{
    int fd = socket();
    if (fd < 0) { fail("tcp_echo", "socket failed"); return; }
    if (connect(fd, host_ip, ECHO_PORT) < 0) {
        fail("tcp_echo", "connect failed");
        close(fd);
        return;
    }

    const char *msg = "hello yw5os";
    int msglen = strlen(msg);
    if (write(fd, msg, msglen) != msglen) {
        fail("tcp_echo", "write failed");
        close(fd);
        return;
    }

    /* Half-close so the echo server knows we're done sending. */
    /* (No shutdown() syscall, so just read what we can.) */
    char buf[64];
    int got = 0;
    /* Read with a short timeout -- use usleep + non-blocking approach.
       Since we can't set socket timeout, just try reading. */
    int n = read(fd, buf, sizeof(buf));
    if (n > 0) got = n;
    close(fd);

    if (got == msglen && memmove(buf, buf, 0) == buf /* always true */ &&
        buf[0] == 'h' && buf[4] == 'o') {
        pass("tcp_echo");
    } else if (got > 0) {
        fail("tcp_echo", "wrong data");
    } else {
        fail("tcp_echo", "no data received");
    }
}

/* ---- Test: TCP large transfer ---- */

static void test_tcp_large(void)
{
    int status = 0;
    char url[64];
    snprintf(url, sizeof(url), "http://%u.%u.%u.%u:%d/size/4000",
             (host_ip >> 24) & 0xFF, (host_ip >> 16) & 0xFF,
             (host_ip >> 8) & 0xFF, host_ip & 0xFF, HTTP_PORT);

    /* Use /dev/null as output to just count bytes. */
    int devnull = open("/dev/null", O_WRONLY);
    if (devnull < 0) { fail("tcp_large", "open /dev/null"); return; }

    int nbytes = http_get(url, devnull, &status);
    close(devnull);

    if (status == 200 && nbytes == 4000)
        pass("tcp_large (4000 bytes)");
    else if (status == 200) {
        char msg[32];
        snprintf(msg, sizeof(msg), "got %d bytes, expected 4000", nbytes);
        fail("tcp_large", msg);
    } else {
        fail("tcp_large", "http_get failed");
    }
}

/* ---- Test: HTTP GET basic ---- */

static void test_http_get(void)
{
    char url[64];
    snprintf(url, sizeof(url), "http://%u.%u.%u.%u:%d/",
             (host_ip >> 24) & 0xFF, (host_ip >> 16) & 0xFF,
             (host_ip >> 8) & 0xFF, host_ip & 0xFF, HTTP_PORT);

    /* Capture output to a pipe. */
    int pfd[2];
    if (pipe(pfd) < 0) { fail("http_get", "pipe failed"); return; }

    int status = 0;
    int nbytes = http_get(url, pfd[1], &status);
    close(pfd[1]);

    char buf[64] = {0};
    int got = read(pfd[0], buf, sizeof(buf) - 1);
    close(pfd[0]);

    if (status == 200 && got >= 2 && buf[0] == 'O' && buf[1] == 'K')
        pass("http_get (/)");
    else {
        char msg[64];
        snprintf(msg, sizeof(msg), "status=%d bytes=%d", status, nbytes);
        fail("http_get", msg);
    }
}

/* ---- Test: HTTP status codes ---- */

static void test_http_status(void)
{
    char url[64];
    int devnull = open("/dev/null", O_WRONLY);
    if (devnull < 0) { fail("http_status", "open /dev/null"); return; }

    snprintf(url, sizeof(url), "http://%u.%u.%u.%u:%d/status/404",
             (host_ip >> 24) & 0xFF, (host_ip >> 16) & 0xFF,
             (host_ip >> 8) & 0xFF, host_ip & 0xFF, HTTP_PORT);

    int status = 0;
    http_get(url, devnull, &status);
    close(devnull);

    if (status == 404)
        pass("http_status (404)");
    else {
        char msg[32];
        snprintf(msg, sizeof(msg), "expected 404, got %d", status);
        fail("http_status", msg);
    }
}

/* ---- Test: HTTP Host header ---- */

static void test_http_host_header(void)
{
    char url[64];
    snprintf(url, sizeof(url), "http://%u.%u.%u.%u:%d/headers",
             (host_ip >> 24) & 0xFF, (host_ip >> 16) & 0xFF,
             (host_ip >> 8) & 0xFF, host_ip & 0xFF, HTTP_PORT);

    int pfd[2];
    if (pipe(pfd) < 0) { fail("http_host", "pipe failed"); return; }

    int status = 0;
    http_get(url, pfd[1], &status);
    close(pfd[1]);

    char buf[256] = {0};
    read(pfd[0], buf, sizeof(buf) - 1);
    close(pfd[0]);

    if (status == 200 && strstr(buf, "Host:") != 0)
        pass("http_host_header");
    else
        fail("http_host_header", "Host header not echoed");
}

/* ---- Test: multiple sequential connections ---- */

static void test_multi_connect(void)
{
    int ok = 0;
    for (int i = 0; i < 3; i++) {
        char url[64];
        snprintf(url, sizeof(url), "http://%u.%u.%u.%u:%d/",
                 (host_ip >> 24) & 0xFF, (host_ip >> 16) & 0xFF,
                 (host_ip >> 8) & 0xFF, host_ip & 0xFF, HTTP_PORT);
        int devnull = open("/dev/null", O_WRONLY);
        int status = 0;
        http_get(url, devnull, &status);
        close(devnull);
        if (status == 200) ok++;
    }
    if (ok == 3)
        pass("multi_connect (3x)");
    else {
        char msg[32];
        snprintf(msg, sizeof(msg), "%d/3 succeeded", ok);
        fail("multi_connect", msg);
    }
}

/* ---- Main ---- */

int main(int argc, char **argv)
{
    if (argc >= 2) {
        host_ip = inet_addr(argv[1]);
    } else {
        host_ip = inet_addr("10.0.2.2");  /* QEMU SLIRP gateway */
    }

    if (host_ip == 0) {
        printf("tcptest: bad host IP\n");
        return 1;
    }

    printf("tcptest: host %u.%u.%u.%u, http=%d, echo=%d\n",
           (host_ip >> 24) & 0xFF, (host_ip >> 16) & 0xFF,
           (host_ip >> 8) & 0xFF, host_ip & 0xFF,
           HTTP_PORT, ECHO_PORT);
    printf("  (run tools/tcptest.py on host first)\n\n");

    test_ping();
    test_dns();
    test_tcp_echo();
    test_http_get();
    test_http_status();
    test_http_host_header();
    test_tcp_large();
    test_multi_connect();

    printf("\n%d passed, %d failed\n", pass_count, fail_count);
    return fail_count > 0 ? 1 : 0;
}
