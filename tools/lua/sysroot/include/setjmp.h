#ifndef _YW5OS_SETJMP_H
#define _YW5OS_SETJMP_H

/* ulib.h: typedef uint32 jmp_buf[16]; */
typedef unsigned int jmp_buf[16];

int  setjmp(jmp_buf env);
void longjmp(jmp_buf env, int val) __attribute__((noreturn));

#endif
