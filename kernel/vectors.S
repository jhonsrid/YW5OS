/*
 * vectors.S - ARM exception vector table, trap entry/exit, forkret
 *
 * ARM1176JZF-S exception vectors at address 0x0.
 * Each vector is a pc-relative load from the jump table.
 */

.section .text

.globl vectors_init
.globl usertrapret
.globl forkret

/*
 * Exception vector table — copied to address 0x0 at boot.
 */
vector_table:
    ldr pc, _reset_addr
    ldr pc, _undef_addr
    ldr pc, _swi_addr
    ldr pc, _prefetch_addr
    ldr pc, _data_addr
    ldr pc, _unused_addr
    ldr pc, _irq_addr
    ldr pc, _fiq_addr

_reset_addr:    .word _start
_undef_addr:    .word trap_undef
_swi_addr:      .word trap_swi
_prefetch_addr: .word trap_prefetch
_data_addr:     .word trap_data
_unused_addr:   .word trap_unused
_irq_addr:      .word trap_irq
_fiq_addr:      .word trap_fiq

/*
 * vectors_init - Copy vector table to address 0x0 (16 words = 64 bytes)
 */
vectors_init:
    push    {r0-r3, lr}
    ldr     r0, =vector_table
    mov     r1, #0x0000
    ldmia   r0!, {r2, r3}
    stmia   r1!, {r2, r3}
    ldmia   r0!, {r2, r3}
    stmia   r1!, {r2, r3}
    ldmia   r0!, {r2, r3}
    stmia   r1!, {r2, r3}
    ldmia   r0!, {r2, r3}
    stmia   r1!, {r2, r3}
    ldmia   r0!, {r2, r3}
    stmia   r1!, {r2, r3}
    ldmia   r0!, {r2, r3}
    stmia   r1!, {r2, r3}
    ldmia   r0!, {r2, r3}
    stmia   r1!, {r2, r3}
    ldmia   r0!, {r2, r3}
    stmia   r1!, {r2, r3}
    pop     {r0-r3, pc}

/*
 * IRQ handler — two paths depending on whether we interrupted user or kernel.
 *
 * User-mode IRQ: build a full trapframe on the SVC (process kernel) stack,
 *   handle the IRQ, optionally yield (preemption), return via usertrapret.
 *
 * Kernel-mode IRQ: save/restore on IRQ stack and return (no preemption).
 */
trap_irq:
    sub     lr, lr, #4          /* Adjust return address */

    /* Check if we interrupted user mode (SPSR mode bits == 0x10) */
    stmfd   sp!, {r0}
    mrs     r0, spsr
    and     r0, r0, #0x1F
    cmp     r0, #0x10
    ldmfd   sp!, {r0}
    beq     irq_from_user

irq_from_kernel:
    /* Kernel-mode IRQ: handle on IRQ stack and return directly */
    stmfd   sp!, {r0-r12, lr}
    bl      irq_handler
    ldmfd   sp!, {r0-r12, pc}^

irq_from_user:
    /*
     * User-mode IRQ: build trapframe on SVC stack (same layout as SWI).
     *
     * State: IRQ mode, lr = return addr, spsr = user CPSR, r0-r12 = user regs.
     * Strategy:
     *   1. Stash r0-r3 on IRQ stack
     *   2. Grab lr_irq, spsr_irq, sp_usr, lr_usr into r0-r3
     *   3. Switch to SVC mode
     *   4. Build trapframe from saved values + remaining user regs
     */
    stmfd   sp!, {r0-r3}       /* Save r0-r3 on IRQ stack */

    mov     r0, lr              /* r0 = return address (adjusted) */
    mrs     r1, spsr            /* r1 = user CPSR */

    /* Get user sp and lr via System mode */
    cps     #0x1F               /* System mode (shares regs with User) */
    mov     r2, sp              /* r2 = sp_usr */
    mov     r3, lr              /* r3 = lr_usr */

    /* Switch to SVC mode (IRQs disabled) — now on process kernel stack */
    cpsid   i, #0x13

    /* Build trapframe (matches struct trapframe layout):
     *   sp_usr, lr_usr, spsr, r0-r12, pc
     * Push in reverse order (stack grows down).
     */

    /* Push pc (return address, in r0) */
    stmfd   sp!, {r0}

    /* Push r4-r12 (still hold user values — unbanked) */
    stmfd   sp!, {r4-r12}

    /* Retrieve original r0-r3 from IRQ stack */
    cps     #0x12               /* IRQ mode */
    ldmfd   sp!, {r4-r7}        /* r4=orig_r0, r5=orig_r1, r6=orig_r2, r7=orig_r3 */
    cps     #0x13               /* SVC mode */

    /* Push original r0-r3 (now in r4-r7) */
    stmfd   sp!, {r4-r7}

    /* Push spsr (user CPSR, in r1) */
    stmfd   sp!, {r1}

    /* Push sp_usr and lr_usr (in r2, r3) */
    stmfd   sp!, {r2, r3}

    /* Trapframe complete. sp points to it. */

    /* Handle the IRQ */
    bl      irq_handler

    /* Preempt: yield if a process is running */
    bl      irq_yield

    /* Return to user mode */
    b       usertrapret

/*
 * SWI (syscall) handler entry
 */
trap_swi:
    /* Save r0-r12 and lr (return addr) onto SVC stack */
    stmfd   sp!, {r0-r12, lr}

    /* Save SPSR (user CPSR) */
    mrs     r0, spsr
    stmfd   sp!, {r0}

    /* Get user sp and lr by switching to System mode */
    cps     #0x1F
    mov     r0, sp
    mov     r1, lr
    cps     #0x13

    stmfd   sp!, {r0, r1}      /* push sp_usr, lr_usr */

    /* sp now points to complete trapframe */
    mov     r0, sp
    bl      syscall

    /* Fall through to usertrapret */

/*
 * usertrapret - Restore trapframe and return to user mode.
 */
usertrapret:
    /* Restore user sp and lr */
    ldmfd   sp!, {r0, r1}

    cps     #0x1F
    mov     sp, r0
    mov     lr, r1
    cps     #0x13

    /* Restore SPSR */
    ldmfd   sp!, {r0}
    msr     spsr_cxsf, r0

    /* Restore r0-r12 and return to user mode (^ restores CPSR from SPSR) */
    ldmfd   sp!, {r0-r12, pc}^

/*
 * forkret - Entry point for newly created processes.
 */
forkret:
    b       usertrapret

/* Fault handlers — print diagnostic and halt */
trap_undef:
    stmfd   sp!, {r0-r3, lr}
    sub     r1, lr, #4          /* Faulting instruction */
    ldr     r0, =_str_undef
    bl      printf
    b       .

trap_prefetch:
    stmfd   sp!, {r0-r3, lr}
    sub     r1, lr, #4
    ldr     r0, =_str_prefetch
    bl      printf
    b       .

trap_data:
    stmfd   sp!, {r0-r3, lr}
    sub     r1, lr, #8          /* Data abort: lr is +8 from faulting instr */
    /* Read DFAR (data fault address register) */
    mrc     p15, 0, r2, c6, c0, 0
    ldr     r0, =_str_data
    bl      printf
    b       .

_str_undef:     .asciz "UNDEF at %p\n"
_str_prefetch:  .asciz "PREFETCH ABORT at %p\n"
_str_data:      .asciz "DATA ABORT at %p, addr %p\n"
.align 2

trap_unused:
    b       trap_unused

trap_fiq:
    b       trap_fiq
