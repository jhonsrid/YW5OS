/*
 * top - Sample CPU usage per process.
 *
 * Takes two snapshots of per-process cpu_ticks one second apart and
 * displays the delta as a percentage of total elapsed ticks.
 * Refreshes every second until Ctrl-C.
 */

#include "ulib.h"

#define MAX_PROCS 64

static const char *state_name(int s)
{
    switch (s) {
    case PS_EMBRYO:   return "embryo";
    case PS_RUNNABLE: return "ready ";
    case PS_RUNNING:  return "run   ";
    case PS_SLEEPING: return "sleep ";
    case PS_ZOMBIE:   return "zombie";
    default:          return "?     ";
    }
}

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

    struct ps_entry prev[MAX_PROCS];
    int nprev = ps(prev, MAX_PROCS);
    if (nprev < 0) {
        printf("top: ps failed\n");
        return 1;
    }
    uint32 prev_us = uptime_us();

    while (!stop) {
        sleep(1);
        if (stop) break;

        struct ps_entry cur[MAX_PROCS];
        int ncur = ps(cur, MAX_PROCS);
        if (ncur < 0) break;

        /* Wall-clock elapsed ticks (1 tick = 1ms at TICK_HZ=1000). */
        uint32 now_us = uptime_us();
        uint32 elapsed_ticks = (now_us - prev_us) / 1000;
        if (elapsed_ticks == 0) elapsed_ticks = 1;
        prev_us = now_us;

        /* Compute total busy ticks for the idle% line. */
        uint32 total_busy = 0;

        /* First pass: compute total busy ticks. */
        uint32 deltas[MAX_PROCS];
        for (int i = 0; i < ncur; i++) {
            uint32 old_ticks = 0;
            for (int j = 0; j < nprev; j++) {
                if (prev[j].pid == cur[i].pid) {
                    old_ticks = prev[j].cpu_ticks;
                    break;
                }
            }
            deltas[i] = cur[i].cpu_ticks - old_ticks;
            total_busy += deltas[i];
        }

        uint32 idle_pct = 100 - (total_busy * 100) / elapsed_ticks;
        if (total_busy > elapsed_ticks) idle_pct = 0;

        printf("\x1b[2J\x1b[H");
        printf("  PID  STATE   CPU%%  MEM(K) NAME\n");
        printf("  ---  ------  ----  ------ ----\n");
        printf("    0  idle    %3u%%         [kernel]\n", idle_pct);

        for (int i = 0; i < ncur; i++) {
            uint32 pct = (deltas[i] * 100) / elapsed_ticks;
            if (pct > 100) pct = 100;
            printf("  %3d  %s  %3u%%  %5u  %s\n",
                   cur[i].pid,
                   state_name(cur[i].state),
                   pct,
                   cur[i].sz / 1024,
                   cur[i].name);
        }

        memmove(prev, cur, ncur * sizeof(cur[0]));
        nprev = ncur;
    }

    return 0;
}
