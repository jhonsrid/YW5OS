/*
 * pic.c - Intel 8259A Programmable Interrupt Controller
 *
 * Two cascaded 8259s in PC layout. Master at 0x20/0x21, slave at 0xA0/0xA1.
 * We remap them to vectors 0x20..0x2F so they don't collide with CPU
 * exceptions.
 */

#include "types.h"
#include "x86.h"
#include "pic.h"
#include "trap.h"

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

#define ICW1_INIT 0x10
#define ICW1_ICW4 0x01
#define ICW4_8086 0x01
#define PIC_EOI   0x20

/* Tiny delay between PIC writes -- older hardware needs it. */
static inline void io_wait(void) { outb(0x80, 0); }

void pic_init(void)
{
    /* ICW1: start init sequence */
    outb(PIC1_CMD, ICW1_INIT | ICW1_ICW4); io_wait();
    outb(PIC2_CMD, ICW1_INIT | ICW1_ICW4); io_wait();

    /* ICW2: vector offsets */
    outb(PIC1_DATA, IRQ_OFFSET);     io_wait();   /* master -> 0x20 */
    outb(PIC2_DATA, IRQ_OFFSET + 8); io_wait();   /* slave  -> 0x28 */

    /* ICW3: cascade configuration */
    outb(PIC1_DATA, 1 << 2); io_wait();           /* slave on IRQ2 */
    outb(PIC2_DATA, 2);      io_wait();           /* slave id = 2  */

    /* ICW4: 8086 mode */
    outb(PIC1_DATA, ICW4_8086); io_wait();
    outb(PIC2_DATA, ICW4_8086); io_wait();

    /* Mask everything; drivers unmask their own IRQs as they init. */
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);
}

void pic_eoi(uint8 irq)
{
    if (irq >= 8)
        outb(PIC2_CMD, PIC_EOI);
    outb(PIC1_CMD, PIC_EOI);
}

void pic_unmask(uint8 irq)
{
    uint16 port = (irq < 8) ? PIC1_DATA : PIC2_DATA;
    uint8  bit  = (irq < 8) ? irq : (irq - 8);
    uint8  mask = inb(port) & ~(1 << bit);
    outb(port, mask);

    /* If unmasking a slave IRQ, also unmask the cascade line on master. */
    if (irq >= 8) {
        uint8 m = inb(PIC1_DATA) & ~(1 << 2);
        outb(PIC1_DATA, m);
    }
}

void pic_mask(uint8 irq)
{
    uint16 port = (irq < 8) ? PIC1_DATA : PIC2_DATA;
    uint8  bit  = (irq < 8) ? irq : (irq - 8);
    uint8  mask = inb(port) | (1 << bit);
    outb(port, mask);
}
