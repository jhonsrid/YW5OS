/*
 * uart.c - BCM2835 Mini UART (UART1) driver
 *
 * The Mini UART is part of the AUX peripheral block.
 * Base address: 0x20000000 (peripheral base for BCM2835)
 * AUX registers: 0x20215000
 * GPIO registers: 0x20200000
 */

#include "types.h"
#include "uart.h"

#define PBASE       0x20000000

/* GPIO registers */
#define GPFSEL1     (*(volatile uint32 *)(PBASE + 0x00200004))
#define GPPUD       (*(volatile uint32 *)(PBASE + 0x00200094))
#define GPPUDCLK0   (*(volatile uint32 *)(PBASE + 0x00200098))

/* AUX / Mini UART registers */
#define AUX_ENABLES     (*(volatile uint32 *)(PBASE + 0x00215004))
#define AUX_MU_IO_REG   (*(volatile uint32 *)(PBASE + 0x00215040))
#define AUX_MU_IER_REG  (*(volatile uint32 *)(PBASE + 0x00215044))
#define AUX_MU_IIR_REG  (*(volatile uint32 *)(PBASE + 0x00215048))
#define AUX_MU_LCR_REG  (*(volatile uint32 *)(PBASE + 0x0021504C))
#define AUX_MU_MCR_REG  (*(volatile uint32 *)(PBASE + 0x00215050))
#define AUX_MU_LSR_REG  (*(volatile uint32 *)(PBASE + 0x00215054))
#define AUX_MU_CNTL_REG (*(volatile uint32 *)(PBASE + 0x00215060))
#define AUX_MU_BAUD_REG (*(volatile uint32 *)(PBASE + 0x00215068))

static void delay(uint32 count)
{
    volatile uint32 i;
    for (i = 0; i < count; i++)
        ;
}

void uart_init(void)
{
    /* Enable Mini UART */
    AUX_ENABLES = 1;

    /* Disable TX/RX during configuration */
    AUX_MU_CNTL_REG = 0;

    /* Disable interrupts */
    AUX_MU_IER_REG = 0;

    /* 8-bit mode */
    AUX_MU_LCR_REG = 3;

    /* RTS line high */
    AUX_MU_MCR_REG = 0;

    /*
     * Set baud rate to 115200
     * baudrate = system_clock_freq / (8 * (baud_reg + 1))
     * 250000000 / (8 * 271) = ~115313 ≈ 115200
     */
    AUX_MU_BAUD_REG = 270;

    /* Clear FIFOs */
    AUX_MU_IIR_REG = 0x06;

    /*
     * Set GPIO pins 14 and 15 to ALT5 (Mini UART)
     * GPFSEL1 controls pins 10-19
     * Pin 14: bits [14:12] = ALT5 (010)
     * Pin 15: bits [17:15] = ALT5 (010)
     */
    uint32 sel = GPFSEL1;
    sel &= ~(7 << 12);  /* Clear pin 14 */
    sel |=  (2 << 12);   /* ALT5 */
    sel &= ~(7 << 15);  /* Clear pin 15 */
    sel |=  (2 << 15);   /* ALT5 */
    GPFSEL1 = sel;

    /* Disable pull-up/down on pins 14, 15 */
    GPPUD = 0;
    delay(150);
    GPPUDCLK0 = (1 << 14) | (1 << 15);
    delay(150);
    GPPUDCLK0 = 0;

    /* Enable TX and RX */
    AUX_MU_CNTL_REG = 3;
}

void uart_intr_enable(void)
{
    /* Enable receive interrupt (bit 0 of IER) */
    AUX_MU_IER_REG = 1;
}

/* Hook for framebuffer mirror — set by fb_init */
void (*uart_putc_hook)(int c);

void uart_putc(char c)
{
    /* Wait until transmitter is empty */
    while (!(AUX_MU_LSR_REG & 0x20))
        ;
    AUX_MU_IO_REG = (uint32)c;

    /* Mirror to framebuffer if initialized */
    if (uart_putc_hook)
        uart_putc_hook(c);
}

void uart_puts(const char *s)
{
    while (*s) {
        if (*s == '\n')
            uart_putc('\r');
        uart_putc(*s++);
    }
}

char uart_getc(void)
{
    /* Wait until data is ready */
    while (!(AUX_MU_LSR_REG & 0x01))
        ;
    return (char)(AUX_MU_IO_REG & 0xFF);
}

int uart_getc_nonblock(void)
{
    if (!(AUX_MU_LSR_REG & 0x01))
        return -1;
    return (int)(AUX_MU_IO_REG & 0xFF);
}
