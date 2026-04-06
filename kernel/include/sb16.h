#pragma once

#include "types.h"

void sb16_init(void);
void sb16_intr(void);

/* Registered as devsw[DEV_AUDIO] by audioinit(). */
int  audiowrite(int user, char *src, int n);
int  audioread(int user, char *dst, int n);
void audioinit(void);
