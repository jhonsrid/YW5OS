/*
 * proc.c - i386 process management
 *
 * xv6-style model: allocproc, fork, exec, wait, sleep, wakeup,
 * signals, scheduler. i386 trapframe + paging.
 */

#include "types.h"
#include "x86.h"
#include "proc.h"
#include "vm.h"
#include "kalloc.h"
#include "string.h"
#include "printf.h"
#include "gdt.h"
#include "trap.h"
#include "fs.h"
#include "opl3.h"
#include "file.h"
#include "log.h"

#include "vga_mode13.h"
#include "klog.h"

extern char initcode[];
extern char initcode_end[];

/* If `p` had Mode 13h mapped, drop the card back to BIOS text mode
 * 3 and clear the flag. Called from exit() and sys_exec -- anywhere
 * a proc may be giving up its graphics session. Idempotent. */
void proc_release_fb(struct proc *p)
{
    if (p->fb_mapped) {
        vga_exit_mode13_to_text3();
        p->fb_mapped = 0;
    }
}

static struct proc proctable[NPROC];
static int nextpid = 1;

static struct context *scheduler_ctx;
struct proc *curproc = 0;

void proc_init(void)
{
    for (int i = 0; i < NPROC; i++) {
        proctable[i].state  = UNUSED;
        proctable[i].parent = 0;
    }
    curproc = 0;
}

static struct proc *allocproc(void)
{
    struct proc *p = 0;
    for (int i = 0; i < NPROC; i++) {
        if (proctable[i].state == UNUSED) {
            p = &proctable[i];
            break;
        }
    }
    if (!p)
        return 0;

    p->state            = EMBRYO;
    p->pid              = nextpid++;
    p->killed           = 0;
    p->chan             = 0;
    p->parent           = 0;
    p->pending_sig      = 0;
    p->in_signal        = 0;
    p->fb_mapped        = 0;
    p->fpu_initialized  = 0;
    p->name[0]          = 0;
    p->cwd_remote[0]    = 0;
    for (int s = 0; s < NSIG; s++)
        p->sig_handlers[s] = SIG_DFL;
    for (int f = 0; f < NOFILE; f++)
        p->ofile[f] = 0;
    p->cwd = 0;

    p->kstack = (char *)kalloc();
    if (!p->kstack) {
        p->state = UNUSED;
        return 0;
    }

    /* Lay out kstack: [ context | trapframe ] from low to high. */
    char *sp = p->kstack + KSTACKSIZE;

    sp -= sizeof(struct trapframe);
    p->tf = (struct trapframe *)sp;

    sp -= sizeof(struct context);
    p->context = (struct context *)sp;
    memset(p->context, 0, sizeof(*p->context));
    p->context->eip = (uint32)trapret;

    return p;
}

void userinit(void)
{
    struct proc *p = allocproc();
    if (!p)
        panic("userinit: allocproc failed");

    p->pgdir = uvmcreate();
    if (!p->pgdir)
        panic("userinit: uvmcreate failed");

    uint32 sz = (uint32)(initcode_end - initcode);
    if (inituvm(p->pgdir, initcode, sz) < 0)
        panic("userinit: inituvm failed");

    /*
     * inituvm maps the initcode at user VA 0 (one page). The user stack
     * lives in the same page (just below 4 KiB). For real exec we move
     * to USER_BASE; initcode is the bootstrap stub.
     */
    p->sz = 4096;

    memset(p->tf, 0, sizeof(*p->tf));
    p->tf->cs      = (UCODE_SEL) | 3;
    p->tf->ds      = (UDATA_SEL) | 3;
    p->tf->es      = p->tf->ds;
    p->tf->fs      = p->tf->ds;
    p->tf->gs      = p->tf->ds;
    p->tf->ss      = p->tf->ds;
    p->tf->eflags  = FL_IF;
    p->tf->useresp = 4096;
    p->tf->eip     = 0;

    p->cwd = namei("/");
    memmove(p->name, "initcode", sizeof("initcode"));

    p->state = RUNNABLE;
}

