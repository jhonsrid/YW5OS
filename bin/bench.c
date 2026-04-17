/*
 * bench - Raw CPU benchmark for emulated i386.
 *
 * Runs several tight loops that stress different parts of the CPU
 * and reports iterations per second. Useful for comparing emulator
 * performance (QEMU TCG vs 86Box dynamic recompiler vs 86Box
 * interpreter, different host CPUs, etc.)
 *
 * All loops use volatile to prevent the optimizer from eliding them.
 * The loops are deliberately simple so the emulator's instruction
 * decode/dispatch overhead dominates -- which is exactly what we
 * want to measure.
 */

#include "ulib.h"

/* Each test runs for this many milliseconds. */
#define DURATION_MS 2000

static uint32 run_integer(uint32 duration_us)
{
    volatile uint32 a = 1, b = 2, c = 3;
    uint32 start = uptime_us();
    uint32 count = 0;
    while (uptime_us() - start < duration_us) {
        a = a + b * c;
        b = b ^ (a >> 1);
        c = c + a - b;
        a = a + b * c;
        b = b ^ (a >> 1);
        c = c + a - b;
        a = a + b * c;
        b = b ^ (a >> 1);
        c = c + a - b;
        a = a + b * c;
        b = b ^ (a >> 1);
        c = c + a - b;
        count += 4;
    }
    return count;
}

static uint32 run_memory(uint32 duration_us)
{
    /* Sequential read/write over a 4KB working set. */
    volatile uint32 buf[1024];
    uint32 start = uptime_us();
    uint32 count = 0;
    while (uptime_us() - start < duration_us) {
        for (int i = 0; i < 1024; i += 8) {
            buf[i]   = buf[i] + 1;
            buf[i+1] = buf[i+1] + 1;
            buf[i+2] = buf[i+2] + 1;
            buf[i+3] = buf[i+3] + 1;
            buf[i+4] = buf[i+4] + 1;
            buf[i+5] = buf[i+5] + 1;
            buf[i+6] = buf[i+6] + 1;
            buf[i+7] = buf[i+7] + 1;
        }
        count += 1024;
    }
    return count;
}

static uint32 run_branch(uint32 duration_us)
{
    volatile uint32 x = 0;
    uint32 start = uptime_us();
    uint32 count = 0;
    while (uptime_us() - start < duration_us) {
        for (int i = 0; i < 100; i++) {
            if (x & 1) x = x * 3 + 1;
            else        x = x / 2 + i;
        }
        count += 100;
    }
    return count;
}

static uint32 run_syscall(uint32 duration_us)
{
    uint32 start = uptime_us();
    uint32 count = 0;
    while (uptime_us() - start < duration_us) {
        (void)getpid();
        (void)getpid();
        (void)getpid();
        (void)getpid();
        count += 4;
    }
    return count;
}

static void print_result(const char *name, uint32 count, uint32 ms)
{
    uint32 per_sec = count * 1000 / ms;
    printf("  %-12s %8u ops  %8u ops/s\n", name, count, per_sec);
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    uint32 ms = DURATION_MS;
    uint32 us = ms * 1000;

    printf("bench: running each test for %u ms...\n\n", ms);

    uint32 n;

    n = run_integer(us);
    print_result("integer", n, ms);

    n = run_memory(us);
    print_result("memory", n, ms);

    n = run_branch(us);
    print_result("branch", n, ms);

    n = run_syscall(us);
    print_result("syscall", n, ms);

    printf("\nDone.\n");
    return 0;
}
