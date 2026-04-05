/*
 * setjmp.S - setjmp/longjmp for ARM
 *
 * jmp_buf layout (16 uint32s):
 *   [0]-[7]  = r4-r11 (callee-saved registers)
 *   [8]      = sp
 *   [9]      = lr (return address)
 */

.globl setjmp
setjmp:
    /* r0 = jmp_buf */
    stmia   r0, {r4-r11, sp, lr}
    mov     r0, #0
    bx      lr

.globl longjmp
longjmp:
    /* r0 = jmp_buf, r1 = val */
    ldmia   r0, {r4-r11, sp, lr}
    mov     r0, r1
    /* If val == 0, return 1 instead */
    cmp     r0, #0
    moveq   r0, #1
    bx      lr
