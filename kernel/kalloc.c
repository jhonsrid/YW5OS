/*
 * kalloc.c - Physical page allocator
 *
 * Simple free-list allocator (xv6 style).
 * Each free page contains a pointer to the next free page at its start.
 *
 * Memory layout (RPi Zero, 512MB RAM):
 *   0x00000000 - 0x00007FFF : Exception vectors, stacks (reserved)
 *   0x00008000 - __end      : Kernel code + data
 *   __end      - PHYS_TOP   : Free pages
 *
 * QEMU raspi0 provides 512MB (0x20000000 bytes), but the peripheral
 * region starts at 0x20000000, so usable RAM is 0x00000000 - 0x1FFFFFFF.
 */

#include "types.h"
#include "kalloc.h"
#include "printf.h"

#define PHYS_TOP    0x20000000  /* 512 MB — peripheral base */

extern char __end[];  /* Defined by linker script */

struct freepage {
    struct freepage *next;
};

static struct {
    struct freepage *freelist;
    uint32 nfree;
} kmem;

void kfree(void *pa)
{
    uintptr addr = (uintptr)pa;

    /* Sanity checks */
    if (addr % PAGE_SIZE != 0)
        panic("kfree: unaligned address %p", pa);
    if (addr < (uintptr)__end || addr >= PHYS_TOP)
        panic("kfree: address out of range %p", pa);

    /* Fill with junk to catch use-after-free */
    uint8 *p = (uint8 *)pa;
    for (uint32 i = 0; i < PAGE_SIZE; i++)
        p[i] = 0xAA;

    struct freepage *fp = (struct freepage *)pa;
    fp->next = kmem.freelist;
    kmem.freelist = fp;
    kmem.nfree++;
}

void *kalloc(void)
{
    struct freepage *fp = kmem.freelist;
    if (fp == NULL)
        return NULL;

    kmem.freelist = fp->next;
    kmem.nfree--;

    /* Fill with junk to catch uninitialized reads */
    uint8 *p = (uint8 *)fp;
    for (uint32 i = 0; i < PAGE_SIZE; i++)
        p[i] = 0x55;

    return (void *)fp;
}

void kinit(void)
{
    kmem.freelist = NULL;
    kmem.nfree = 0;

    /* Free all pages from end of kernel to top of physical RAM */
    uintptr start = PGROUNDUP((uintptr)__end);
    uintptr end = PHYS_TOP;

    for (uintptr pa = start; pa + PAGE_SIZE <= end; pa += PAGE_SIZE)
        kfree((void *)pa);

    printf("kinit: %u free pages (%u MB)\n",
           kmem.nfree, (kmem.nfree * PAGE_SIZE) / (1024 * 1024));
}

uint32 kmem_free_pages(void)
{
    return kmem.nfree;
}
