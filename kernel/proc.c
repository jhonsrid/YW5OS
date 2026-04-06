/*
 * proc.c - Process management
 *
 * Phase 5: allocproc, userinit, scheduler, yield, exit (simple)
 * Phase 6: fork, exit (full), wait, sleep, wakeup
 */

#include "types.h"
#include "proc.h"
#include "kalloc.h"
#include "vm.h"
#include "printf.h"
#include "arm.h"
#include "string.h"
#include "trap.h"
#include "fs.h"
#include "file.h"
#include "log.h"

/* Embedded initcode binary (from initcode_embed.S) */
extern char initcode[];
extern char initcode_end[];

static struct proc proctable[NPROC];
static int nextpid = 1;

/* Scheduler's saved context */
static struct context *scheduler_ctx;

/* Currently running process */
struct proc *curproc;

void proc_init(void)
{
    for (int i = 0; i < NPROC; i++) {
        proctable[i].state = UNUSED;
        proctable[i].parent = NULL;
    }
    curproc = NULL;
}

/*
 * allocproc - Find UNUSED slot, allocate kernel stack, set up
 *             trapframe and context so first swtch goes to forkret→usertrapret.
 */
struct proc *allocproc(void)
{
    struct proc *p = NULL;

    for (int i = 0; i < NPROC; i++) {
        if (proctable[i].state == UNUSED) {
            p = &proctable[i];
            break;
        }
    }
    if (p == NULL)
        return NULL;

    p->state = EMBRYO;
    p->pid = nextpid++;
    p->killed = 0;
    p->chan = NULL;
    p->parent = NULL;
    p->pending_sig = 0;
    p->in_signal = 0;
    for (int s = 0; s < NSIG; s++)
        p->sig_handlers[s] = SIG_DFL;

    /* Allocate kernel stack */
    p->kstack = kalloc();
    if (p->kstack == NULL) {
        p->state = UNUSED;
        return NULL;
    }

    /* Trapframe at top of kernel stack */
    uint8 *sp = (uint8 *)p->kstack + KSTACKSIZE;
    sp -= sizeof(struct trapframe);
    p->tf = (struct trapframe *)sp;

    /* Context below trapframe */
    sp -= sizeof(struct context);
    p->context = (struct context *)sp;
    memset(p->context, 0, sizeof(struct context));
    p->context->lr = (uint32)forkret;

    return p;
}

/*
 * userinit - Create the first user process from embedded initcode.
 */
void userinit(void)
{
    struct proc *p = allocproc();
    if (p == NULL)
        panic("userinit: allocproc failed");

    /* Create user page table (with kernel sections pre-mapped) */
    p->pagetable = uvmcreate();
    if (p->pagetable == NULL)
        panic("userinit: uvmcreate failed");

    /* Allocate code page at USER_BASE */
    void *codepage = kalloc();
    if (codepage == NULL)
        panic("userinit: kalloc code page");
    memset(codepage, 0, PAGE_SIZE);

    uint32 initcode_size = (uint32)(initcode_end - initcode);
    memcpy(codepage, initcode, initcode_size);

    if (mappages(p->pagetable, USER_BASE, PAGE_SIZE, (uintptr)codepage,
                 L2_PAGE_AP(AP_FULL) | L2_PAGE_TEX(1)) < 0)
        panic("userinit: mappages code");

    /* Allocate stack page at USER_BASE + PAGE_SIZE */
    void *stackpage = kalloc();
    if (stackpage == NULL)
        panic("userinit: kalloc stack page");
    memset(stackpage, 0, PAGE_SIZE);

    if (mappages(p->pagetable, USER_BASE + PAGE_SIZE, PAGE_SIZE, (uintptr)stackpage,
                 L2_PAGE_AP(AP_FULL) | L2_PAGE_TEX(1)) < 0)
        panic("userinit: mappages stack");

    p->sz = 2 * PAGE_SIZE;

    /* Set up trapframe for user mode entry */
    memset(p->tf, 0, sizeof(struct trapframe));
    p->tf->spsr = PSR_MODE_USR;        /* User mode, ARM state */
    p->tf->pc = USER_BASE;             /* Start of user code */
    p->tf->sp_usr = USER_BASE + 2 * PAGE_SIZE;  /* Top of stack page */

    p->cwd = iget(0, ROOTINO);

    p->state = RUNNABLE;
    printf("userinit: pid %d, entry=%p, sp=%p\n",
           p->pid, (void *)p->tf->pc, (void *)p->tf->sp_usr);
}

