#ifndef _YW5OS_STDIO_H
#define _YW5OS_STDIO_H

#include <stddef.h>
#include <stdarg.h>

/* ulib.h's FILE layout (copy, do not #include ulib.h — macro clashes). */
#define STDIO_BUFSIZ 512
#define FOPEN_MAX    16
#define EOF          (-1)

typedef struct _FILE {
    int  fd;
    int  flags;
    char *buf;
    int  bufsiz;
    int  rpos;
    int  rend;
    int  wpos;
} FILE;

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

FILE *fopen(const char *path, const char *mode);
FILE *freopen(const char *path, const char *mode, FILE *f);
int   fclose(FILE *f);
int   fflush(FILE *f);
int   fread(void *ptr, int size, int nmemb, FILE *f);
int   fwrite(const void *ptr, int size, int nmemb, FILE *f);
int   fgetc(FILE *f);
int   fputc(int c, FILE *f);
int   getc(FILE *f);
int   putc(int c, FILE *f);
char *fgets(char *s, int size, FILE *f);
int   fputs(const char *s, FILE *f);
int   puts(const char *s);
int   ungetc(int c, FILE *f);
int   fseek(FILE *f, int offset, int whence);
int   ftell(FILE *f);
int   feof(FILE *f);
int   ferror(FILE *f);
void  clearerr(FILE *f);
FILE *fdopen(int fd, const char *mode);
int   fileno(FILE *f);
int   setvbuf(FILE *f, char *buf, int mode, size_t size);
int   remove(const char *path);
int   rename(const char *oldpath, const char *newpath);
FILE *tmpfile(void);
char *tmpnam(char *s);

int   printf(const char *fmt, ...) __attribute__((format(printf,1,2)));
int   sprintf(char *buf, const char *fmt, ...);
int   snprintf(char *buf, int size, const char *fmt, ...);
int   fprintf(FILE *f, const char *fmt, ...);
int   vsnprintf(char *buf, int size, const char *fmt, va_list ap);
int   vfprintf(FILE *f, const char *fmt, va_list ap);
int   sscanf(const char *str, const char *fmt, ...);

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define _IONBF 0
#define _IOLBF 1
#define _IOFBF 2

#define BUFSIZ STDIO_BUFSIZ
#define L_tmpnam 32
#define FILENAME_MAX 127

#endif
