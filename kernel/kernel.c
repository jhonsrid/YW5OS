/*
 * kernel.c - yw5os kernel entry point
 */

#include "types.h"
#include "uart.h"
#include "printf.h"
#include "arm.h"
#include "irq.h"
#include "timer.h"
#include "kalloc.h"
#include "vm.h"
#include "proc.h"
#include "buf.h"
#include "log.h"
#include "fs.h"
#include "file.h"
#include "fb.h"
#include "usb.h"

/* Defined in vectors.S */
extern void vectors_init(void);

void kernel_main(void)
{
    uart_init();

    printf("yw5os booting...\n");
    printf("  target: Raspberry Pi Zero (BCM2835, ARM1176JZF-S)\n");
    printf("  kernel loaded at: %p\n", (void *)0x8000);
    printf("\n");

    /* Phase 1: Interrupts and timer */
    vectors_init();
    irq_init();
    timer_init();
    enable_irq();

    /* Phase 2: Physical memory */
    kinit();

    /* Phase 3: Virtual memory */
    vm_init();

    /* SD card / block device */
    extern void emmc_init(void);
    emmc_init();

    /* Phase 8: Filesystem */
    binit();
    fileinit();
    fsinit(0);
    initlog(0, &sb);

    /* Framebuffer console */
    fb_init();

    /* USB keyboard (optional — only if -device usb-kbd is present) */
    usb_kbd_init();

    /* USB audio output (optional — only if -device usb-audio is present) */
    usb_audio_init();

    /* Phase 10: Console device + audio device */
    extern void consoleinit(void);
    consoleinit();
    extern void audioinit(void);
    audioinit();
    uart_intr_enable();

    /* Phase 4+: Processes */
    proc_init();
    userinit();

    printf("entering scheduler...\n\n");

    /* Enter scheduler — never returns */
    scheduler();
}
