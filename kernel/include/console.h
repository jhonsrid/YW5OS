#pragma once

#include "types.h"

void console_intr(int c);
int  console_readraw(void);
int  consoleread(int user, char *dst, int n);
int  consolewrite(int user, char *src, int n);
void consoleinit(void);
