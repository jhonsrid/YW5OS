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

extern void ide_init(void);
extern void binit(void);
extern void fileinit(void);
extern void sb16_init(void);
extern void audioinit(void);

#define MULTIBOOT1_BOOTLOADER_MAGIC 0x2BADB002

void kernel_main(uint32 mb_magic, uint32 mb_info)
{
    uart_init();

    printf("\nyw5os/i386 (steps 1-4) booting\n");
    printf("  multiboot magic = 0x%x %s\n",
           mb_magic,
           mb_magic == MULTIBOOT1_BOOTLOADER_MAGIC ? "(ok)" : "(BAD)");
    printf("  multiboot info  = 0x%x\n", mb_info);

    printf("vm_init...\n");
    vm_init();

    printf("kinit...\n");
    kinit();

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

    printf("sb16_init...\n");
    sb16_init();
    audioinit();

    printf("bga_init...\n");
    fb_init_from_mbi(mb_info);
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
