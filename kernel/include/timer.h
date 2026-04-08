#pragma once

#include "types.h"

void timer_init(void);
void timer_irq(void);
uint32 uptime_us(void);

extern volatile uint32 ticks;

/* Wall clock: boot_epoch + ticks/TICK_HZ = current Unix timestamp */
extern uint32 boot_epoch;
void     setclock(uint32 epoch);
uint32   gettime(void);   /* Returns current Unix timestamp */
