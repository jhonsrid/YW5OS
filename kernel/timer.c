/*
 * timer.c - BCM2835 System Timer driver
 *
 * The BCM2835 has a free-running 1MHz counter and 4 compare registers.
 * GPU uses channels 0 and 2; we use channel 1 for the OS tick.
 *
 * Registers at 0x20003000:
 *   CS  (+0x00) - Control/Status (write 1 to bit to clear match)
 *   CLO (+0x04) - Counter lower 32 bits
 *   CHI (+0x08) - Counter upper 32 bits
 *   C0-C3 (+0x0C, +0x10, +0x14, +0x18) - Compare registers
 */

#include "types.h"
#include "timer.h"
#include "usb.h"
#include "printf.h"

#define PBASE           0x20000000

#define TIMER_CS        (*(volatile uint32 *)(PBASE + 0x00003000))
#define TIMER_CLO       (*(volatile uint32 *)(PBASE + 0x00003004))
#define TIMER_CHI       (*(volatile uint32 *)(PBASE + 0x00003008))
#define TIMER_C0        (*(volatile uint32 *)(PBASE + 0x0000300C))
#define TIMER_C1        (*(volatile uint32 *)(PBASE + 0x00003010))
#define TIMER_C2        (*(volatile uint32 *)(PBASE + 0x00003014))
#define TIMER_C3        (*(volatile uint32 *)(PBASE + 0x00003018))

/* 10ms interval at 1MHz = 10000 ticks */
#define TICK_INTERVAL   10000

volatile uint32 ticks;
uint32 boot_epoch;  /* Unix timestamp at boot (set by userspace via SYS_setclock) */

void setclock(uint32 epoch)
{
    /* Set the epoch, adjusting for time already elapsed since boot */
    boot_epoch = epoch - ticks / 100;
}

uint32 gettime(void)
{
    return boot_epoch + ticks / 100;
}

void timer_init(void)
{
    ticks = 0;
    /* Set compare register 1 to current time + interval */
    TIMER_C1 = TIMER_CLO + TICK_INTERVAL;
    /* Clear any pending match on channel 1 */
    TIMER_CS = (1 << 1);
}

void timer_irq(void)
{
    /* Acknowledge: clear match flag for channel 1 */
    TIMER_CS = (1 << 1);
    /* Schedule next tick */
    TIMER_C1 = TIMER_CLO + TICK_INTERVAL;
    ticks++;

    /* Poll USB keyboard every tick (10ms) */
    usb_kbd_poll();

    /* Drain audio ring buffer to USB */
    audio_timer_irq();
}
