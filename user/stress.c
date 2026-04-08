/*
 * stress.c - Kernel syscall + IRQ stress test.
 *
 * Hammers the kernel with a mix of syscalls in a tight loop to flush
 * out races, leaks, and edge cases. Designed to be run in multiple
 * parallel copies via the shell's `&` operator:
 *
 *   $ stress &
 *   $ stress &
 *   $ stress &
 *   $ jobs
 *
 * Each iteration drives several different code paths:
 *   - Tight cheap syscalls (getpid, uptime_us)
 *     → exercises the syscall entry/exit path under load.
 *   - sbrk grow + shrink via malloc/free
 *     → exercises uvm allocation and pgdir page-table manipulation.
 *   - usleep with a varying short interval
 *     → exercises the yield-loop, the cli/sti window inside it, and
 *       the scheduler's swtch path that previously raced with IRQs.
 *   - OPL3 register write
 *     → was the original crash repro vector (heavy outb traffic
 *       through the syscall path). Writes to a harmless operator
 *       volume register so nothing audible happens.
 *   - Periodic fork that immediately exits, parent waits
 *     → exercises proc-table allocation, copyuvm, freevm, and the
 *       wait/zombie reap path.
 *   - Periodic kill(getpid(), 0)
 *     → exercises the signal-send path with a no-op signal.
 *
 * Runs forever. Ctrl-C exits cleanly. Prints a progress line every
 * N iterations so you can see each copy is making progress.
 */

#include "ulib.h"

#define REPORT_EVERY  1000

static volatile int stop;

static void on_sigint(int sig)
{
    (void)sig;
    stop = 1;
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    signal(SIGINT, on_sigint);

    int pid = getpid();
    unsigned int seed = (unsigned int)pid * 1103515245u
                        + (unsigned int)uptime_us();

    printf("stress[%d]: starting\n", pid);

    int iter = 0;
    int forks_done = 0;
    int sigs_sent  = 0;

    while (!stop) {
        iter++;

        /* Cheap syscalls in a tight burst. */
        for (int i = 0; i < 32; i++) {
            (void)getpid();
            (void)uptime_us();
        }

        /* Grow/shrink heap via malloc/free. */
        int sz = 64 + (int)((seed = seed * 1103515245u + 12345u) & 0x3FF);
        char *buf = malloc(sz);
        if (buf) {
            /* Touch the allocation so the kernel actually maps the
               new pages — sbrk only grows the user break, real
               page mappings happen on first access via pgflt. */
            for (int i = 0; i < sz; i += 64)
                buf[i] = (char)i;
            free(buf);
        }

        /* OPL3 write — register 0x40 is operator 0's total level.
           Writing to it without a key-on is silent. Cycles through
           all 64 valid attenuation values. */
        opl3(0x40, (iter & 0x3F) << 1);

        /* Yield with a varying short interval (0..511 us). */
        usleep((seed >> 8) & 0x1FF);

        /* Periodic fork-and-exit cycle. */
        if ((iter & 0x1F) == 0) {
            int cpid = fork();
            if (cpid == 0) {
                /* Child: do a few syscalls then exit. */
                for (int i = 0; i < 8; i++)
                    (void)getpid();
                exit(0);
            }
            if (cpid > 0) {
                int st;
                wait2(&st);
                forks_done++;
            }
        }

        /* Periodic no-op signal to ourselves. signal 0 isn't a real
           signal so the kernel just validates the pid and returns;
           it exercises the sendsig path without actually delivering. */
        if ((iter & 0x3F) == 0) {
            kill(pid, 0);
            sigs_sent++;
        }

        if ((iter % REPORT_EVERY) == 0)
            printf("stress[%d]: %d iters, %d forks, %d sigs\n",
                   pid, iter, forks_done, sigs_sent);
    }

    printf("stress[%d]: stopped after %d iters (%d forks, %d sigs)\n",
           pid, iter, forks_done, sigs_sent);
    return 0;
}