void scheduler(void)
{
    static struct context dummy_ctx;
    scheduler_ctx = &dummy_ctx;

    for (;;) {
        /* Hold IRQs off across the entire scan + context switch. swtch
         * is not atomic w.r.t. interrupts: the push/pop sequence walks
         * esp, and if an IRQ fires mid-swtch the CPU pushes the trap
         * frame onto whatever esp points at right now -- clobbering the
         * saved-register slots the matching popl's are about to read.
         * That manifests as garbage in edi/esi/ebx/ebp on the way back
         * into the scheduler. xv6 normally avoids this by holding the
         * ptable lock across swtch (cli is implicit in spinlocks); we
         * have no SMP lock, so we just cli explicitly. */
        cli();

        int found = 0;
        for (int i = 0; i < NPROC; i++) {
            struct proc *p = &proctable[i];
            if (p->state != RUNNABLE)
                continue;
            curproc = p;
            switchuvm(p);
            p->state = RUNNING;

            /* Load p's x87 state. First time a proc runs there's
               nothing to restore -- fninit gives it a clean FPU. */
            if (p->fpu_initialized) {
                __asm__ volatile("frstor %0" : : "m"(p->fpu_state));
            } else {
                __asm__ volatile("fninit");
                p->fpu_initialized = 1;
            }

            swtch(&scheduler_ctx, p->context);

            /* Symmetric save happens inside the proc's sched() before
               it swtch'd back here, so the FPU now holds whatever p
               left in it. The scheduler itself never executes FP, so
               we leave it as-is until the next pick loads its proc. */
            switchuvm(0);
            curproc = 0;
            found = 1;
        }

        if (!found) {
            /* sti+hlt is the atomic "enable IRQs and wait" pair -- the
               CPU guarantees no interrupt is delivered between the two
               instructions, so we can't miss a wakeup. */
            sti();
            hlt();
        }
    }
}

void sched(void)
{
    if (curproc->state == RUNNING)
        panic("sched: still running");
    /* Save x87 state of the proc giving up the CPU. fnsave dumps the
       full 108-byte FSAVE image and re-initialises the FPU; on resume
       below, frstor reloads it bit-for-bit. fwait pairs with fnsave
       to flush any pending unmasked exceptions before save. */
    __asm__ volatile("fnsave %0; fwait" : "=m"(curproc->fpu_state));
    curproc->fpu_initialized = 1;
    swtch(&curproc->context, scheduler_ctx);
    __asm__ volatile("frstor %0" : : "m"(curproc->fpu_state));
}

void yield(void)
{
    if (!curproc)
        return;
    cli();
    curproc->state = RUNNABLE;
    sched();
}

int growproc(int n)
{
    uint32 sz = curproc->sz;
    if (n > 0) {
        /* Reject growth that would wrap or push the user mapping
           into kernel space. KERNBASE is the first kernel VA, and
           the user mapping starts at USER_BASE; the user-relative
           cap is therefore (KERNBASE - USER_BASE). */
        if ((uint32)n > KERNBASE - USER_BASE - sz)
            return -1;
        sz = uvmalloc(curproc->pgdir, sz, sz + n);
        if (sz == 0)
            return -1;
    } else if (n < 0) {
        /* Don't underflow when shrinking past 0. */
        if ((uint32)(-n) > sz)
            return -1;
        sz = uvmdealloc(curproc->pgdir, sz, sz + n);
    }
    curproc->sz = sz;
    switchuvm(curproc);
    return 0;
}

void sleep(void *chan)
{
    if (!curproc)
        panic("sleep: no curproc");
    cli();
    curproc->chan  = chan;
    curproc->state = SLEEPING;
    sched();
    curproc->chan = 0;
}

/* Called from the timer IRQ to wake processes whose usleep
 * deadline has passed. Uses a dedicated channel (sleep_until)
 * so they don't interfere with other sleep/wakeup users. */
