#pragma once

#include "types.h"

/*
 * Trapframe — saved user-mode registers on the kernel stack.
 *
 * Layout matches the push/pop order in vectors.S trap_swi/usertrapret.
 * Offsets are used by assembly code, so keep this in sync.
 */
struct trapframe {
    uint32 sp_usr;  /* offset  0: user stack pointer */
    uint32 lr_usr;  /* offset  4: user link register */
    uint32 spsr;    /* offset  8: saved program status register (user CPSR) */
    uint32 r0;      /* offset 12 */
    uint32 r1;      /* offset 16 */
    uint32 r2;      /* offset 20 */
    uint32 r3;      /* offset 24 */
    uint32 r4;      /* offset 28 */
    uint32 r5;      /* offset 32 */
    uint32 r6;      /* offset 36 */
    uint32 r7;      /* offset 40: syscall number */
    uint32 r8;      /* offset 44 */
    uint32 r9;      /* offset 48 */
    uint32 r10;     /* offset 52 */
    uint32 r11;     /* offset 56 */
    uint32 r12;     /* offset 60 */
    uint32 pc;      /* offset 64: return address */
};

/* Syscall numbers */
#define SYS_exit    1
#define SYS_fork    2
#define SYS_wait    3
#define SYS_write   4
#define SYS_read    5
#define SYS_kill    6
#define SYS_exec    7
#define SYS_fstat   8
#define SYS_chdir   9
#define SYS_dup     10
#define SYS_getpid  11
#define SYS_sbrk    12
#define SYS_open    15
#define SYS_mknod   17
#define SYS_unlink  18
#define SYS_link    19
#define SYS_mkdir   20
#define SYS_close   21
#define SYS_pipe    22
#define SYS_fbmap   23
#define SYS_fbinfo  24
#define SYS_lseek   25
#define SYS_stat    26
#define SYS_uptime  27
#define SYS_getcwd  28
#define SYS_signal  29
#define SYS_sigret  30
#define SYS_wait2   31
#define SYS_chmod   32
#define SYS_readraw 33
#define SYS_setclock 34
#define SYS_gettime  35
#define SYS_dup2     36
#define SYS_fbflip   37

/* ARM processor modes */
#define PSR_MODE_USR    0x10
#define PSR_MODE_SVC    0x13
#define PSR_MODE_SYS    0x1F

void syscall(struct trapframe *tf);
