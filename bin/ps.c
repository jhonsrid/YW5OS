/*
 * ps - list processes.
 *
 * Snapshots the kernel proc table via the ps() syscall and prints
 * one line per non-empty slot.
 */

#include "ulib.h"

#define MAX_PROCS 64

static const char *state_name(int s)
{
    switch (s) {
    case PS_EMBRYO:   return "embryo";
    case PS_RUNNABLE: return "runble";
    case PS_RUNNING:  return "run";
    case PS_SLEEPING: return "sleep";
    case PS_ZOMBIE:   return "zombie";
    default:          return "?";
    }
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    struct ps_entry buf[MAX_PROCS];
    int n = ps(buf, MAX_PROCS);
    if (n < 0) {
        printf("ps: syscall failed\n");
        exit(1);
    }

    printf("  PID  PPID STATE   SIZE  CMD\n");
    for (int i = 0; i < n; i++) {
        printf("%5d %5d %-6s %5u  %s\n",
               buf[i].pid, buf[i].ppid,
               state_name(buf[i].state),
               buf[i].sz, buf[i].name);
    }
    return 0;
}
