#pragma once

#include "types.h"
#include "kalloc.h"
#include "trap.h"
#include "file.h"

struct inode;

#define NPROC       16
#define KSTACKSIZE  PAGE_SIZE

/* User virtual address space starts at 2GB */
#define USER_BASE   0x80000000

enum procstate { UNUSED, EMBRYO, RUNNABLE, RUNNING, SLEEPING, ZOMBIE };

/* Signal numbers */
#define NSIG       16
#define SIGHUP      1
#define SIGINT      2
#define SIGQUIT     3
#define SIGKILL     9
#define SIGTERM    15

#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)

typedef void (*sighandler_t)(int);

/*
 * Saved registers for context switch (swtch.S).
 * Layout: {r4-r11, lr} pushed/popped by swtch().
 * The context pointer is the saved sp value.
 */
struct context {
    uint32 r4;
    uint32 r5;
    uint32 r6;
    uint32 r7;
    uint32 r8;
    uint32 r9;
    uint32 r10;
    uint32 r11;
    uint32 lr;
};

struct proc {
    enum procstate state;
    int pid;
    void *kstack;               /* Bottom of kernel stack page */
    struct context *context;    /* Saved context (sp after swtch) */
    struct trapframe *tf;       /* Trapframe on kernel stack */
    uint32 *pagetable;          /* L1 page table */
    uint32 sz;                  /* Size of user memory in bytes */
    struct proc *parent;        /* Parent process */
    void *chan;                 /* Sleep channel */
    int killed;
    int xstate;                 /* Exit status */
    uint32 pending_sig;         /* Pending signal bitmask */
    sighandler_t sig_handlers[NSIG]; /* Signal handlers (user addresses) */
    struct trapframe saved_tf;  /* Saved trapframe during signal delivery */
    int in_signal;              /* Currently handling a signal */
    struct file *ofile[NOFILE]; /* Open files */
    struct inode *cwd;          /* Current working directory */
};

/* Defined in swtch.S */
extern void swtch(struct context **old, struct context *new_ctx);

/* Defined in vectors.S */
extern void forkret(void);
extern void usertrapret(void);

/* Process functions */
void        proc_init(void);
struct proc *allocproc(void);
void        userinit(void);
void        scheduler(void) __attribute__((noreturn));
void        sched(void);
void        yield(void);
void        irq_yield(void);
int         growproc(int n);

/* Process lifecycle (Phase 6) */
int         fork(void);
void        exit(int status) __attribute__((noreturn));
int         wait(void);
int         wait2(int *status);
int         kill(int pid);

/* Blocking primitives */
void        sleep(void *chan);
void        wakeup(void *chan);

/* Signal functions */
int         sendsig(int pid, int sig);
sighandler_t proc_signal(int sig, sighandler_t handler);
void        check_signals(void);
void        sigreturn(void);

/* Currently running process */
extern struct proc *curproc;
