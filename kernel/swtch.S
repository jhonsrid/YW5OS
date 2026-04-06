/*
 * swtch.S - Context switch for i386
 *
 * void swtch(struct context **old, struct context *new);
 *
 * Saves callee-saved registers (ebp, ebx, esi, edi) and the return
 * address (eip, on the stack already from `call`). The "context" is
 * just the saved value of esp pointing at this frame.
 */

.section .text
.globl swtch
.type   swtch, @function
swtch:
    movl    4(%esp), %eax           /* eax = old (struct context **) */
    movl    8(%esp), %edx           /* edx = new (struct context *)  */

    /* Save callee-saved registers onto the current (old) stack. */
    pushl   %ebp
    pushl   %ebx
    pushl   %esi
    pushl   %edi

    /* *old = current esp */
    movl    %esp, (%eax)

    /* Switch stacks. */
    movl    %edx, %esp

    /* Restore callee-saved registers from the new stack. */
    popl    %edi
    popl    %esi
    popl    %ebx
    popl    %ebp

    /* `ret` pops the saved eip from new context and resumes there. */
    ret

.size swtch, . - swtch
