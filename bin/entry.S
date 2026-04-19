/*
 * entry.S - i486 user-program entry point
 *
 * exec() builds the user stack so that on entry:
 *   esp+0  = sentinel return address (0xFFFFFFFF)
 *   esp+4  = argc
 *   esp+8  = argv (char **)
 *
 * That matches cdecl, so we can call main(argc, argv) directly. After
 * main returns, run atexit handlers, then call exit() with the status.
 */

.section .text.entry, "ax"
.globl _start
_start:
    xorl    %ebp, %ebp                  /* terminate frame chain */

    /* Initialise environment + stdio. They take no args. */
    call    environ_init
    call    stdio_init

    /* main(argc, argv) -- argc and argv are already on the stack at
       offsets 4 and 8 from our entry esp. We didn't push anything, so
       (esp+4)/(esp+8) still hold them. Push them as cdecl args. */
    movl    8(%esp), %eax        /* argv */
    movl    4(%esp), %edx        /* argc */
    pushl   %eax
    pushl   %edx
    call    main
    addl    $8, %esp

    /* eax = main's return value */
    pushl   %eax
    call    _run_atexit
    /* eax/edx may be clobbered, but our pushed status is still on the stack */

    /* exit(status) */
    /* status was at the top of the stack from the pushl above */
    call    exit
1:  jmp     1b
