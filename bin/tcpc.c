/*
 * tcpc - tiny TCP client.
 *
 * Usage:  tcpc A.B.C.D PORT [message...]
 *
 * Connects to the given host/port via the new connect() syscall,
 * sends the joined message arguments, then reads any response and
 * prints it to stdout until the peer closes. Useful for testing
 * the active-open path against a host-side `nc -l` listener.
 */

#include "ulib.h"

static unsigned int parse_ip(const char *s)
{
    unsigned int ip = 0;
    for (int part = 0; part < 4; part++) {
        unsigned int v = 0;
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

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: tcpc HOST PORT [message...]\n");
        exit(1);
    }
    unsigned int ip = parse_ip(argv[1]);
    if (ip == 0) {
        printf("tcpc: bad IP %s\n", argv[1]);
        exit(1);
    }
    int port = atoi(argv[2]);

    int s = socket();
    if (s < 0) { printf("tcpc: socket failed\n"); exit(1); }

    if (connect(s, ip, port) < 0) {
        printf("tcpc: connect failed\n");
        exit(1);
    }
    printf("tcpc: connected\n");

    /* Build the message from the remaining argv. */
    if (argc > 3) {
        char buf[256];
        int len = 0;
        for (int i = 3; i < argc && len < (int)sizeof(buf) - 1; i++) {
            int wl = strlen(argv[i]);
            if (i > 3 && len < (int)sizeof(buf) - 1) buf[len++] = ' ';
            for (int j = 0; j < wl && len < (int)sizeof(buf) - 1; j++)
                buf[len++] = argv[i][j];
        }
        if (len < (int)sizeof(buf)) buf[len++] = '\n';
        write(s, buf, len);
    }

    /* Drain any reply until the peer closes. */
    char rbuf[256];
    for (;;) {
        int n = read(s, rbuf, sizeof(rbuf));
        if (n <= 0) break;
        write(1, rbuf, n);
    }

    close(s);
    return 0;
}