void timer_wake_sleepers(void)
{
    extern volatile uint32 ticks;
    for (int i = 0; i < NPROC; i++) {
        struct proc *p = &proctable[i];
        if (p->state == SLEEPING && p->sleep_until &&
            (int)(ticks - p->sleep_until) >= 0) {
            p->sleep_until = 0;
            p->state = RUNNABLE;
        }
    }
}

void wakeup(void *chan)
{
    cli();
    for (int i = 0; i < NPROC; i++) {
        struct proc *p = &proctable[i];
        if (p->state == SLEEPING && p->chan == chan)
            p->state = RUNNABLE;
    }
    /* Note: we don't sti here -- caller might still be in a critical
       section. The next iret or yield will restore IF. */
}

/* Fill `out` with up to `max` snapshots of the process table, one
 * per non-UNUSED slot. Returns the number written. Called by sys_ps;
 * locking is the same convention as the rest of the proc table:
 * we briefly disable IRQs to keep the snapshot self-consistent. */
int proc_ps(struct ps_entry *out, int max)
{
    int n = 0;
    cli();
    for (int i = 0; i < NPROC && n < max; i++) {
        struct proc *p = &proctable[i];
        if (p->state == UNUSED)
            continue;
        out[n].pid       = p->pid;
        out[n].ppid      = p->parent ? p->parent->pid : 0;
        out[n].state     = (int)p->state;
        out[n].sz        = p->sz;
        out[n].cpu_ticks = p->cpu_ticks;
        memmove(out[n].name, p->name, sizeof(out[n].name));
        n++;
    }
    sti();
    return n;
}

/* Sum the sz fields of all non-UNUSED procs, and count how many
 * have an allocated kstack. Called by SYS_meminfo. */
void proc_mem_usage(uint32 *out_user, uint32 *out_nkstacks)
{
    uint32 user = 0;
    uint32 stacks = 0;
    cli();
    for (int i = 0; i < NPROC; i++) {
        struct proc *p = &proctable[i];
        if (p->state == UNUSED) continue;
        user += p->sz;
        if (p->kstack) stacks++;
    }
    sti();
    *out_user = user;
    *out_nkstacks = stacks;
}

void exit(int status)
{
    if (curproc->pid == 1)
        panic("init exiting");

    /* Release the framebuffer (if held) before tearing down file
       descriptors so the user is interactively looking at restored
       text mode while the rest of cleanup runs. */
    proc_release_fb(curproc);

    /* Silence OPL3 so long-release pad voices don't hang after the
       process dies. No-op if the chip was never initialised. */
    opl3_silence();

    for (int fd = 0; fd < NOFILE; fd++) {
        if (curproc->ofile[fd]) {
            fileclose(curproc->ofile[fd]);
            curproc->ofile[fd] = 0;
        }
    }

    begin_op();
    iput(curproc->cwd);
    end_op();
    curproc->cwd = 0;

    cli();

    for (int i = 0; i < NPROC; i++) {
        if (proctable[i].parent == curproc) {
            proctable[i].parent = &proctable[0];
            if (proctable[i].state == ZOMBIE)
                wakeup(&proctable[0]);
        }
    }

    curproc->xstate = status;
    curproc->state  = ZOMBIE;

    if (curproc->parent)
        wakeup(curproc->parent);

    sched();
    panic("zombie exit");
}

int fork(void)
{
    struct proc *np = allocproc();
    if (!np)
        return -1;

    np->pgdir = copyuvm(curproc->pgdir);
    if (!np->pgdir) {
        kfree(np->kstack);
        np->kstack = 0;
        np->state  = UNUSED;
        return -1;
    }
    np->sz = curproc->sz;

    *np->tf = *curproc->tf;

    /* Child's fork() returns 0 */
    np->tf->eax = 0;

    for (int i = 0; i < NOFILE; i++) {
        if (curproc->ofile[i])
            np->ofile[i] = filedup(curproc->ofile[i]);
    }
    np->cwd = idup(curproc->cwd);

    np->parent = curproc;
    memmove(np->name, curproc->name, sizeof(np->name));
    memmove(np->cwd_remote, curproc->cwd_remote, sizeof(np->cwd_remote));
    /* Child does NOT inherit Mode X ownership -- only one proc can
       hold the card at a time. The hardware is shared, so if both
       parent and child thought they owned it, whichever exited
       first would yank text mode out from under the other. The
       child can call sys_fbmap itself if it wants graphics. */
    np->fb_mapped = 0;
    np->state     = RUNNABLE;

    return np->pid;
}

