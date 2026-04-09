#pragma once

#include "types.h"

typedef __builtin_va_list __va_list_kern;

void printf(const char *fmt, ...);
void panic(const char *fmt, ...) __attribute__((noreturn));
int  vsnprintf_k(char *out, int max, const char *fmt, __va_list_kern ap);
