/*
 * telnetd - Inetd-style remote shell over TCP.
 *
 * Listens on port 23. Each accepted connection is forked off into a
 * child that wires the socket to fd 0/1/2 and execs /bin/sh, giving
 * the remote peer a shell session.
 *
 * Not real telnet — there's no IAC option negotiation, so it's only
 * usable from a raw TCP client like `nc localhost 2323` (with the
 * QEMU hostfwd from the Makefile mapping host 2323 → guest 23).
 * A real telnet client will see a few junk bytes from its own IAC
 * negotiation echoed back, but the shell still works.
 *
 * Started automatically by /bin/init at boot.
 */

#include "ulib.h"

#define PORT 23

/* Silent service: telnetd inherits init's stdio (the kernel console),
   so any printf would interleave with kernel log output. We close
   stdio early and stay quiet — failures just cause the service to
   exit, which init's wait loop reaps. */
int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    close(0);
    close(1);
    close(2);

    int s = socket();
    if (s < 0)
        exit(1);
    if (bind(s, PORT) < 0)
        exit(1);
    if (listen(s) < 0)
        exit(1);

    for (;;) {
        /* Reap any finished session children before blocking in
           accept(), so they don't pile up as zombies. */
        for (;;) {
            int st;
            if (waitnh(&st) <= 0) break;
        }

        int c = accept(s);
        if (c < 0)
            break;

        int pid = fork();
        if (pid < 0) {
            close(c);
            continue;
        }
        if (pid == 0) {
            /* Child: wire the socket to stdio and exec the shell.
               Close the listener so we don't keep its fd alive into
               the shell session. */
            close(s);
            dup2(c, 0);
            dup2(c, 1);
            dup2(c, 2);
            if (c > 2)
                close(c);
            char *sh_argv[] = { "sh", 0 };
            exec("/bin/sh", sh_argv);
            exit(1);
        }
        /* Parent: hand the connection off to the child. */
        close(c);
    }

    close(s);
    return 1;
}
