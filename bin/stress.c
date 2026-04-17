/*
 * stress.c - Kernel syscall + IRQ stress test with leak detection.
 *
 * Hammers the kernel with a mix of syscalls in a tight loop to flush
 * out races, leaks, and edge cases. Includes a memory-leak checker
 * that snapshots free page counts via the meminfo syscall and flags
 * any steady decline.
 *
 * Designed to be run in multiple parallel copies via the shell's `&`
 * operator:
 *
 *   $ stress &
 *   $ stress &
 *   $ stress &
 *   $ jobs
 *
 * Each iteration drives several different code paths:
 *   - Tight cheap syscalls (getpid, uptime_us)
 *   - sbrk grow + shrink via malloc/free
 *   - usleep with a varying short interval
 *   - OPL3 register write (silent -- harmless volume register)
 *   - Periodic fork that immediately exits, parent waits
 *   - Periodic kill(getpid(), 0) -- no-op signal path exercise
 *   - Periodic pipe create + close
 *   - Periodic meminfo snapshot for leak detection
 *
 * Runs forever. Ctrl-C exits with a summary including leak report.
 */

#include "ulib.h"

#define REPORT_EVERY  1000
#define LEAK_CHECK_EVERY 500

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

    /* Warm up the malloc heap before snapshotting free memory,
       so the initial sbrk growth doesn't show as a false leak. */
    free(malloc(64));

    struct meminfo mi_start;
    int have_meminfo = (meminfo(&mi_start) == 0);
    uint32 free_start = have_meminfo ? mi_start.free : 0;
    uint32 free_prev  = free_start;
    int leak_warnings = 0;
    int leak_total_kb = 0;

    printf("stress[%d]: starting (free=%u KiB)\n",
           pid, free_start / 1024);

    int iter = 0;
    int forks_done = 0;
    int sigs_sent  = 0;
    int pipes_done = 0;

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
            for (int i = 0; i < sz; i += 64)
                buf[i] = (char)i;
            free(buf);
        }

        /* OPL3 write -- register 0x40 is operator 0's total level.
           Writing to it without a key-on is silent. */
        opl3(0x40, (iter & 0x3F) << 1);

        /* Yield with a varying short interval (0..511 us). */
        usleep((seed >> 8) & 0x1FF);

        /* Periodic fork-and-exit cycle. */
        if ((iter & 0x1F) == 0) {
            int cpid = fork();
            if (cpid == 0) {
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

        /* Periodic pipe create + close -- exercises kalloc/kfree for
           the pipe page and the file table alloc/dealloc path. */
        if ((iter & 0x3F) == 0) {
            int pfd[2];
            if (pipe(pfd) == 0) {
                write(pfd[1], "x", 1);
                char tmp;
                read(pfd[0], &tmp, 1);
                close(pfd[0]);
                close(pfd[1]);
                pipes_done++;
            }
        }

        /* Periodic no-op signal to ourselves. */
        if ((iter & 0x3F) == 0) {
            kill(pid, 0);
            sigs_sent++;
        }

        /* Leak check: snapshot free memory and compare to previous.
           A one-time drop is normal (caches warming up). A steady
           decline across multiple checks indicates a real leak. */
        if (have_meminfo && (iter % LEAK_CHECK_EVERY) == 0) {
            struct meminfo mi;
            if (meminfo(&mi) == 0) {
                int delta = (int)(mi.free - free_prev);
                if (delta < -4096) {
                    /* Lost more than 1 page since last check. */
                    leak_warnings++;
                    leak_total_kb += (int)(-(delta / 1024));
                    printf("stress[%d]: LEAK? free %u -> %u KiB "
                           "(-%u KiB, warning #%d)\n",
                           pid, free_prev / 1024, mi.free / 1024,
                           (uint32)(-delta) / 1024, leak_warnings);
                }
                free_prev = mi.free;
            }
        }

        if ((iter % REPORT_EVERY) == 0)
            printf("stress[%d]: %d iters, %d forks, %d pipes, %d sigs\n",
                   pid, iter, forks_done, pipes_done, sigs_sent);
    }

    /* Final leak report. */
    struct meminfo mi_end;
    uint32 free_end = 0;
    if (have_meminfo && meminfo(&mi_end) == 0)
        free_end = mi_end.free;

    printf("stress[%d]: stopped after %d iters "
           "(%d forks, %d pipes, %d sigs)\n",
           pid, iter, forks_done, pipes_done, sigs_sent);

    if (have_meminfo) {
        int net = (int)(free_end - free_start);
        printf("stress[%d]: memory: start=%u KiB end=%u KiB net=%d KiB",
               pid, free_start / 1024, free_end / 1024, net / 1024);
        if (leak_warnings > 0)
            printf(" (%d leak warnings, ~%d KiB lost)",
                   leak_warnings, leak_total_kb);
        if (net < -8192)
            printf(" ** PROBABLE LEAK **");
        printf("\n");
    }

    return 0;
}
