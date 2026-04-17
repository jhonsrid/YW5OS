/*
 * init.c - First user program (PID 1)
 *
 * Opens the console, then forks and execs the shell.
 * Parent loops calling wait() to reap orphan zombies.
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    /* Open console if not already open (fd 0 should be set by initcode) */
    if (open("/dev/console", O_RDWR) < 0) {
        mknod("/dev/console", 1, 0);
        open("/dev/console", O_RDWR);
    }
    dup(0);  /* stdout */
    dup(0);  /* stderr */

    /* Set clock from /etc/epoch if it exists */
    {
        int efd = open("/etc/epoch", O_RDONLY);
        if (efd >= 0) {
            char ebuf[16] = {0};
            read(efd, ebuf, 15);
            close(efd);
            unsigned int epoch = (unsigned int)strtoul(ebuf, NULL, 10);
            if (epoch > 0)
                setclock(epoch);
        }
    }

    /* Launch services listed in /etc/autoexec.txt, one per line.
       Lines starting with '#' are comments. Services are fire-and-
       forget: init reaps their zombies but won't restart them. */
    {
        int afd = open("/etc/autoexec.txt", O_RDONLY);
        if (afd >= 0) {
            char buf[256];
            char line[128];
            int lpos = 0;
            int n;
            while ((n = read(afd, buf, sizeof(buf))) > 0) {
                for (int i = 0; i < n; i++) {
                    if (buf[i] == '\n' || buf[i] == '\r') {
                        line[lpos] = 0;
                        /* Skip empty lines and comments. */
                        if (lpos > 0 && line[0] != '#') {
                            int spid = fork();
                            if (spid < 0) {
                                printf("init: fork for %s failed\n", line);
                            } else if (spid == 0) {
                                char *argv[] = { line, 0 };
                                exec(line, argv);
                                printf("init: exec %s failed\n", line);
                                exit(1);
                            }
                        }
                        lpos = 0;
                    } else if (lpos < (int)sizeof(line) - 1) {
                        line[lpos++] = buf[i];
                    }
                }
            }
            /* Handle last line without trailing newline. */
            if (lpos > 0 && line[0] != '#') {
                line[lpos] = 0;
                int spid = fork();
                if (spid < 0) {
                    printf("init: fork for %s failed\n", line);
                } else if (spid == 0) {
                    char *argv[] = { line, 0 };
                    exec(line, argv);
                    printf("init: exec %s failed\n", line);
                    exit(1);
                }
            }
            close(afd);
        }
    }

    printf("starting shell...\n");

    for (;;) {
        int pid = fork();
        if (pid < 0) {
            printf("init: fork failed\n");
            exit(1);
        }
        if (pid == 0) {
            /* Child: exec shell */
            char *sh_argv[] = { "sh", 0 };
            exec("/bin/sh", sh_argv);
            printf("init: exec /bin/sh failed\n");
            exit(1);
        }
        /* Parent: wait for shell to exit, then restart it */
        for (;;) {
            int wpid = wait();
            if (wpid == pid)
                break;
            /* Reap any other zombie children */
        }
    }
}
