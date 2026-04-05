#pragma once

#include "types.h"

/* Disable IRQs, return previous CPSR */
static inline uint32 disable_irq(void)
{
    uint32 cpsr;
    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
    __asm__ volatile("cpsid i");
    return cpsr;
}

/* Restore CPSR (re-enable IRQs if they were enabled) */
static inline void restore_irq(uint32 cpsr)
{
    __asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr));
}

/* Enable IRQs */
static inline void enable_irq(void)
{
    __asm__ volatile("cpsie i");
}
