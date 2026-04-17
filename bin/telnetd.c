/*
 * telnetd - Remote shell over TCP with telnet negotiation.
 *
 * Listens on port 23. Each accepted connection is forked off into a
 * child that wires the socket to fd 0/1/2 and execs /bin/sh, giving
 * the remote peer a shell session.
 *
 * Sends IAC negotiation at connect time to put the client into
 * character-at-a-time mode with server-side echo. Works with real
 * telnet clients (macOS/Linux `telnet`, PuTTY, etc.) and raw TCP
 * clients (`nc`).
 *
 * Started automatically by /bin/init at boot.
 */

#include "ulib.h"

#define PORT 23

/* Telnet IAC negotiation to switch client to character mode.
   IAC WILL ECHO        -- server handles echo
   IAC WILL SGA         -- suppress go-ahead (enables char mode)
   IAC DO SGA           -- ask client to suppress GA too
   IAC WILL LINEMODE    -- disable client-side line editing (some clients)
   IAC DONT LINEMODE    -- explicitly disable linemode */
static const unsigned char iac_init[] = {
    255, 251, 1,    /* IAC WILL ECHO */
    255, 251, 3,    /* IAC WILL SGA */
    255, 253, 3,    /* IAC DO SGA */
};

/* Silent service: telnetd inherits init's stdio (the kernel console),
   so any printf would interleave with kernel log output. We close
   stdio early and stay quiet -- failures just cause the service to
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

            /* Send IAC negotiation to switch client to char mode. */
            write(c, (const char *)iac_init, sizeof(iac_init));

            /* Wire socket to fd 0 and enable tty mode BEFORE exec
               so IAC responses from the client are filtered. */
            dup2(c, 0);
            dup2(c, 1);
            dup2(c, 2);
            if (c > 2)
                close(c);
            /* Enable tty mode so IAC replies are stripped and
               Ctrl-C delivers SIGINT. PID survives exec. */
            settty(getpid());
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
