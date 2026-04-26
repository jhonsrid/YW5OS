#pragma once

#include "types.h"
#include "vm.h"
#include "trap.h"
#include "file.h"

struct inode;

#define NPROC      16
#define KSTACKSIZE 4096

/* User virtual address space base -- must match bin/user.ld */
#define USER_BASE  0x00400000u

enum procstate { UNUSED, EMBRYO, RUNNABLE, RUNNING, SLEEPING, ZOMBIE };

/* Signal numbers */
#define NSIG     16
#define SIGHUP    1
#define SIGINT    2
#define SIGQUIT   3
#define SIGKILL   9
#define SIGTERM  15

#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)

typedef void (*sighandler_t)(int);

/*
 * Saved kernel context for swtch.S (i386 cdecl).
 *
 * swtch() pushes %ebp/%ebx/%esi/%edi and stores %esp into the *old slot.
 * The struct describes the layout at the bottom of the new stack: those
 * popped fields plus the return address that `ret` jumps to.
 */
struct context {
    uint32 edi;
    uint32 esi;
    uint32 ebx;
    uint32 ebp;
    uint32 eip;
};

struct proc {
    enum procstate    state;
    int               pid;
    char             *kstack;        /* bottom of kernel stack page  */
    pde_t            *pgdir;         /* user page directory          */
    struct context   *context;       /* saved kernel context (esp)   */
    struct trapframe *tf;            /* trapframe on the kstack      */
    uint32            sz;            /* size of user memory in bytes */
    struct proc      *parent;
    void             *chan;          /* sleep channel                */
    int               killed;
    int               xstate;        /* exit status                  */
    uint32            pending_sig;
    sighandler_t      sig_handlers[NSIG];
    struct trapframe  saved_tf;      /* during signal delivery       */
    int               in_signal;
    struct file      *ofile[NOFILE];
    struct inode     *cwd;
    char              cwd_remote[256]; /* if non-empty, current dir is on
                                          /host (the inode `cwd` is then
                                          held at root just for safety) */
    uint32            cpu_ticks;       /* timer ticks while RUNNING     */
    uint32            sleep_until;    /* tick deadline for usleep       */
    char              name[16];        /* basename of last exec'd image */
    int               fb_mapped;       /* set by sys_fbmap when this
                                          process has put the card in
                                          VGA Mode X. exit() uses it
                                          to call vga_exit_modex_to_text3
                                          so the kernel text console
                                          becomes visible again. */
    /* x87 FPU state. fnsave/frstor on a 486 use 108 bytes ("FSAVE"
       format -- 28-byte env + 80 bytes of register stack). Eagerly
       saved on every sched()/scheduler() crossing; fpu_initialized
       is cleared by allocproc() so the first run of a proc gets
       fninit instead of restoring uninitialised garbage. */
    uint8             fpu_state[108] __attribute__((aligned(4)));
    int               fpu_initialized;
};

extern struct proc *curproc;

void  proc_init(void);
void  userinit(void);
void  scheduler(void) __attribute__((noreturn));
void  sched(void);
void  yield(void);
int   growproc(int n);

int   fork(void);
void  exit(int status) __attribute__((noreturn));
int   wait(void);
int   wait2(int *status);
int   wait_nohang(int *status);

void  sleep(void *chan);
void  wakeup(void *chan);
void  timer_wake_sleepers(void);

int   sendsig(int pid, int sig);
sighandler_t proc_signal(int sig, sighandler_t handler);
void  check_signals(void);
void  sigreturn(void);

/* Release any Mode X mapping `p` holds, dropping the card back to
 * BIOS text mode 3. Idempotent -- safe when fb_mapped is clear. */
void  proc_release_fb(struct proc *p);
void  proc_mem_usage(uint32 *out_user, uint32 *out_nkstacks);

/* Snapshot for sys_ps. Layout must match the user-side struct ps_entry
 * in bin/ulib.h. */
struct ps_entry {
    int    pid;
    int    ppid;
    int    state;       /* enum procstate value */
    uint32 sz;
    uint32 cpu_ticks;   /* timer ticks spent running */
    char   name[16];
};

int   proc_ps(struct ps_entry *out, int max);

extern void swtch(struct context **old, struct context *newc);
extern void trapret(void);           /* in vectors.S */
