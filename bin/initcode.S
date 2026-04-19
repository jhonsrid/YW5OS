/*
 * initcode.S - i486 first user program
 *
 * Bootstrap: open /dev/console as fd 0, dup it to fd 1 + fd 2, then
 * exec /bin/init. /dev/console, /dev/null, /dev/zero are pre-created
 * by mkfs.
 */

.set SYS_exit,  1
.set SYS_exec,  7
.set SYS_dup,   10
.set SYS_open,  15

.set O_RDWR,    2

.section .text
.globl _start
_start:
    /* open("/dev/console", O_RDWR) -> fd 0 */
    movl    $SYS_open, %eax
    movl    $str_console, %ebx
    movl    $O_RDWR, %ecx
    int     $0x80

    /* dup(0) -> fd 1 (stdout) */
    movl    $SYS_dup, %eax
    movl    $0, %ebx
    int     $0x80

    /* dup(0) -> fd 2 (stderr) */
    movl    $SYS_dup, %eax
    movl    $0, %ebx
    int     $0x80

    /* exec("/bin/init", argv) */
    movl    $SYS_exec, %eax
    movl    $str_init, %ebx
    movl    $argv, %ecx
    int     $0x80

    /* If exec fails, exit(1) */
    movl    $SYS_exit, %eax
    movl    $1, %ebx
    int     $0x80
1:  jmp     1b

str_console: .asciz "/dev/console"
str_init:    .asciz "/bin/init"

.align 4
argv:
    .long   str_init
    .long   0
