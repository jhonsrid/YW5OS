#pragma once

#include "types.h"

void console_intr(int c);
void console_intr_release(const char *seq);  /* emit 0xFE,seq... if rawmode */
int  console_readraw(void);
int  console_readraw_nb(void);
void console_set_fg(int pid);
int  consoleread(int user, char *dst, int n);
int  consolewrite(int user, char *src, int n);
void consoleinit(void);