/*
 * scheduler - Main scheduling loop. Runs on boot stack, never returns.
 */
void scheduler(void)
{
    for (;;) {
        enable_irq();

        int found = 0;
        for (int i = 0; i < NPROC; i++) {
            struct proc *p = &proctable[i];
            if (p->state != RUNNABLE)
                continue;

            found = 1;
            p->state = RUNNING;
            curproc = p;

            if (p->pagetable)
                switchuvm(p->pagetable);

            swtch(&scheduler_ctx, p->context);

            switchkvm();
            curproc = NULL;
        }

        if (!found) {
            /* Check if any active processes remain */
            int alive = 0;
            for (int i = 0; i < NPROC; i++) {
                if (proctable[i].state != UNUSED &&
                    proctable[i].state != ZOMBIE)
                    alive = 1;
            }
            if (!alive) {
                printf("scheduler: all processes exited\n");
                for (;;)
                    __asm__ volatile("wfi");
            }
            /* Nothing runnable — halt until next interrupt (timer, UART, etc.) */
            __asm__ volatile("wfi");
        }
    }
}

/*
 * sched - Switch back to the scheduler. Caller must have set curproc->state.
 */
void sched(void)
{
    if (curproc->state == RUNNING)
        panic("sched: still running");
    swtch(&curproc->context, scheduler_ctx);
}

/*
 * yield - Give up CPU voluntarily.
 */
void yield(void)
{
    uint32 cpsr = disable_irq();
    curproc->state = RUNNABLE;
    sched();
    restore_irq(cpsr);
}

/*
 * growproc - Grow or shrink user memory by n bytes.
 *            Returns 0 on success, -1 on failure.
 */
int growproc(int n)
{
    uint32 sz = curproc->sz;
    if (n > 0) {
        sz = uvmalloc(curproc->pagetable, sz, sz + n);
        if (sz == 0)
            return -1;
    } else if (n < 0) {
        sz = uvmdealloc(curproc->pagetable, sz, sz + n);
    }
    curproc->sz = sz;
    return 0;
}

/*
 * irq_yield - Called from IRQ handler (vectors.S) after handling a user-mode IRQ.
 *             Preempts the current process if one is running.
 *             IRQs are already disabled (we're on the SVC stack from the IRQ path).
 */
void irq_yield(void)
{
    if (curproc && curproc->state == RUNNING) {
        curproc->state = RUNNABLE;
        sched();
    }
}

/*
 * sleep - Sleep on a channel. Disables interrupts internally.
 */
void sleep(void *chan)
{
    uint32 cpsr = disable_irq();
    curproc->chan = chan;
    curproc->state = SLEEPING;
    sched();
    curproc->chan = NULL;
    restore_irq(cpsr);
}

/*
 * wakeup - Wake all processes sleeping on chan.
 */
void wakeup(void *chan)
{
    uint32 cpsr = disable_irq();
    for (int i = 0; i < NPROC; i++) {
        struct proc *p = &proctable[i];
        if (p->state == SLEEPING && p->chan == chan)
            p->state = RUNNABLE;
    }
    restore_irq(cpsr);
}

/*
 * exit - Terminate current process.
 */
void exit(int status)
{
    /* Close all open files */
    for (int fd = 0; fd < NOFILE; fd++) {
        if (curproc->ofile[fd]) {
            fileclose(curproc->ofile[fd]);
            curproc->ofile[fd] = NULL;
        }
    }

    begin_op();
    iput(curproc->cwd);
    end_op();
    curproc->cwd = NULL;

    disable_irq();

    /* Reparent children to init (pid 1, proctable[0]) */
    for (int i = 0; i < NPROC; i++) {
        if (proctable[i].parent == curproc) {
            proctable[i].parent = &proctable[0];
            if (proctable[i].state == ZOMBIE)
                wakeup(&proctable[0]);
        }
    }

    curproc->xstate = status;
    curproc->state = ZOMBIE;

    /* Wake parent so it can collect us via wait() */
    if (curproc->parent)
        wakeup(curproc->parent);

    sched();
    panic("zombie exit");
}

/*
 * fork - Create a child process (copy of current process).
 */
