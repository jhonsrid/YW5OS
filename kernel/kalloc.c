/*
 * kalloc.c - Physical page allocator (i386, higher-half kernel)
 *
 * Free pages live on a singly-linked list. The pointers stored in
 * pages and returned by kalloc() are KERNEL VIRTUAL addresses in the
 * high-half identity window [KERNBASE, KERNBASE+PHYSTOP). Code that
 * needs the matching physical address must call V2P().
 */

#include "types.h"
#include "kalloc.h"
#include "vm.h"
#include "printf.h"
#include "klog.h"

extern char __end[];

struct freepage {
    struct freepage *next;
};

static struct {
    struct freepage *freelist;
    uint32 nfree;
} kmem;

void kfree(void *va)
{
    uint32 a = (uint32)va;

    if (a % PAGE_SIZE != 0)
        panic("kfree: unaligned %p", va);
    if (a < (uint32)__end || V2P(a) >= PHYSTOP)
        panic("kfree: out of range %p", va);

    /* Fill with junk to catch use-after-free. */
    uint8 *p = (uint8 *)va;
    for (uint32 i = 0; i < PAGE_SIZE; i++)
        p[i] = 0xAA;

    struct freepage *fp = (struct freepage *)va;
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

    /* Poison so use-before-init is loud. */
    uint8 *p = (uint8 *)fp;
    for (uint32 i = 0; i < PAGE_SIZE; i++)
        p[i] = 0x55;

    return (void *)fp;
}

void kinit(uint32 phys_top)
{
    kmem.freelist = NULL;
    kmem.nfree = 0;

    /* Clamp phys_top to what the kernel-half PSE mapping actually
       covers. Handing out pages above PHYSTOP would return VAs
       outside the kernel's mapped region and fault on first use. */
    if (phys_top > PHYSTOP)
        phys_top = PHYSTOP;

    /* Free all pages from the first page after the kernel image up
       to phys_top. We work in kernel virtual addresses; the high-half
       window covers all of [0, PHYSTOP). */
    uint32 start = PGROUNDUP((uint32)__end);
    uint32 end   = (uint32)P2V(phys_top);

    for (uint32 a = start; a + PAGE_SIZE <= end; a += PAGE_SIZE)
        kfree((void *)a);

    klog("kinit", "%u free pages (%u MB), phys_top=0x%x",
           kmem.nfree, (kmem.nfree * PAGE_SIZE) / (1024 * 1024),
           phys_top);
}

uint32 kmem_free_pages(void)
{
    return kmem.nfree;
}
