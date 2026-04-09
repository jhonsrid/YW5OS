/*
 * echod.c - Tiny TCP echo server.
 *
 * Listens on the port given on the command line (default 23) and
 * echoes back whatever it receives, line by line, until the peer
 * closes. Then loops to accept the next connection. Ctrl-C exits.
 *
 * Usage:  echod [port]
 *
 * Test from the host once the network is up:
 *
 *   $ echo hello | nc localhost 2323
 *   hello
 *
 * (assuming the QEMU `hostfwd=tcp::2323-10.0.2.15:23` from the
 *  Makefile is mapping host port 2323 to guest port 23.)
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    int port = 23;
    if (argc >= 2)
        port = atoi(argv[1]);

    int s = socket();
    if (s < 0) {
        printf("echod: socket() failed\n");
        exit(1);
    }
    if (bind(s, port) < 0) {
        printf("echod: bind(%d) failed\n", port);
        exit(1);
    }
    if (listen(s) < 0) {
        printf("echod: listen() failed\n");
        exit(1);
    }
    printf("echod: listening on port %d\n", port);

    for (;;) {
        int c = accept(s);
        if (c < 0) {
            printf("echod: accept() failed\n");
            break;
        }
        printf("echod: client connected on fd %d\n", c);

        char buf[256];
        int n;
        while ((n = read(c, buf, sizeof(buf))) > 0)
            write(c, buf, n);

        printf("echod: client disconnected\n");
        close(c);
    }

    close(s);
    return 0;
}
