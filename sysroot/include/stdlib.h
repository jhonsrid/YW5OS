#ifndef _STDLIB_H
#define _STDLIB_H

#include <stddef.h>

void  *malloc(size_t size);
void  *calloc(size_t nmemb, size_t size);
void  *realloc(void *ptr, size_t size);
void   free(void *ptr);
void   exit(int status) __attribute__((noreturn));
void   abort(void) __attribute__((noreturn));
int    atoi(const char *s);
long   strtol(const char *s, char **endp, int base);
unsigned long strtoul(const char *s, char **endp, int base);
void   qsort(void *base, size_t nmemb, size_t size, int (*cmp)(const void *, const void *));
int    abs(int n);
char  *getenv(const char *name);
int    setenv(const char *name, const char *value, int overwrite);

long long strtoll(const char *s, char **endp, int base);
unsigned long long strtoull(const char *s, char **endp, int base);

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

#endif
