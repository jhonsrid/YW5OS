/*
 * time - Time how long a command takes to run.
 *
 * Usage: time <command> [args...]
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: time <command> [args...]\n");
        return 1;
    }

    uint32 start = uptime_us();

    int pid = fork();
    if (pid < 0) {
        printf("time: fork failed\n");
        return 1;
    }
    if (pid == 0) {
        exec(argv[1], argv + 1);
        if (argv[1][0] != '/') {
            char path[64];
            snprintf(path, sizeof(path), "/bin/%s", argv[1]);
            exec(path, argv + 1);
        }
        printf("time: %s: not found\n", argv[1]);
        exit(1);
    }

    int status;
    wait2(&status);
    uint32 end = uptime_us();

    uint32 elapsed = end - start;
    uint32 ms = elapsed / 1000;
    printf("\nreal\t%u.%03us\n", ms / 1000, ms % 1000);

    return status;
}
