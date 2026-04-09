/*
 * ping - send ICMP echo requests and print round-trip times.
 *
 * Usage:  ping HOST [count]
 *
 * Sends one echo request per second via the ping() syscall, prints
 * the RTT (or "timeout"), and stops after `count` requests (default
 * 5). Ctrl-C exits with a final summary.
 */

#include "ulib.h"

static unsigned int parse_ip(const char *s)
{
    unsigned int ip = 0;
    for (int part = 0; part < 4; part++) {
        unsigned int v = 0;
        if (*s < '0' || *s > '9') return 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (unsigned)(*s - '0');
            s++;
        }
        if (v > 255) return 0;
        ip = (ip << 8) | v;
        if (part < 3) {
            if (*s != '.') return 0;
            s++;
        }
    }
    return ip;
}

static volatile int stop;
static int sent, recvd;

static void on_sigint(int sig)
{
    (void)sig;
    stop = 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: ping HOST [count]\n");
        exit(1);
    }
    unsigned int ip = parse_ip(argv[1]);
    if (ip == 0) {
        printf("ping: bad IP %s\n", argv[1]);
        exit(1);
    }
    int count = (argc >= 3) ? atoi(argv[2]) : 5;
    if (count <= 0) count = 5;

    signal(SIGINT, on_sigint);

    printf("PING %d.%d.%d.%d  32 bytes payload\n",
           (ip >> 24) & 0xFF, (ip >> 16) & 0xFF,
           (ip >>  8) & 0xFF,  ip        & 0xFF);

    for (int seq = 1; seq <= count && !stop; seq++) {
        int rtt = ping(ip, seq);
        sent++;
        if (rtt < 0) {
            printf("seq=%d  timeout\n", seq);
        } else {
            recvd++;
            int ms  = rtt / 1000;
            int us  = rtt % 1000;
            printf("seq=%d  time=%d.%03d ms\n", seq, ms, us);
        }
        if (seq < count && !stop)
            sleep(1);
    }

    int loss = sent ? ((sent - recvd) * 100) / sent : 0;
    printf("--- %d.%d.%d.%d ping statistics ---\n",
           (ip >> 24) & 0xFF, (ip >> 16) & 0xFF,
           (ip >>  8) & 0xFF,  ip        & 0xFF);
    printf("%d sent, %d received, %d%% loss\n", sent, recvd, loss);
    return recvd > 0 ? 0 : 1;
}
