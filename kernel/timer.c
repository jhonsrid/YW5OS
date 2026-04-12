/*
 * timer.c - i8253/i8254 PIT driver
 *
 * Channel 0, mode 2 (rate generator), reload value chosen so the output
 * fires at TICK_HZ. The PIT input clock is 1.193182 MHz.
 *
 * TICK_HZ = 1000 gives a 1 ms tick, which is the resolution of usleep's
 * yield-loop and frame pacing in user space. The PIT divisor lands at
 * 1193 (actual 1000.151 Hz, 0.015 % fast -- irrelevant for our uses).
 */

#include "types.h"
#include "x86.h"
#include "timer.h"
#include "pic.h"
#include "trap.h"

#define PIT_CH0     0x40
#define PIT_CMD     0x43

#define PIT_HZ      1193182u
#define TICK_HZ     1000u
#define US_PER_TICK (1000000u / TICK_HZ)    /* 1000 us */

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

/*
 * uptime_us - Microsecond-precision uptime since boot.
 *
 * Combines the `ticks` counter (TICK_HZ Hz) with the live PIT channel-0
 * counter, which decrements from reload = PIT_HZ/TICK_HZ at 1.193182
 * MHz between IRQs. Resolution: ~1 µs. The uint32 return wraps at
 * ~71 minutes regardless of TICK_HZ.
 *
 * Monotonicity caveat: under QEMU TCG, the emulated PIT counter is
 * computed lazily from vm-clock, but the corresponding timer IRQ is
 * dispatched by a separate event scheduler. There's a small window
 * where the latched counter has already wrapped (elapsed≈0) while
 * `ticks` hasn't yet been bumped -- uptime_us would otherwise jump
 * backwards by one tick period.
 *
 * Robust fix: cache the last value returned and clamp the new
 * computation to be ≥ the cached value.
 */
uint32 uptime_us(void)
{
    static uint32 last_us = 0;

    uint32 eflags;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(eflags));

    outb(PIT_CMD, 0x00);                /* latch ch0 */
    uint8 lo = inb(PIT_CH0);
    uint8 hi = inb(PIT_CH0);
    uint32 cnt = ((uint32)hi << 8) | lo;
    uint32 t   = ticks;

    const uint32 reload = PIT_HZ / TICK_HZ;
    uint32 elapsed = (cnt > reload) ? 0 : (reload - cnt);
    uint32 us_in_period = (elapsed * US_PER_TICK) / reload;
    uint32 total = t * US_PER_TICK + us_in_period;

    /* Clamp to monotonic. */
    if ((int32)(total - last_us) < 0)
        total = last_us;
    else
        last_us = total;

    if (eflags & 0x200)
        __asm__ volatile("sti");

    return total;
}
