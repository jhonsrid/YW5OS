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

    /* System services to launch once at boot, after kernel init has
       completed but before the interactive shell starts. Each entry
       is a NULL-terminated argv. Services are fire-and-forget: init
       will reap their zombies in its wait loop but won't restart
       them if they exit. */
    static char *services[][4] = {
        { "/bin/telnetd", 0 },
    };
    int nservices = sizeof(services) / sizeof(services[0]);
    for (int i = 0; i < nservices; i++) {
        int spid = fork();
        if (spid < 0) {
            printf("init: fork for %s failed\n", services[i][0]);
            continue;
        }
        if (spid == 0) {
            exec(services[i][0], services[i]);
            printf("init: exec %s failed\n", services[i][0]);
            exit(1);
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
