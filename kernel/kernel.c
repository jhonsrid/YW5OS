/*
 * kernel.c - yw5os i386 kernel entry point
 *
 *   1. Multiboot bootstrap, paging, higher half (boot.S + vm_init).
 *   2. UART, GDT, IDT, PIC, PIT, traps (gdt/idt/pic/timer/trap.c).
 *   3. Physical page allocator (kalloc.c).
 *   4. First user process from embedded initcode + scheduler.
 *
 * The kernel runs the entire time in BIOS-default text mode 3 — the
 * console is the 80x25 character buffer at 0xB8000 driven by
 * kernel/vga_text.c. Graphics applications switch the card into VGA
 * Mode X (320x240x256 unchained) at runtime via direct register
 * programming and switch back to text on exit. There is no kernel
 * graphics framebuffer.
 */

#include "types.h"
#include "x86.h"
#include "uart.h"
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
extern void vga_text_clear(void);
extern void vga_text_disable_hw_cursor(void);

#define MULTIBOOT1_BOOTLOADER_MAGIC 0x2BADB002

/* Minimal multiboot1 info struct — only the fields we currently care about. */
struct mb_info_min {
    uint32 flags;
    uint32 mem_lower;
    uint32 mem_upper;
};

static struct boot_info g_bootinfo;

void kernel_main(uint32 mb_magic, uint32 mb_info)
{
    /* Disable the hardware text cursor BEFORE we snapshot the VGA
       state — the snapshot then captures CR0A with the cursor-
       disable bit set, so any future restore from Mode X also
       leaves the hardware cursor off. We draw a software block
       cursor in vga_text.c by inverting the attribute byte at the
       current cell, which (unlike the hardware cursor) doesn't
       blink. */
    vga_text_disable_hw_cursor();

    /* Snapshot the BIOS-initialised VGA register state and the
       plane-2 font BEFORE we touch any video hardware (other than
       the cursor shape just above, which we deliberately want
       captured in the snapshot). */
    vga_save_text_state();

    /* Clear the VGA text buffer so any printf from this point on
       appears on a clean screen. Pure memory writes + an outb to
       the CRTC — no init needed. */
    vga_text_clear();
    uart_init();

    printf("\nyw5os/i386 booting\n");
    printf("  loader magic    = 0x%x\n", mb_magic);
    printf("  loader info ptr = 0x%x\n", mb_info);

    /* Loader handoff. Two paths are supported:
     *   (a) multiboot1 (`mb_magic == 0x2BADB002`): translate the
     *       multiboot info struct into our boot_info.
     *   (b) our own disk loader in boot/bootmain.c (`mb_magic ==
     *       BOOTINFO_MAGIC`): mb_info is a phys ptr to a fully-built
     *       boot_info struct in low memory; copy it across.
     * Past this point the rest of the kernel only sees boot_info. */
    g_bootinfo.magic = BOOTINFO_MAGIC;
    if (mb_magic == BOOTINFO_MAGIC && mb_info) {
        struct boot_info *src = (struct boot_info *)(mb_info + 0xC0000000u);
        g_bootinfo = *src;
        printf("  loader  = yw5 disk bootloader (drive 0x%x)\n",
               g_bootinfo.boot_drive);
    } else if (mb_magic == MULTIBOOT1_BOOTLOADER_MAGIC && mb_info) {
        struct mb_info_min *mbi = (struct mb_info_min *)(mb_info + 0xC0000000u);
        if (mbi->flags & 0x1) {
            g_bootinfo.mem_lower_kb = mbi->mem_lower;
            g_bootinfo.mem_upper_kb = mbi->mem_upper;
        }
        printf("  loader  = multiboot1\n");
    } else {
        printf("  loader  = unknown (magic=0x%x)\n", mb_magic);
    }
    printf("  bootinfo: mem_lower=%u KiB mem_upper=%u KiB\n",
           g_bootinfo.mem_lower_kb, g_bootinfo.mem_upper_kb);

    printf("vm_init...\n");
    vm_init();

    /* Figure out how much physical RAM to hand to kinit. The
     * disk-image path doesn't probe memory yet (no int 15h E820 in
     * stage2) so falls back to a conservative 8 MiB cap. The
     * multiboot path uses the value reported in the multiboot info
     * struct directly. */
    uint32 phys_top;
    if (g_bootinfo.mem_upper_kb > 0) {
        phys_top = (1024 + g_bootinfo.mem_upper_kb) * 1024u;
    } else {
        phys_top = 8u * 1024 * 1024;        /* 8 MiB conservative */
    }
    printf("kinit (phys_top=0x%x)...\n", phys_top);
    kinit(phys_top);

    printf("ide_init...\n");
    ide_init();
    binit();

    printf("gdt_init...\n");
    gdt_init();

    printf("idt_init...\n");
    idt_init();

    printf("pic_init...\n");
    pic_init();

    printf("timer_init (1000 Hz)...\n");
    timer_init();

    printf("consoleinit / kbd_init / uart RX irq...\n");
    consoleinit();
    kbd_init();
    uart_intr_enable();
    pic_unmask(4);                       /* IRQ4 = COM1 */
    uart_drain();                        /* swallow anything already buffered */

    printf("sb16_init...\n");
    sb16_init();
    audioinit();

    printf("fsinit...\n");
    fsinit(0);
    initlog(0, &sb);
    fileinit();

    printf("proc_init + userinit...\n");
    proc_init();
    userinit();

    printf("entering scheduler\n");
    scheduler();
}
