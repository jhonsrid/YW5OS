/*
 * kernel.c - yw5os i386 kernel entry point
 *
 *   1. Multiboot bootstrap, paging, higher half (boot.S + vm_init).
 *   2. GDT, IDT, PIC, PIT, traps (gdt/idt/pic/timer/trap.c).
 *   3. Physical page allocator (kalloc.c).
 *   4. First user process from embedded initcode + scheduler.
 *
 * The kernel runs the entire time in BIOS-default text mode 3 -- the
 * console is the 80x25 character buffer at 0xB8000 driven by
 * kernel/vga_text.c. Graphics applications switch the card into VGA
 * Mode X (320x240x256 unchained) at runtime via direct register
 * programming and switch back to text on exit. There is no kernel
 * graphics framebuffer.
 */

#include "types.h"
#include "x86.h"
#include "printf.h"
#include "gdt.h"
#include "idt.h"
#include "pic.h"
#include "timer.h"
#include "vm.h"
#include "kalloc.h"
#include "proc.h"
#include "console.h"
#include "kbd.h"
#include "klog.h"
#include "buf.h"
#include "fs.h"
#include "file.h"
#include "log.h"
#include "string.h"
#include "bootinfo.h"
#include "vga_mode13.h"

extern void ide_init(void);
extern void binit(void);
extern void fileinit(void);
extern void sb16_init(void);
extern void audioinit(void);
extern int  ne2000_init(void);
extern void net_init(void);
extern void klog_init(void);
extern void hostfs_init(void);
extern void vga_text_clear(void);
extern void vga_text_init_cursor(void);

#define MULTIBOOT1_BOOTLOADER_MAGIC 0x2BADB002

/* Minimal multiboot1 info struct -- only the fields we currently care about. */
struct mb_info_min {
    uint32 flags;
    uint32 mem_lower;
    uint32 mem_upper;
};

static struct boot_info g_bootinfo;

void kernel_main(uint32 mb_magic, uint32 mb_info)
{
    /* Set up the hardware block cursor BEFORE we snapshot the VGA
       state -- the snapshot then captures the cursor shape, so any
       future restore from Mode X also has the cursor ready. */
    vga_text_init_cursor();

    /* Snapshot the BIOS-initialised VGA register state and the
       plane-2 font BEFORE we touch any video hardware (other than
       the cursor shape just above, which we deliberately want
       captured in the snapshot). */
    vga_save_text_state();

    /* Clear the VGA text buffer so any printf from this point on
       appears on a clean screen. Pure memory writes + an outb to
       the CRTC -- no init needed. */
    vga_text_clear();
    klog_init();

    printf("\nyw5os/i386 booting\n");

    /* Loader handoff. Two paths are supported:
     *   (a) multiboot1 (`mb_magic == 0x2BADB002`): translate the
     *       multiboot info struct into our boot_info.
     *   (b) our own disk loader in boot/bootmain.c (`mb_magic ==
     *       BOOTINFO_MAGIC`): mb_info is a phys ptr to a fully-built
     *       boot_info struct in low memory; copy it across.
     * Past this point the rest of the kernel only sees boot_info. */
    g_bootinfo.magic = BOOTINFO_MAGIC;
    int loader_type = 0;
    if (mb_magic == BOOTINFO_MAGIC && mb_info) {
        struct boot_info *src = (struct boot_info *)(mb_info + 0xC0000000u);
        g_bootinfo = *src;
        loader_type = 1;
    } else {
        printf("  unknown loader (magic=0x%x)\n", mb_magic);
    }

    extern uint32 fs_lba_offset;
    extern uint32 ramdisk_pa;
    extern uint32 ramdisk_size;
    fs_lba_offset = g_bootinfo.fs_lba_offset;
    ramdisk_pa    = g_bootinfo.ramdisk_pa;
    ramdisk_size  = g_bootinfo.ramdisk_size;

    printf("  mem: %u KiB + %u KiB\n",
           g_bootinfo.mem_lower_kb, g_bootinfo.mem_upper_kb);

    vm_init();

    /* Figure out how much physical RAM to hand to kinit. Both loader
     * paths populate mem_upper_kb now: multiboot1 reads it from the
     * info struct, the disk-image path probes via int 0x15 AX=E801
     * in boot2.S before switching to protected mode. The 8 MiB
     * fallback only kicks in for unknown loaders or for BIOSes
     * where both AX/BX and CX/DX returned zero. */
    uint32 phys_top;
    if (g_bootinfo.mem_upper_kb > 0) {
        phys_top = (1024 + g_bootinfo.mem_upper_kb) * 1024u;
    } else {
        phys_top = 8u * 1024 * 1024;        /* 8 MiB conservative */
    }

    /* Keep the ramdisk out of the free-page pool -- kinit/kfree
       would overwrite it with junk before fsinit reads it. */
    if (ramdisk_pa && ramdisk_pa < phys_top)
        phys_top = ramdisk_pa;

    /* Sanity check: the kernel image (text+data+BSS) must fit in
       physical RAM below the ramdisk (if any). */
    {
        extern char __end[];
        uint32 kern_phys_end = (uint32)__end - KERNBASE;
        if (kern_phys_end > phys_top) {
            uint32 total_ram = (1024 + g_bootinfo.mem_upper_kb) * 1024u;
            printf("FATAL: %u KiB RAM -- not enough\n", total_ram / 1024);
            if (ramdisk_pa)
                printf("  Floppy boot needs 4 MB minimum (kernel + RAM disk)\n");
            else
                printf("  Need at least %u KiB of RAM\n",
                       (kern_phys_end + 1023) / 1024);
            for (;;) __asm__("hlt");
        }
    }

    /* Bring up the GDT/IDT/PIC before anything that might klog: the
       klog spinlock's release() unconditionally sti()s, so the very
       first klog() call needs the interrupt machinery installed (or
       a spurious IRQ on a NULL IDT vector triple-faults the box). */
    gdt_init();
    idt_init();
    pic_init();

    /* Now safe to klog (IDT installed). Log the boot info we gathered
       earlier with printf. */
    klog("boot", "yw5os/i386 booting");
    if (loader_type == 1)
        klog("boot", "loader=disk (drive 0x%x)", g_bootinfo.boot_drive);
    else if (loader_type == 2)
        klog("boot", "loader=multiboot1");
    else
        klog("boot", "loader=unknown");
    klog("boot", "mem: lower=%u KiB upper=%u KiB",
         g_bootinfo.mem_lower_kb, g_bootinfo.mem_upper_kb);

    kinit(phys_top);

    if (!ramdisk_pa)
        ide_init();
    binit();

    timer_init();

    consoleinit();
    kbd_init();
    sb16_init();
    audioinit();

    if (ne2000_init() == 0)
        net_init();

    hostfs_init();

    fsinit(0);
    initlog(0, &sb);
    fileinit();

    /* Set the wall clock from /etc/epoch as early as possible so
       klog timestamps are meaningful for the remaining boot. */
    {
        struct inode *ep = namei("/etc/epoch");
        if (ep) {
            ilock(ep);
            char ebuf[16] = {0};
            readi(ep, ebuf, 0, 15);
            iunlockput(ep);
            uint32 epoch = 0;
            for (int i = 0; ebuf[i] >= '0' && ebuf[i] <= '9'; i++)
                epoch = epoch * 10 + (ebuf[i] - '0');
            if (epoch > 0)
                setclock(epoch);
        }
    }

    proc_init();
    userinit();

    scheduler();
}