/*
 * Internal: scan curproc's children, reap any zombie. Returns pid of
 * the reaped child, 0 if there are children but none ready, or -1 if
 * the process has no children at all.
 */
static int reap_zombie(int *status)
{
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
            p->kstack = 0;
            if (p->pgdir)
                uvmfree(p->pgdir, p->sz);
            p->pgdir   = 0;
            p->tf      = 0;
            p->context = 0;
            p->state   = UNUSED;
            p->pid     = 0;
            p->parent  = 0;
            return pid;
        }
    }
    return havekids ? 0 : -1;
}

int wait2(int *status)
{
    for (;;) {
        int r = reap_zombie(status);
        if (r != 0)
            return r;
        if (curproc->killed)
            return -1;
        sleep(curproc);
    }
}

int wait(void)
{
    return wait2(0);
}

/* Non-blocking wait: returns the reaped pid, 0 if children exist but
 * none are zombies yet, or -1 if the process has no children. Used
 * by the shell to reap finished background jobs without blocking
 * the prompt. */
int wait_nohang(int *status)
{
    return reap_zombie(status);
}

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

sighandler_t proc_signal(int sig, sighandler_t handler)
{
    if (sig < 1 || sig >= NSIG || sig == SIGKILL)
        return SIG_DFL;
    sighandler_t old = curproc->sig_handlers[sig];
    curproc->sig_handlers[sig] = handler;
    return old;
}

void check_signals(void)
{
    if (!curproc || curproc->in_signal)
        return;

    for (int sig = 1; sig < NSIG; sig++) {
        if (!(curproc->pending_sig & (1 << sig)))
            continue;

        curproc->pending_sig &= ~(1 << sig);

        sighandler_t handler = curproc->sig_handlers[sig];

        if (handler == SIG_IGN)
            continue;

        if (handler == SIG_DFL)
            exit(128 + sig);

        /*
         * Deliver to user handler:
         *   - Save the current trapframe
         *   - Push the signal number as the handler's argument and a
         *     fake return address (0) onto the user stack.
         *   - Set EIP to the handler.
         *   - Handler should call sigreturn() when done. If it returns
         *     normally it'll fault at address 0.
         */
        /* useresp is fully attacker-controlled (a user can write esp
           in ring 3 and trigger a signal), so we have to bounds-check
           the two slots we're about to write before treating them as
           kernel-mode pointers -- otherwise this is a kernel-write
           primitive into anything mapped in the user pgdir. The two
           writes touch [usp-8, usp), which must lie wholly inside
           the user's allocated VA range. */
        uint32 usp = curproc->tf->useresp;
        if (usp < 8 || usp >= KERNBASE ||
            usp > USER_BASE + curproc->sz) {
            /* Bad stack -- kill the process the same way an unhandled
               default signal would, so a misbehaving user just dies
               instead of corrupting the kernel. */
            exit(128 + sig);
        }

        curproc->saved_tf = *curproc->tf;
        curproc->in_signal = 1;

        usp -= 4; *(uint32 *)usp = (uint32)sig;   /* arg */
        usp -= 4; *(uint32 *)usp = 0;             /* fake return addr */
        curproc->tf->useresp = usp;
        curproc->tf->eip     = (uint32)handler;
        return;
    }
}

void sigreturn(void)
{
    if (!curproc || !curproc->in_signal)
        return;
    *curproc->tf = curproc->saved_tf;
    curproc->in_signal = 0;
}
