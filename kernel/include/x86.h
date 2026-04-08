/*
 * x86.h - i386 inline assembly helpers
 */
#pragma once

#include "types.h"

/* ---- Port I/O ---- */

static inline void outb(uint16 port, uint8 val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8 inb(uint16 port)
{
    uint8 val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void outw(uint16 port, uint16 val)
{
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint16 inw(uint16 port)
{
    uint16 val;
    __asm__ volatile("inw %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void outl(uint16 port, uint32 val)
{
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint32 inl(uint16 port)
{
    uint32 val;
    __asm__ volatile("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void insl(uint16 port, void *addr, uint32 cnt)
{
    __asm__ volatile("cld; rep insl"
                     : "=D"(addr), "=c"(cnt)
                     : "d"(port), "0"(addr), "1"(cnt)
                     : "memory", "cc");
}

static inline void outsl(uint16 port, const void *addr, uint32 cnt)
{
    __asm__ volatile("cld; rep outsl"
                     : "=S"(addr), "=c"(cnt)
                     : "d"(port), "0"(addr), "1"(cnt)
                     : "cc");
}

/* ---- Control flow ---- */

static inline void cli(void) { __asm__ volatile("cli"); }
static inline void sti(void) { __asm__ volatile("sti"); }
static inline void hlt(void) { __asm__ volatile("hlt"); }

static inline uint32 read_eflags(void)
{
    uint32 v;
    __asm__ volatile("pushfl; popl %0" : "=r"(v));
    return v;
}

static inline void write_eflags(uint32 v)
{
    __asm__ volatile("pushl %0; popfl" : : "r"(v));
}

#define FL_IF 0x00000200    /* Interrupt enable flag */

static inline uint32 rcr2(void)
{
    uint32 v;
    __asm__ volatile("movl %%cr2, %0" : "=r"(v));
    return v;
}

static inline uint32 rcr3(void)
{
    uint32 v;
    __asm__ volatile("movl %%cr3, %0" : "=r"(v));
    return v;
}

/* ---- Descriptor table loaders ---- */

struct desc_ptr {
    uint16 limit;
    uint32 base;
} __attribute__((packed));

static inline void lgdt(const struct desc_ptr *p)
{
    __asm__ volatile("lgdt (%0)" : : "r"(p));
}

static inline void lidt(const struct desc_ptr *p)
{
    __asm__ volatile("lidt (%0)" : : "r"(p));
}

static inline void ltr(uint16 sel)
{
    __asm__ volatile("ltr %0" : : "r"(sel));
}

/* Segment selector reload is implemented in gdt.c (needs immediate CS). */
