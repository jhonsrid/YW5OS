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
    /* Two valid ranges:
     *   - Reclaimed conventional memory: phys 0x1000..0x9FFFF
     *     (below the VGA hole; page 0 excluded for null-deref safety)
     *   - Normal kernel heap: phys V2P(__end)..PHYSTOP
     * Anything else -- page 0, the VGA/ROM hole (0xA0000..0xFFFFF),
     * the kernel image itself, or above PHYSTOP -- is rejected. */
    {
        uint32 phys = V2P(a);
        int low_ok  = (phys >= 0x1000 && phys < 0xA0000);
        int high_ok = (phys >= (V2P((uint32)__end) & ~(PAGE_SIZE - 1))
                       && phys < PHYSTOP);
        if (!low_ok && !high_ok)
            panic("kfree: out of range %p (phys %x)", va, phys);
    }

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

static uint32 total_phys;   /* total managed memory (bytes) */
static uint32 initial_nfree; /* free page count right after kinit */

void kinit(uint32 phys_top)
{
    kmem.freelist = NULL;
    kmem.nfree = 0;

    /* Clamp phys_top to what the kernel-half PSE mapping actually
       covers. Handing out pages above PHYSTOP would return VAs
       outside the kernel's mapped region and fault on first use. */
    if (phys_top > PHYSTOP)
        phys_top = PHYSTOP;
    total_phys = phys_top;

    /* Free all pages from the first page after the kernel image up
       to phys_top. We work in kernel virtual addresses; the high-half
       window covers all of [0, PHYSTOP). */
    uint32 start = PGROUNDUP((uint32)__end);
    uint32 end   = (uint32)P2V(phys_top);

    for (uint32 a = start; a + PAGE_SIZE <= end; a += PAGE_SIZE)
        kfree((void *)a);

    /* Reclaim conventional memory below the kernel load point.
       By this time we're long past real mode -- the IVT, BDA,
       bootloader scratch, and multiboot info have all been copied
       into kernel globals and are dead. Page 0 is deliberately
       skipped so null-pointer dereferences still fault. The VGA
       hole at 0xA0000..0xBFFFF is hardware video RAM and the ROM
       area at 0xC0000..0xFFFFF is read-only; neither is usable.

       When booted from floppy, boot2.S loaded the raw kernel ELF
       to physical 0x10000 (640 sectors = 320 KiB, ending at 0x60000).
       Preserve that region so sysinstall can read it and write it
       to the hard disk. */
    extern uint32 ramdisk_pa;
    for (uint32 a = (uint32)P2V(0x1000);
         a < (uint32)P2V(0xA0000);
         a += PAGE_SIZE) {
        if (ramdisk_pa && V2P(a) >= 0x10000 && V2P(a) < 0x60000)
            continue;
        kfree((void *)a);
    }

    initial_nfree = kmem.nfree;

    /* Total managed memory = reserved holes + kernel image + free pool.
       This stays constant for the lifetime of the kernel; the mem
       command uses it as the denominator for its breakdown. */
    uint32 kern_end = PGROUNDUP(V2P((uint32)__end));
    total_phys = 0x1000                      /* page 0 (null guard) */
               + (0x100000u - 0xA0000u)      /* VGA/ROM hole */
               + (kern_end - 0x100000u)      /* kernel image */
               + initial_nfree * PAGE_SIZE;  /* free pool */

    klog("kinit", "%u free pages (%u KiB), total managed %u KiB",
           kmem.nfree, (kmem.nfree * PAGE_SIZE) / 1024,
           total_phys / 1024);
}

/* Reclaim the kernel ELF image preserved at 0x10000-0x5FFFF.
 * Called once after sysinstall is done (or by the reclaim command
 * when using the floppy as a live system). Returns the number of
 * pages freed, or 0 if already reclaimed. */
static int kimg_reclaimed;

int kmem_reclaim_kimg(void)
{
    extern uint32 ramdisk_pa;
    if (!ramdisk_pa || kimg_reclaimed)
        return 0;
    kimg_reclaimed = 1;
    int n = 0;
    for (uint32 a = (uint32)P2V(0x10000);
         a < (uint32)P2V(0x60000);
         a += PAGE_SIZE) {
        kfree((void *)a);
        n++;
    }
    total_phys += n * PAGE_SIZE;
    initial_nfree += n;
    return n;
}

int kmem_kimg_present(void)
{
    extern uint32 ramdisk_pa;
    return ramdisk_pa && !kimg_reclaimed;
}

uint32 kmem_free_pages(void)
{
    return kmem.nfree;
}

uint32 kmem_total_phys(void)
{
    return total_phys;
}

uint32 kmem_initial_free(void)
{
    return initial_nfree;
}
