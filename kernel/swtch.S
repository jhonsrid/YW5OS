/*
 * swtch.S - Context switch for ARMv6
 *
 * void swtch(struct context **old, struct context *new_ctx);
 *
 * Save callee-saved registers (r4-r11) and lr onto current stack,
 * store sp into *old, load sp from new_ctx, restore registers.
 *
 * r0 = struct context **old  (where to save current sp)
 * r1 = struct context *new   (sp to restore)
 */

.globl swtch

swtch:
    /* Save current context */
    push    {r4-r11, lr}

    /* *old = sp */
    str     sp, [r0]

    /* sp = new_ctx */
    mov     sp, r1

    /* Restore new context and return */
    pop     {r4-r11, pc}
