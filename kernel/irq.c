/*
 * irq.c - BCM2835 interrupt controller driver
 *
 * The BCM2835 has a simple interrupt controller (not a GIC).
 * Base: 0x2000B200
 *
 * Registers:
 *   IRQ_PENDING_BASIC (+0x00) - Basic pending (ARM-specific IRQs)
 *   IRQ_PENDING_1     (+0x04) - GPU IRQs 0-31 pending
 *   IRQ_PENDING_2     (+0x08) - GPU IRQs 32-63 pending
 *   IRQ_ENABLE_1      (+0x10) - Enable GPU IRQs 0-31
 *   IRQ_ENABLE_2      (+0x14) - Enable GPU IRQs 32-63
 *   IRQ_ENABLE_BASIC  (+0x18) - Enable basic IRQs
 *   IRQ_DISABLE_1     (+0x1C) - Disable GPU IRQs 0-31
 *   IRQ_DISABLE_2     (+0x20) - Disable GPU IRQs 32-63
 *   IRQ_DISABLE_BASIC (+0x24) - Disable basic IRQs
 *
 * System Timer channel 1 is GPU IRQ #1 (in IRQ_PENDING_1).
 */

#include "types.h"
#include "irq.h"
#include "timer.h"
#include "usb.h"
#include "uart.h"
#include "printf.h"

extern void consoleintr(int c);

#define PBASE               0x20000000

#define IRQ_PENDING_BASIC   (*(volatile uint32 *)(PBASE + 0x0000B200))
#define IRQ_PENDING_1       (*(volatile uint32 *)(PBASE + 0x0000B204))
#define IRQ_PENDING_2       (*(volatile uint32 *)(PBASE + 0x0000B208))
#define IRQ_ENABLE_1        (*(volatile uint32 *)(PBASE + 0x0000B210))
#define IRQ_ENABLE_2        (*(volatile uint32 *)(PBASE + 0x0000B214))
#define IRQ_ENABLE_BASIC    (*(volatile uint32 *)(PBASE + 0x0000B218))
#define IRQ_DISABLE_1       (*(volatile uint32 *)(PBASE + 0x0000B21C))
#define IRQ_DISABLE_2       (*(volatile uint32 *)(PBASE + 0x0000B220))
#define IRQ_DISABLE_BASIC   (*(volatile uint32 *)(PBASE + 0x0000B224))

/* System Timer match 1 is IRQ #1 in the GPU IRQ bank 1 */
#define IRQ_SYSTIMER1       (1 << 1)
/* AUX (Mini UART, SPI1, SPI2) is IRQ #29 in GPU IRQ bank 1 */
#define IRQ_AUX             (1 << 29)

void irq_init(void)
{
    /* Disable all interrupts first */
    IRQ_DISABLE_1 = 0xFFFFFFFF;
    IRQ_DISABLE_2 = 0xFFFFFFFF;
    IRQ_DISABLE_BASIC = 0xFFFFFFFF;

    /* Enable System Timer channel 1 and AUX (UART) interrupts */
    IRQ_ENABLE_1 = IRQ_SYSTIMER1 | IRQ_AUX;
}

void irq_handler(void)
{
    uint32 pending = IRQ_PENDING_1;

    if (pending & IRQ_SYSTIMER1)
        timer_irq();

    if (pending & IRQ_AUX) {
        /* Drain all available UART RX data */
        int c;
        while ((c = uart_getc_nonblock()) >= 0)
            consoleintr(c);
    }
}
