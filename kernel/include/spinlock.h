#pragma once

#include "types.h"

/*
 * Spinlock -- on this single-core kernel, just disables/enables
 * interrupts. No actual spinning needed (no other core to spin
 * against).
 */
struct spinlock {
    int locked;
    const char *name;
};

void spinlock_init(struct spinlock *lk, const char *name);
void acquire(struct spinlock *lk);
void release(struct spinlock *lk);
int  holding(struct spinlock *lk);
