/*
 * usys.S - User-space syscall stubs
 *
 * ARM calling convention: args in r0-r3, syscall number in r7.
 * r7 is callee-saved, so we must save/restore it around the SWI.
 */

.macro SYSCALL name, num
.globl \name
\name:
    push    {r7, lr}
    mov     r7, #\num
    swi     #0
    pop     {r7, pc}
.endm

SYSCALL write,   4
SYSCALL read,    5
SYSCALL fork,    2
SYSCALL exec,    7
SYSCALL wait,    3
SYSCALL wait2,   31
SYSCALL pipe,    22
SYSCALL dup,     10
SYSCALL open,    15
SYSCALL close,   21
SYSCALL mknod,   17
SYSCALL mkdir,   20
SYSCALL chdir,   9
SYSCALL getpid,  11
SYSCALL fstat,   8
SYSCALL unlink,  18
SYSCALL link,    19
SYSCALL kill,    6
SYSCALL sbrk,    12
SYSCALL fbmap,   23
SYSCALL fbinfo,  24
SYSCALL lseek,   25
SYSCALL stat,    26
SYSCALL uptime,  27
SYSCALL getcwd,  28
SYSCALL chmod,   32
SYSCALL readraw,  33
SYSCALL dup2,     36
SYSCALL fbflip,   37
SYSCALL setclock, 34
SYSCALL gettime,  35
SYSCALL signal,  29
SYSCALL sigreturn, 30

/* exit doesn't return, no need to restore r7 */
.globl exit
exit:
    mov     r7, #1
    swi     #0
1:  b       1b
