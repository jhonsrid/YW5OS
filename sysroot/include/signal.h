#ifndef _SIGNAL_H
#define _SIGNAL_H

#define SIGHUP   1
#define SIGINT   2
#define SIGQUIT  3
#define SIGILL   4
#define SIGABRT  6
#define SIGFPE   8
#define SIGKILL  9
#define SIGSEGV 11
#define SIGPIPE 13
#define SIGALRM 14
#define SIGTERM 15
#define SIGCHLD 17

#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)
#define SIG_ERR ((void (*)(int))-1)

typedef void (*sighandler_t)(int);
sighandler_t signal(int sig, sighandler_t handler);
int kill(int pid, int sig);

/* sigaction stubs for TCC */
typedef struct { int si_signo; int si_code; void *si_addr; } siginfo_t;
#define FPE_INTDIV 1
#define FPE_FLTDIV 3
struct sigaction {
    void (*sa_handler)(int);
    void (*sa_sigaction)(int, siginfo_t *, void *);
    unsigned int sa_mask;
    int sa_flags;
};
#define SA_SIGINFO   4
#define SA_RESETHAND 0x80000000
#define SIGBUS  7
static inline int sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{ (void)sig;(void)act;(void)old; return 0; }
static inline int sigemptyset(unsigned int *set) { *set = 0; return 0; }

#endif
