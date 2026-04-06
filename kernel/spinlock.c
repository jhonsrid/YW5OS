/*
 * spinlock.c - Spinlock for UP i386
 *
 * Single CPU, no SMP. acquire/release just disable/enable IRQs.
 */

#include "types.h"
#include "spinlock.h"
#include "x86.h"
#include "printf.h"

void spinlock_init(struct spinlock *lk, const char *name)
{
    lk->locked = 0;
    lk->name = name;
}

void acquire(struct spinlock *lk)
{
    cli();
    if (lk->locked)
        panic("acquire: %s already locked", lk->name);
    lk->locked = 1;
}

void release(struct spinlock *lk)
{
    if (!lk->locked)
        panic("release: %s not locked", lk->name);
    lk->locked = 0;
    sti();
}

int holding(struct spinlock *lk)
{
    return lk->locked;
}
