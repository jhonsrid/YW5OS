#pragma once

void printf(const char *fmt, ...);
void panic(const char *fmt, ...) __attribute__((noreturn));
