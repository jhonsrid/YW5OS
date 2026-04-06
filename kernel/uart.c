/*
 * uart.c - 16550 UART driver (COM1 at 0x3F8)
 *
 * Polled output and input. IRQ-driven input is wired up later when the
 * console driver lands.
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

#define LSR_DATA_READY  0x01
#define LSR_THR_EMPTY   0x20

void uart_init(void)
{
    outb(UART_IER, 0x00);          /* disable all interrupts            */
    outb(UART_LCR, 0x80);          /* enable DLAB                       */
    outb(UART_DATA, 0x01);         /* divisor low  (115200 baud)        */
    outb(UART_IER, 0x00);          /* divisor high                      */
    outb(UART_LCR, 0x03);          /* 8N1, DLAB off                     */
    outb(UART_FCR, 0x01);          /* FIFO enable, no clear, 1-byte trig */
    outb(UART_MCR, 0x0B);          /* DTR/RTS/OUT2 (OUT2 gates IRQ4)    */
}

void uart_intr_enable(void)
{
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
    extern void console_intr(int c);
    int c;
    while ((c = uart_getc_nonblock()) >= 0)
        console_intr(c);
}

void uart_putc(char c)
{
    while ((inb(UART_LSR) & LSR_THR_EMPTY) == 0)
        ;
    outb(UART_DATA, (uint8)c);
}

void uart_puts(const char *s)
{
    for (; *s; s++) {
        if (*s == '\n')
            uart_putc('\r');
        uart_putc(*s);
    }
}

char uart_getc(void)
{
    while ((inb(UART_LSR) & LSR_DATA_READY) == 0)
        ;
    return (char)inb(UART_DATA);
}

int uart_getc_nonblock(void)
{
    if ((inb(UART_LSR) & LSR_DATA_READY) == 0)
        return -1;
    return (int)(uint8)inb(UART_DATA);
}
