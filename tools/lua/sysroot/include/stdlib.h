#ifndef _YW5OS_STDLIB_H
#define _YW5OS_STDLIB_H

#include <stddef.h>

/* --- memory --- */
void *malloc(unsigned int n);
void *calloc(unsigned int n, unsigned int s);
void *realloc(void *p, unsigned int s);
void  free(void *p);

/* --- process --- */
void  exit(int status) __attribute__((noreturn));
void  abort(void) __attribute__((noreturn));
char *getenv(const char *name);
int   setenv(const char *name, const char *value);
int   system(const char *cmd);           /* lua_syshims.c — returns -1 */
void *bsearch(const void *key, const void *base, int nmemb, int size,
              int (*cmp)(const void *, const void *));
void  qsort(void *base, int nmemb, int size,
            int (*cmp)(const void *, const void *));

/* --- conversion --- */
int           atoi(const char *s);
long          strtol(const char *s, char **endp, int base);
unsigned long strtoul(const char *s, char **endp, int base);
double        strtod(const char *s, char **endp);  /* shim: parses decimals */
float         strtof(const char *s, char **endp);
int           abs(int n);

/* --- random --- */
int   rand(void);
void  srand(unsigned int seed);
#define RAND_MAX 0x7fffffff

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

#endif
