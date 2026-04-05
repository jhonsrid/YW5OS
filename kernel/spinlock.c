/*
 * spinlock.c - Spinlock implementation for single-core ARM
 *
 * On the single-core RPi Zero, "spinlocks" simply disable/enable interrupts.
 * This prevents preemption while the lock is held.
 */

#include "types.h"
#include "spinlock.h"
#include "arm.h"
#include "printf.h"

void spinlock_init(struct spinlock *lk, const char *name)
{
    lk->locked = 0;
    lk->name = name;
}

void acquire(struct spinlock *lk)
{
    disable_irq();
    if (lk->locked)
        panic("acquire: %s already locked", lk->name);
    lk->locked = 1;
}

void release(struct spinlock *lk)
{
    if (!lk->locked)
        panic("release: %s not locked", lk->name);
    lk->locked = 0;
    enable_irq();
}

int holding(struct spinlock *lk)
{
    return lk->locked;
}