int fork(void)
{
    struct proc *np = allocproc();
    if (np == NULL)
        return -1;

    /* Copy user address space */
    np->pagetable = copyuvm(curproc->pagetable, curproc->sz);
    if (np->pagetable == NULL) {
        kfree(np->kstack);
        np->state = UNUSED;
        return -1;
    }
    np->sz = curproc->sz;

    /* Copy trapframe (child resumes at same point as parent) */
    *np->tf = *curproc->tf;

    /* Child's fork() returns 0 */
    np->tf->r0 = 0;

    /* Copy open file descriptors */
    for (int i = 0; i < NOFILE; i++) {
        if (curproc->ofile[i])
            np->ofile[i] = filedup(curproc->ofile[i]);
    }
    np->cwd = idup(curproc->cwd);

    np->parent = curproc;
    np->state = RUNNABLE;

    return np->pid;
}

/*
 * wait2 - Wait for a child to exit. If status is non-NULL, store exit status.
 *          Returns child pid, or -1 if no children.
 */
int wait2(int *status)
{
    for (;;) {
        int havekids = 0;

        for (int i = 0; i < NPROC; i++) {
            struct proc *p = &proctable[i];
            if (p->parent != curproc)
                continue;

            havekids = 1;

            if (p->state == ZOMBIE) {
                int pid = p->pid;
                if (status)
                    *status = p->xstate;
                kfree(p->kstack);
                p->kstack = NULL;
                if (p->pagetable)
                    uvmfree(p->pagetable, p->sz);
                p->pagetable = NULL;
                p->tf = NULL;
                p->context = NULL;
                p->state = UNUSED;
                p->pid = 0;
                p->parent = NULL;
                return pid;
            }
        }

        if (!havekids)
            return -1;

        /* Sleep until a child exits */
        sleep(curproc);
    }
}

int wait(void)
{
    return wait2(NULL);
}

/*
 * kill - Send signal to a process. Backward compatible: kill(pid) sends SIGKILL.
 */
int kill(int pid)
{
    return sendsig(pid, SIGKILL);
}

/*
 * sendsig - Send a signal to a process.
 */
int sendsig(int pid, int sig)
{
    if (sig < 0 || sig >= NSIG)
        return -1;
    for (int i = 0; i < NPROC; i++) {
        if (proctable[i].pid == pid && proctable[i].state != UNUSED) {
            proctable[i].pending_sig |= (1 << sig);
            if (sig == SIGKILL)
                proctable[i].killed = 1;
            if (proctable[i].state == SLEEPING)
                proctable[i].state = RUNNABLE;
            return 0;
        }
    }
    return -1;
}

/*
 * proc_signal - Register a signal handler. Returns the previous handler.
 */
sighandler_t proc_signal(int sig, sighandler_t handler)
{
    if (sig < 1 || sig >= NSIG || sig == SIGKILL)
        return SIG_DFL;
    sighandler_t old = curproc->sig_handlers[sig];
    curproc->sig_handlers[sig] = handler;
    return old;
}

/*
 * check_signals - Called before returning to user mode.
 *                 If a signal is pending and has a handler, divert execution.
 */
void check_signals(void)
{
    if (!curproc || curproc->in_signal)
        return;

    for (int sig = 1; sig < NSIG; sig++) {
        if (!(curproc->pending_sig & (1 << sig)))
            continue;

        /* Clear the pending bit */
        curproc->pending_sig &= ~(1 << sig);

        sighandler_t handler = curproc->sig_handlers[sig];

        if (handler == SIG_IGN)
            continue;

        if (handler == SIG_DFL) {
            /* Default action: terminate */
            exit(128 + sig);
        }

        /* Deliver to user handler:
         * Save the current trapframe, then modify it so the process
         * returns to the handler with sig as the argument.
         * The handler should call sigreturn() when done.
         */
        curproc->saved_tf = *curproc->tf;
        curproc->in_signal = 1;

        curproc->tf->pc = (uint32)handler;
        curproc->tf->r0 = sig;
        /* Set lr to 0 — if the handler returns normally without sigreturn,
         * it will fault at address 0. Proper handlers call sigreturn(). */
        curproc->tf->lr_usr = 0;
        return;  /* Deliver one signal at a time */
    }
}

/*
 * sigreturn - Restore the trapframe from before signal delivery.
 */
void sigreturn(void)
{
    if (!curproc || !curproc->in_signal)
        return;
    *curproc->tf = curproc->saved_tf;
    curproc->in_signal = 0;
}
