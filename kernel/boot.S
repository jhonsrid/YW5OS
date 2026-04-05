/*
 * boot.S - ARM startup code for Raspberry Pi Zero
 *
 * Entry point: _start
 * Sets up stacks for SVC and IRQ modes, zeroes BSS, calls kernel_main.
 */

.section .text.boot
.globl _start

_start:
    /* Ensure we are in SVC (supervisor) mode with IRQs/FIQs disabled */
    cpsid   if, #0x13

    /*
     * Set up IRQ mode stack.
     * Switch to IRQ mode, set sp, switch back to SVC.
     * IRQ stack: 0x4000 (below SVC stack, 8KB each)
     */
    cps     #0x17           /* ABT mode */
    ldr     sp, =0x3000
    cps     #0x1B           /* UND mode */
    ldr     sp, =0x2800
    cps     #0x12           /* IRQ mode */
    ldr     sp, =0x4000
    cps     #0x13           /* Back to SVC mode */

    /* SVC stack at 0x8000 (grows downward, kernel code is above) */
    ldr     sp, =_start

    /* Zero the BSS section */
    ldr     r0, =__bss_start
    ldr     r1, =__bss_end
    mov     r2, #0
1:
    cmp     r0, r1
    strlt   r2, [r0], #4
    blt     1b

    /* Jump to C entry point */
    bl      kernel_main

    /* If kernel_main returns, hang */
halt:
    wfe
    b       halt
