/*
 * vectors.S - i386 trap stubs and common alltraps/trapret
 *
 * One stub per vector. Each stub:
 *   - pushes a dummy 0 error code (for vectors that don't push one)
 *   - pushes the trap number
 *   - jumps to alltraps
 *
 * alltraps builds the rest of struct trapframe, calls trap(tf), then
 * trapret restores everything and irets.
 */

.section .text

.globl alltraps
alltraps:
    /* At entry: CPU pushed [ss, useresp,] eflags, cs, eip, then either
       err+trapno or 0+trapno via the vector stub. We push segment regs
       and the general-purpose register file. */
    pushl   %ds
    pushl   %es
    pushl   %fs
    pushl   %gs
    pushal

    /* Switch to kernel data segments. */
    movw    $0x10, %ax        /* SEG_KDATA << 3 */
    movw    %ax, %ds
    movw    %ax, %es

    /* Pass trapframe pointer to C trap(). */
    pushl   %esp
    call    trap
    addl    $4, %esp

.globl trapret
trapret:
    popal
    popl    %gs
    popl    %fs
    popl    %es
    popl    %ds
    addl    $8, %esp          /* skip trapno + err */
    iret

/* ---- Vector stubs ---------------------------------------------------- */

.macro VECTOR_NOEC num
.globl vector\num
vector\num:
    pushl   $0
    pushl   $\num
    jmp     alltraps
.endm

.macro VECTOR_EC num
.globl vector\num
vector\num:
    pushl   $\num
    jmp     alltraps
.endm

/* CPU exceptions 0..31 */
VECTOR_NOEC 0
VECTOR_NOEC 1
VECTOR_NOEC 2
VECTOR_NOEC 3
VECTOR_NOEC 4
VECTOR_NOEC 5
VECTOR_NOEC 6
VECTOR_NOEC 7
VECTOR_EC   8
VECTOR_NOEC 9
VECTOR_EC   10
VECTOR_EC   11
VECTOR_EC   12
VECTOR_EC   13
VECTOR_EC   14
VECTOR_NOEC 15
VECTOR_NOEC 16
VECTOR_EC   17
VECTOR_NOEC 18
VECTOR_NOEC 19
VECTOR_NOEC 20
VECTOR_NOEC 21
VECTOR_NOEC 22
VECTOR_NOEC 23
VECTOR_NOEC 24
VECTOR_NOEC 25
VECTOR_NOEC 26
VECTOR_NOEC 27
VECTOR_NOEC 28
VECTOR_NOEC 29
VECTOR_NOEC 30
VECTOR_NOEC 31

/* PIC IRQs at 32..47 */
VECTOR_NOEC 32
VECTOR_NOEC 33
VECTOR_NOEC 34
VECTOR_NOEC 35
VECTOR_NOEC 36
VECTOR_NOEC 37
VECTOR_NOEC 38
VECTOR_NOEC 39
VECTOR_NOEC 40
VECTOR_NOEC 41
VECTOR_NOEC 42
VECTOR_NOEC 43
VECTOR_NOEC 44
VECTOR_NOEC 45
VECTOR_NOEC 46
VECTOR_NOEC 47

/* Syscall (used in step 4) */
VECTOR_NOEC 128
