/*
 * uart.c - 16550 UART driver (COM1 at 0x3F8)
 *
 * Polled output and IRQ-driven input. The whole driver is gated on
 * a presence probe done at init time: if there's no real UART at
 * 0x3F8 (e.g. 86Box with COM1 disabled), the ISA bus pull-ups return
 * 0xFF for every read, which makes LSR look like "RX byte ready"
 * forever — uart_drain would then sit in a 0xFF read loop and the
 * boot would hang. The probe writes/reads the scratch register at
 * offset 7 and remembers the result.
 */

#include "types.h"
#include "x86.h"
#include "uart.h"

#define COM1        0x3F8
#define UART_DATA   (COM1 + 0)
#define UART_IER    (COM1 + 1)
#define UART_FCR    (COM1 + 2)
#define UART_LCR    (COM1 + 3)
#define UART_MCR    (COM1 + 4)
#define UART_LSR    (COM1 + 5)
#define UART_SCR    (COM1 + 7)

#define LSR_DATA_READY  0x01
#define LSR_THR_EMPTY   0x20

static int uart_present;

void uart_init(void)
{
    /* Probe for the 16550 by writing two complementary patterns to
       the scratch register and reading them back. A real UART
       latches them; a missing port returns 0xFF (or some other
       fixed value) regardless. If either round-trip fails the rest
       of the driver goes silent for the boot. */
    outb(UART_SCR, 0xA5);
    if (inb(UART_SCR) != 0xA5) {
        uart_present = 0;
        return;
    }
    outb(UART_SCR, 0x5A);
    if (inb(UART_SCR) != 0x5A) {
        uart_present = 0;
        return;
    }
    uart_present = 1;

    outb(UART_IER, 0x00);          /* disable all interrupts            */
    outb(UART_LCR, 0x80);          /* enable DLAB                       */
    outb(UART_DATA, 0x01);         /* divisor low  (115200 baud)        */
    outb(UART_IER, 0x00);          /* divisor high                      */
    outb(UART_LCR, 0x03);          /* 8N1, DLAB off                     */
    outb(UART_FCR, 0x01);          /* FIFO enable, no clear, 1-byte trig */
    outb(UART_MCR, 0x0B);          /* DTR/RTS/OUT2 (OUT2 gates IRQ4)    */
}

int uart_is_present(void)
{
    return uart_present;
}

void uart_intr_enable(void)
{
    if (!uart_present)
        return;
    /* Enable received-data-available interrupt. */
    outb(UART_IER, 0x01);
}

/*
 * uart_drain - Pull any bytes already sitting in the RX FIFO out and
 * push them through the console layer. Useful at boot to catch input
 * that arrived before the IRQ was unmasked.
 */
void uart_drain(void)
{
    if (!uart_present)
        return;
    extern void console_intr(int c);
    int c;
    while ((c = uart_getc_nonblock()) >= 0)
        console_intr(c);
}

void uart_putc(char c)
{
    if (!uart_present)
        return;
    while ((inb(UART_LSR) & LSR_THR_EMPTY) == 0)
        ;
    outb(UART_DATA, (uint8)c);
}

void uart_puts(const char *s)
{
    if (!uart_present)
        return;
    for (; *s; s++) {
        if (*s == '\n')
            uart_putc('\r');
        uart_putc(*s);
    }
}

char uart_getc(void)
{
    if (!uart_present)
        return 0;
    while ((inb(UART_LSR) & LSR_DATA_READY) == 0)
        ;
    return (char)inb(UART_DATA);
}

int uart_getc_nonblock(void)
{
    if (!uart_present)
        return -1;
    if ((inb(UART_LSR) & LSR_DATA_READY) == 0)
        return -1;
    return (int)(uint8)inb(UART_DATA);
}
