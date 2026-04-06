/*
 * gdt.c - Global Descriptor Table setup
 *
 * Installs a flat 32-bit GDT (kernel code/data, user code/data, TSS slot).
 * Step 2 only uses the kernel selectors; user + TSS slots are written but
 * the TSS itself is not loaded until step 4.
 */

#include "types.h"
#include "x86.h"
#include "gdt.h"
#include "string.h"

struct seg_desc {
    uint16 lim_lo;
    uint16 base_lo;
    uint8  base_mid;
    uint8  access;
    uint8  lim_hi_flags;
    uint8  base_hi;
} __attribute__((packed));

/* Task State Segment (i386). We only use ss0 + esp0; the rest stays 0. */
struct tss {
    uint32 link;
    uint32 esp0;
    uint32 ss0;
    uint32 esp1, ss1, esp2, ss2;
    uint32 cr3;
    uint32 eip, eflags;
    uint32 eax, ecx, edx, ebx;
    uint32 esp, ebp, esi, edi;
    uint32 es, cs, ss, ds, fs, gs;
    uint32 ldt;
    uint16 trap;
    uint16 iomap_base;
} __attribute__((packed));

#define NSEG 6
static struct seg_desc gdt[NSEG];
static struct desc_ptr gdt_ptr;
static struct tss      tss0;

#define ACC_PRESENT  0x80
#define ACC_S        0x10  /* code/data (not system) */
#define ACC_DPL_U    0x60
#define ACC_EXEC     0x08
#define ACC_RW       0x02
#define ACC_ACCESSED 0x01

#define FLAG_4K      0x80
#define FLAG_32BIT   0x40

static void set_seg(int i, uint32 base, uint32 limit, uint8 access, uint8 flags)
{
    gdt[i].lim_lo       = limit & 0xFFFF;
    gdt[i].base_lo      = base & 0xFFFF;
    gdt[i].base_mid     = (base >> 16) & 0xFF;
    gdt[i].access       = access;
    gdt[i].lim_hi_flags = ((limit >> 16) & 0x0F) | (flags & 0xF0);
    gdt[i].base_hi      = (base >> 24) & 0xFF;
}

void gdt_init(void)
{
    /* Null descriptor */
    set_seg(0, 0, 0, 0, 0);

    /* Kernel code: base=0, limit=4G, ring 0, exec/read */
    set_seg(SEG_KCODE, 0, 0xFFFFF,
            ACC_PRESENT | ACC_S | ACC_EXEC | ACC_RW,
            FLAG_4K | FLAG_32BIT);

    /* Kernel data: base=0, limit=4G, ring 0, read/write */
    set_seg(SEG_KDATA, 0, 0xFFFFF,
            ACC_PRESENT | ACC_S | ACC_RW,
            FLAG_4K | FLAG_32BIT);

    /* User code: base=0, limit=4G, ring 3, exec/read */
    set_seg(SEG_UCODE, 0, 0xFFFFF,
            ACC_PRESENT | ACC_S | ACC_DPL_U | ACC_EXEC | ACC_RW,
            FLAG_4K | FLAG_32BIT);

    /* User data: base=0, limit=4G, ring 3, read/write */
    set_seg(SEG_UDATA, 0, 0xFFFFF,
            ACC_PRESENT | ACC_S | ACC_DPL_U | ACC_RW,
            FLAG_4K | FLAG_32BIT);

    /* TSS descriptor: base = &tss0, limit = sizeof(tss)-1, type 0x89
       (32-bit available TSS, present, DPL=0). */
    {
        uint32 base  = (uint32)&tss0;
        uint32 limit = sizeof(tss0) - 1;
        gdt[SEG_TSS].lim_lo       = limit & 0xFFFF;
        gdt[SEG_TSS].base_lo      = base & 0xFFFF;
        gdt[SEG_TSS].base_mid     = (base >> 16) & 0xFF;
        gdt[SEG_TSS].access       = 0x89;        /* P|S=0|type=9 (32-bit TSS) */
        gdt[SEG_TSS].lim_hi_flags = (limit >> 16) & 0x0F;
        gdt[SEG_TSS].base_hi      = (base >> 24) & 0xFF;
    }

    /* Initialise the TSS itself. esp0 is set per-process by switchuvm. */
    memset(&tss0, 0, sizeof(tss0));
    tss0.ss0  = KDATA_SEL;
    tss0.esp0 = 0;
    tss0.iomap_base = sizeof(tss0);

    gdt_ptr.limit = sizeof(gdt) - 1;
    gdt_ptr.base  = (uint32)gdt;

    lgdt(&gdt_ptr);

    /*
     * Reload data segments and far-jump to reload CS. The selectors are
     * immediates so the assembler can encode them.
     */
    __asm__ volatile(
        "movw %0, %%ds\n\t"
        "movw %0, %%es\n\t"
        "movw %0, %%fs\n\t"
        "movw %0, %%gs\n\t"
        "movw %0, %%ss\n\t"
        "ljmp $" "0x08" ", $1f\n\t"   /* SEG_KCODE << 3 = 0x08 */
        "1:\n\t"
        : : "r"((uint16)KDATA_SEL) : "memory");

    /* Load the TSS selector. */
    ltr(SEG_TSS << 3);
}

void tss_set_kstack(uint32 esp0)
{
    tss0.esp0 = esp0;
    tss0.ss0  = KDATA_SEL;
}
