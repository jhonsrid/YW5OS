/*
 * trap.c - C trap dispatcher (i386)
 *
 * Called from alltraps in vectors.S with the trapframe on the stack.
 * For step 2 we just route the timer IRQ and panic on unexpected traps.
 */

#include "types.h"
#include "x86.h"
#include "trap.h"
#include "printf.h"
#include "pic.h"
#include "timer.h"
#include "proc.h"
#include "kbd.h"
#include "console.h"
#include "uart.h"
#include "sb16.h"
#include "ne2000.h"
#include "net.h"
#include "klog.h"
#include "file.h"

typedef __builtin_va_list __va_list;
#define __va_start(ap, last) __builtin_va_start(ap, last)
#define __va_end(ap)         __builtin_va_end(ap)

/* Format `fmt` into a kernel buffer and write it to the failing
 * process's stderr (fd 2), if any. Used so a remote shell over
 * telnet sees the fault message at the controlling terminal
 * instead of only on the local VGA console. */
static void user_stderr_print(const char *fmt, ...)
{
    if (!curproc || !curproc->ofile[2])
        return;
    char buf[160];
    __va_list ap;
    __va_start(ap, fmt);
    int n = vsnprintf_k(buf, sizeof(buf), fmt, ap);
    __va_end(ap);
    if (n > 0)
        filewrite(curproc->ofile[2], buf, n);
}

extern void syscall(struct trapframe *tf);

static void uart_irq(void)
{
    int c;
    while ((c = uart_getc_nonblock()) >= 0)
        console_intr(c);
}

static const char *exc_name(uint32 n)
{
    switch (n) {
    case T_DIVIDE: return "divide error";
    case T_DEBUG:  return "debug";
    case T_NMI:    return "nmi";
    case T_BRKPT:  return "breakpoint";
    case T_OFLOW:  return "overflow";
    case T_BOUND:  return "bound";
    case T_ILLOP:  return "invalid opcode";
    case T_DEVNA:  return "device not available";
    case T_DBLFLT: return "double fault";
    case T_TSS:    return "invalid TSS";
    case T_SEGNP:  return "segment not present";
    case T_STACK:  return "stack-segment fault";
    case T_GPFLT:  return "general protection";
    case T_PGFLT:  return "page fault";
    case T_FPERR:  return "x87 fp error";
    case T_ALIGN:  return "alignment check";
    case T_MCHK:   return "machine check";
    case T_SIMDERR:return "simd fp error";
    default:       return "unknown";
    }
}

void trap(struct trapframe *tf)
{
    /* Hardware interrupts (PIC remapped to 0x20..0x2F) */
    if (tf->trapno >= IRQ_OFFSET && tf->trapno < IRQ_OFFSET + 16) {
        uint8 irq = (uint8)(tf->trapno - IRQ_OFFSET);
        switch (irq) {
        case IRQ_TIMER:
            timer_irq();
            /* Run TCP retransmit checks at ~10 Hz. */
            {
                static int tcp_tick_div;
                if (++tcp_tick_div >= 10) {
                    tcp_tick_div = 0;
                    tcp_tick();
                }
            }
            break;
        case IRQ_KBD:
            kbd_intr();
            break;
        case IRQ_COM1:
            uart_irq();
            break;
        case 5:                       /* Sound Blaster 16 */
            sb16_intr();
            break;
        case 9:                       /* NE2000 (QEMU ne2k_isa default) */
            ne2000_intr();
            break;
        default:
            /* Unhandled IRQ — just ack and ignore for now. */
            break;
        }
        pic_eoi(irq);

        /* If we're returning to user mode and the IRQ handler set
           a pending signal (e.g. SIGINT from console_intr on
           Ctrl-C), deliver it now — otherwise a busy-looping user
           program would never see the signal because it never
           reaches the syscall path's check_signals. */
        if (curproc && (tf->cs & 3) == 3)
            check_signals();

        /* Preempt: if a process was running and the timer ticked, yield. */
        if (irq == IRQ_TIMER && curproc && curproc->state == RUNNING)
            yield();
        return;
    }

    /* Syscall (int $0x80) */
    if (tf->trapno == T_SYSCALL) {
        syscall(tf);
        return;
    }

    /* CPU exception. If we were in user mode, terminate the offending
       process and never return — exit() reschedules. Only kernel-mode
       faults are fatal to the whole system.
       Diagnostics go three places:
         - klog (so dmesg/dmesg trap shows the history)
         - the failing process's stderr (so a remote-shell user sees
           it where they ran the command, not on the local VGA)
         - nowhere on the kernel console any more — telnet sessions
           shouldn't have to glance at the VGA window to debug their
           own program crashes. */
    if (curproc && (tf->cs & 3) == 3) {
        uint32 cr2 = (tf->trapno == T_PGFLT) ? rcr2() : 0;

        klog("trap", "pid %d (%s): %s err=0x%x eip=0x%x cr2=0x%x — killed",
             curproc->pid, curproc->name, exc_name(tf->trapno),
             tf->err, tf->eip, cr2);

        if (tf->trapno == T_PGFLT)
            user_stderr_print("%s: page fault at 0x%x, eip=0x%x — killed\n",
                              curproc->name, cr2, tf->eip);
        else
            user_stderr_print("%s: %s (err=0x%x) eip=0x%x — killed\n",
                              curproc->name, exc_name(tf->trapno),
                              tf->err, tf->eip);

        exit(-1);
    }

    printf("\n*** trap %u (%s) err=0x%x eip=0x%x cs=0x%x eflags=0x%x ***\n",
           tf->trapno, exc_name(tf->trapno),
           tf->err, tf->eip, tf->cs, tf->eflags);
    if (tf->trapno == T_PGFLT)
        printf("    cr2=0x%x cr3=0x%x  (P=%u W=%u U=%u I=%u)\n",
               rcr2(), rcr3(),
               (tf->err >> 0) & 1,
               (tf->err >> 1) & 1,
               (tf->err >> 2) & 1,
               (tf->err >> 4) & 1);
    if (curproc)
        printf("    curproc pid=%d state=%d pgdir=0x%x\n",
               curproc->pid, curproc->state, (uint32)curproc->pgdir);
    else
        printf("    curproc=0 (in scheduler)\n");
    panic("unhandled trap in kernel");
}
