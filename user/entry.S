/*
 * entry.S - User program entry point
 *
 * Called with r0=argc, r1=argv (set up by exec).
 * After main returns, exit with main's return value.
 */

.section .text.entry
.globl _start

_start:
    push    {r0, r1}
    bl      environ_init
    bl      stdio_init
    pop     {r0, r1}
    bl      main
    /* r0 = main's return value — save it, run atexit, then exit */
    mov     r4, r0
    bl      _run_atexit
    mov     r0, r4
    mov     r7, #1      /* SYS_exit */
    swi     #0
1:  b       1b
