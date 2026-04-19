/*
 * setjmp.S - setjmp/longjmp for i486
 *
 * jmp_buf layout (6 longs):
 *   [0] ebx
 *   [1] esi
 *   [2] edi
 *   [3] ebp
 *   [4] esp (caller's, after popping our return address)
 *   [5] eip (return address)
 */

.text

.globl setjmp
setjmp:
    movl    4(%esp), %eax           /* eax = &jmp_buf */
    movl    %ebx,  0(%eax)
    movl    %esi,  4(%eax)
    movl    %edi,  8(%eax)
    movl    %ebp, 12(%eax)
    leal    4(%esp), %ecx           /* caller's esp = our esp + 4 */
    movl    %ecx, 16(%eax)
    movl    (%esp), %ecx            /* return address */
    movl    %ecx, 20(%eax)
    xorl    %eax, %eax              /* return 0 */
    ret

.globl longjmp
longjmp:
    movl    4(%esp), %edx           /* edx = &jmp_buf */
    movl    8(%esp), %eax           /* eax = val */
    testl   %eax, %eax
    jnz     1f
    movl    $1, %eax                /* val 0 -> return 1 */
1:
    movl     0(%edx), %ebx
    movl     4(%edx), %esi
    movl     8(%edx), %edi
    movl    12(%edx), %ebp
    movl    16(%edx), %esp
    movl    20(%edx), %ecx          /* return address */
    jmp     *%ecx
