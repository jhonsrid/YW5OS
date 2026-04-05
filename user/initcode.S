/*
 * initcode.S - Bootstrap: open /dev/console then exec /bin/init
 *
 * /dev/console, /dev/null, /dev/zero are pre-created by mkfs.
 */

.section .text
.globl _start

.equ SYS_exit,    1
.equ SYS_write,   4
.equ SYS_exec,    7
.equ SYS_dup,    10
.equ SYS_open,   15

.equ O_RDWR,    0x002

_start:
    /* open("/dev/console", O_RDWR) -> fd 0 */
    adr     r0, str_console
    mov     r1, #O_RDWR
    mov     r7, #SYS_open
    swi     #0

    /* dup(0) -> fd 1 (stdout), fd 2 (stderr) */
    mov     r0, #0
    mov     r7, #SYS_dup
    swi     #0
    mov     r0, #0
    mov     r7, #SYS_dup
    swi     #0

    /* exec("/bin/init", {"init", 0}) */
    adr     r0, str_init
    adr     r1, argv
    mov     r7, #SYS_exec
    swi     #0

    /* If exec fails, print error and exit */
    mov     r0, #1
    adr     r1, str_err
    mov     r2, #(str_err_end - str_err)
    mov     r7, #SYS_write
    swi     #0

    mov     r0, #1
    mov     r7, #SYS_exit
    swi     #0

.align 2
str_console:    .asciz "/dev/console"
.align 2
str_init:       .asciz "/bin/init"
.align 2
str_err:        .ascii "initcode: exec init failed\n"
str_err_end:
.align 2
argv:
    .word str_init
    .word 0
