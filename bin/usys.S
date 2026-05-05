/*
 * usys.S - i486 syscall stubs for yw5os
 *
 * cdecl wrapper -> int $0x80 with eax=num, ebx/ecx/edx/esi/edi=args.
 * The kernel reads args from those registers (see kernel/syscall.c).
 *
 * exit doesn't return, all others restore the saved callee-saved regs.
 */

#define SYSCALL5(name, num)                       \
.globl name;                                      \
name:                                             \
    pushl   %ebx;                                 \
    pushl   %esi;                                 \
    pushl   %edi;                                 \
    movl    $num, %eax;                           \
    movl    16(%esp), %ebx;                       \
    movl    20(%esp), %ecx;                       \
    movl    24(%esp), %edx;                       \
    movl    28(%esp), %esi;                       \
    movl    32(%esp), %edi;                       \
    int     $0x80;                                \
    popl    %edi;                                 \
    popl    %esi;                                 \
    popl    %ebx;                                 \
    ret

.text

SYSCALL5(write,    4)
SYSCALL5(read,     5)
SYSCALL5(fork,     2)
SYSCALL5(exec,     7)
SYSCALL5(wait,     3)
SYSCALL5(wait2,    31)
SYSCALL5(pipe,     22)
SYSCALL5(dup,      10)
SYSCALL5(open,     15)
SYSCALL5(close,    21)
SYSCALL5(mknod,    17)
SYSCALL5(mkdir,    20)
SYSCALL5(chdir,    9)
SYSCALL5(getpid,   11)
SYSCALL5(fstat,    8)
SYSCALL5(unlink,   18)
SYSCALL5(link,     19)
SYSCALL5(kill,     6)
SYSCALL5(sbrk,     12)
SYSCALL5(fbmap,    23)
SYSCALL5(fbinfo,   24)
SYSCALL5(lseek,    25)
SYSCALL5(stat,     26)
SYSCALL5(uptime,   27)
SYSCALL5(getcwd,   28)
SYSCALL5(chmod,    32)
SYSCALL5(readraw,  33)
SYSCALL5(dup2,     36)
SYSCALL5(fbflip,   37)
SYSCALL5(setclock, 34)
SYSCALL5(gettime,  35)
SYSCALL5(uptime_us, 38)
SYSCALL5(shutdown,  39)
SYSCALL5(fbvsync,   40)
SYSCALL5(opl3,      41)
SYSCALL5(usleep,    42)
SYSCALL5(fbpresent, 43)
SYSCALL5(waitnh,    44)
SYSCALL5(readraw_nb, 45)
SYSCALL5(setfgpid,  46)
SYSCALL5(audioflush, 47)
SYSCALL5(socket,    48)
SYSCALL5(bind,      49)
SYSCALL5(listen,    50)
SYSCALL5(accept,    51)
SYSCALL5(connect,   52)
SYSCALL5(ping,      53)
SYSCALL5(ps,        54)
SYSCALL5(_rlog,     55)
SYSCALL5(klog_dump, 56)
SYSCALL5(statfs,    57)
SYSCALL5(meminfo,   58)
SYSCALL5(settty,    59)
SYSCALL5(fbpalette, 65)
SYSCALL5(kbd_releases, 66)
SYSCALL5(resolve,   60)
SYSCALL5(read_nb,   61)
SYSCALL5(diskrw,    62)
SYSCALL5(readkimg,  63)
SYSCALL5(reclaimkimg, 64)
SYSCALL5(_kernel_signal, 29)
SYSCALL5(sigreturn,30)

.globl exit
exit:
    movl    4(%esp), %ebx       /* status */
    movl    $1, %eax            /* SYS_exit */
    int     $0x80
1:  jmp     1b
