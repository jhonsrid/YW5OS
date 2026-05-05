#pragma once

#include "types.h"

/*
 * Trapframe -- saved CPU state on the kernel stack at trap entry.
 *
 * Layout matches the push order in vectors.S:
 *   1) CPU pushes (on interrupt): [ss, useresp,] eflags, cs, eip
 *      ss/useresp only present when crossing privilege levels.
 *   2) Vector stub pushes: err (or 0), trapno
 *   3) alltraps pushes: ds, es, fs, gs, then PUSHAL (eax..edi)
 *
 * pushal order on i386 (high to low addresses pushed in this order):
 *   eax, ecx, edx, ebx, esp(orig), ebp, esi, edi
 * so reading the struct from low to high gives edi..eax.
 */
struct trapframe {
    /* Pushed by alltraps via pushal */
    uint32 edi;
    uint32 esi;
    uint32 ebp;
    uint32 oesp;        /* useless */
    uint32 ebx;
    uint32 edx;
    uint32 ecx;
    uint32 eax;

    /* Pushed by alltraps before pushal */
    uint16 gs; uint16 padding1;
    uint16 fs; uint16 padding2;
    uint16 es; uint16 padding3;
    uint16 ds; uint16 padding4;

    /* Pushed by vector stub */
    uint32 trapno;

    /* Pushed by CPU (or vector stub for traps without an error code) */
    uint32 err;
    uint32 eip;
    uint16 cs; uint16 padding5;
    uint32 eflags;

    /* Only present when the trap caused a privilege level change */
    uint32 useresp;
    uint16 ss; uint16 padding6;
};

/* CPU exception vectors */
#define T_DIVIDE     0
#define T_DEBUG      1
#define T_NMI        2
#define T_BRKPT      3
#define T_OFLOW      4
#define T_BOUND      5
#define T_ILLOP      6
#define T_DEVNA      7      /* device not available (was T_DEVICE) */
#define T_DBLFLT     8
#define T_TSS        10
#define T_SEGNP      11
#define T_STACK      12
#define T_GPFLT      13
#define T_PGFLT      14
#define T_FPERR      16
#define T_ALIGN      17
#define T_MCHK       18
#define T_SIMDERR    19

/* IRQ vector base -- PIC remapped to 0x20..0x2F */
#define IRQ_OFFSET   32
#define IRQ_TIMER    0
#define IRQ_KBD      1
#define IRQ_IDE      14

/* Syscall vector */
#define T_SYSCALL    0x80

/* Syscall numbers */
#define SYS_exit     1
#define SYS_fork     2
#define SYS_wait     3
#define SYS_write    4
#define SYS_read     5
#define SYS_kill     6
#define SYS_exec     7
#define SYS_fstat    8
#define SYS_chdir    9
#define SYS_dup      10
#define SYS_getpid   11
#define SYS_sbrk     12
#define SYS_open     15
#define SYS_mknod    17
#define SYS_unlink   18
#define SYS_link     19
#define SYS_mkdir    20
#define SYS_close    21
#define SYS_pipe     22
#define SYS_fbmap    23
#define SYS_fbinfo   24
#define SYS_lseek    25
#define SYS_stat     26
#define SYS_uptime   27
#define SYS_getcwd   28
#define SYS_signal   29
#define SYS_sigret   30
#define SYS_wait2    31
#define SYS_chmod    32
#define SYS_readraw  33
#define SYS_setclock 34
#define SYS_gettime  35
#define SYS_dup2     36
#define SYS_fbflip   37
#define SYS_uptime_us 38
#define SYS_shutdown 39
#define SYS_fbvsync  40
#define SYS_opl3     41
#define SYS_usleep   42
#define SYS_fbpresent 43
#define SYS_waitnh   44
#define SYS_readraw_nb 45
#define SYS_setfgpid  46
#define SYS_audioflush 47
#define SYS_socket    48
#define SYS_bind      49
#define SYS_listen    50
#define SYS_accept    51
#define SYS_connect   52
#define SYS_ping      53
#define SYS_ps        54
#define SYS_rlog      55
#define SYS_klog_dump 56
#define SYS_statfs    57
#define SYS_meminfo   58
#define SYS_settty    59
#define SYS_resolve   60
#define SYS_read_nb   61
#define SYS_diskrw    62
#define SYS_readkimg  63
#define SYS_reclaimkimg 64
#define SYS_fbpalette 65
#define SYS_kbd_releases 66

void trap(struct trapframe *tf);
