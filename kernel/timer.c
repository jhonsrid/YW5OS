/*
 * timer.c - i8253/i8254 PIT driver, 100 Hz tick
 *
 * Channel 0, mode 2 (rate generator), reload value chosen so the output
 * fires at TICK_HZ. The PIT input clock is 1.193182 MHz.
 */

#include "types.h"
#include "x86.h"
#include "timer.h"
#include "pic.h"
#include "trap.h"

#define PIT_CH0     0x40
#define PIT_CMD     0x43

#define PIT_HZ      1193182u
#define TICK_HZ     100u

volatile uint32 ticks = 0;
uint32 boot_epoch = 0;

void timer_init(void)
{
    uint32 div = PIT_HZ / TICK_HZ;

    /* Channel 0, lobyte/hibyte, mode 2 (rate generator), binary */
    outb(PIT_CMD, 0x34);
    outb(PIT_CH0, div & 0xFF);
    outb(PIT_CH0, (div >> 8) & 0xFF);

    pic_unmask(IRQ_TIMER);
}

void timer_irq(void)
{
    ticks++;
}

void setclock(uint32 epoch)
{
    boot_epoch = epoch - (ticks / TICK_HZ);
}

uint32 gettime(void)
{
    return boot_epoch + (ticks / TICK_HZ);
}
