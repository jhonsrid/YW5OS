#ifndef _YW5OS_STRING_H
#define _YW5OS_STRING_H

#include <stddef.h>

/* Matches ulib.h — yw5os uses int-sized lengths. Lua passes size_t but on
 * i386 size_t == unsigned int so the ABI is compatible. */
int   strcmp(const char *a, const char *b);
int   strncmp(const char *a, const char *b, int n);
int   strlen(const char *s);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strcpy(char *dst, const char *src);
char *strncpy(char *dst, const char *src, int n);
char *strcat(char *dst, const char *src);
char *strstr(const char *h, const char *n);
char *strdup(const char *s);
char *strtok(char *s, const char *d);
int   memcmp(const void *a, const void *b, int n);
void *memset(void *dst, int c, int n);
void *memcpy(void *dst, const void *src, int n);
void *memmove(void *dst, const void *src, int n);
int   strspn(const char *s, const char *accept);
int   strcspn(const char *s, const char *reject);
char *strpbrk(const char *s, const char *accept);
char *strerror(int errnum);

/* Lua uses these; provide minimal shims in lua_syshims.c. */
void *memchr(const void *s, int c, size_t n);
char *strncat(char *dst, const char *src, size_t n);

#endif
