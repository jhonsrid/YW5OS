/*
 * kernel.c - yw5os i386 kernel entry point (steps 1-4)
 *
 *   1. Multiboot bootstrap, paging, higher half (boot.S + vm_init).
 *   2. UART, GDT, IDT, PIC, PIT, traps (gdt/idt/pic/timer/trap.c).
 *   3. Physical page allocator (kalloc.c).
 *   4. First user process from embedded initcode + scheduler.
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
#include "bga.h"
#include "bootinfo.h"

extern void ide_init(void);
extern void binit(void);
extern void fileinit(void);
extern void sb16_init(void);
extern void audioinit(void);
extern void vga_text_clear(void);

#define MULTIBOOT1_BOOTLOADER_MAGIC 0x2BADB002

/* Minimal multiboot1 info struct — only the fields we currently care about. */
struct mb_info_min {
    uint32 flags;
    uint32 mem_lower;
    uint32 mem_upper;
    /* …more fields exist but we don't read them here. The framebuffer
       fields aren't honoured by QEMU's multiboot loader anyway, which is
       why fb_phys is left zero — bga.c falls through to BGA probing. */
};

static struct boot_info g_bootinfo;

void kernel_main(uint32 mb_magic, uint32 mb_info)
{
    /* Clear the VGA text buffer first so any printf from this point
       on appears on a clean screen on 86Box (and QEMU too). This is
       pure memory writes + an outb to the CRTC — no init needed. */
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
    /* fb_phys may still be 0 → bga.c falls through to its BGA probe. */
    printf("  bootinfo: mem_lower=%u KiB mem_upper=%u KiB fb_phys=0x%x\n",
           g_bootinfo.mem_lower_kb, g_bootinfo.mem_upper_kb,
           g_bootinfo.fb_phys);

    printf("vm_init...\n");
    vm_init();

    /* Figure out how much physical RAM to hand to kinit.
     *
     * We don't yet probe memory via int 15h E820h in stage2, so the
     * disk-image path leaves g_bootinfo.mem_upper_kb at 0. Fall back
     * to a very conservative 8 MiB cap in that case — enough to boot
     * and run the shell on an 86Box Socket 7 machine configured for
     * 16 MiB (accounting for the kernel image, the 2.4 MiB shadow
     * buffer, and user processes) without any chance of handing out
     * pages that don't physically exist. The multiboot path reports
     * real mem_upper in KiB from the multiboot info struct and uses
     * that directly. */
    uint32 phys_top;
    if (g_bootinfo.mem_upper_kb > 0) {
        /* mem_upper_kb is memory above 1 MiB in KiB; add the 1 MiB
           back to get a physical-address cap. */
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

    printf("timer_init (100 Hz)...\n");
    timer_init();

    printf("consoleinit / kbd_init / uart RX irq...\n");
    consoleinit();
    kbd_init();
    uart_intr_enable();
    pic_unmask(4);                       /* IRQ4 = COM1 */
    uart_drain();                        /* swallow anything already buffered */

    /* sb16_init works fine on QEMU's SB16 emulation but triggers a
       runaway IRQ 5 storm on 86Box — the 16-bit IRQ ack at port
       0x22F doesn't clear the condition and the handler re-fires
       immediately. Until that's diagnosed, only init sb16 on the
       multiboot (QEMU) boot path. */
    if (mb_magic == MULTIBOOT1_BOOTLOADER_MAGIC) {
        printf("sb16_init...\n");
        sb16_init();
        audioinit();
    } else {
        printf("sb16_init... (skipped on disk-image path; 86Box IRQ 5 storm)\n");
    }

    printf("bga_init...\n");
    fb_init_from_bootinfo(&g_bootinfo);
    fb_console_init();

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
