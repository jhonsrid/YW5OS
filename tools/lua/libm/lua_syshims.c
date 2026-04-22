/*
 * System shims that close the gap between what Lua 5.5 expects from
 * standard C and what yw5os's ulib provides. Uses the sysroot headers
 * (not ulib.h) to match Lua's view of the world.
 */

#include <stddef.h>
#include <stdarg.h>

/* ulib-internal helpers we need but don't want to re-prototype. */
extern int   write(int fd, const void *buf, int n);
extern int   unlink(const char *path);
extern int   kill(int pid, int sig);
extern int   getpid(void);
extern unsigned int gettime(void);
extern int   uptime(void);
extern int   vsnprintf(char *buf, int size, const char *fmt, va_list ap);
extern int   vfprintf_u(void *f, const char *fmt, va_list ap)
              __asm__("vfprintf");

/* -------- string.h shims -------- */

void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned char target = (unsigned char)c;
    for (size_t i = 0; i < n; i++) if (p[i] == target) return (void *)(p + i);
    return (void *)0;
}

int strcoll(const char *a, const char *b)
{
    extern int strcmp(const char *, const char *);
    return strcmp(a, b);
}

char *strncat(char *dst, const char *src, size_t n)
{
    extern int strlen_u(const char *) __asm__("strlen");
    char *d = dst + strlen_u(dst);
    size_t i;
    for (i = 0; i < n && src[i]; i++) d[i] = src[i];
    d[i] = 0;
    return dst;
}

/* -------- stdlib.h shims -------- */

static unsigned long _rng_state = 1;

int rand(void)
{
    _rng_state = _rng_state * 1103515245ul + 12345ul;
    return (int)((_rng_state >> 16) & 0x7FFFFFFF);
}

void srand(unsigned int seed) { _rng_state = seed; }

int system(const char *cmd) { (void)cmd; return -1; }

int unsetenv(const char *name) { (void)name; return 0; }

/* Proper decimal-float parser for Lua's lexer. ulib's strtof is a stub
 * that returns 0.0 — we can't override it (it's in the shared libc.so
 * at a fixed address) so we expose a uniquely-named symbol that
 * luaconf.h wires `lua_str2number` to. */
float yw5os_lua_strtof(const char *s, char **endp)
{
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    int sign = 1;
    if (*s == '+') s++;
    else if (*s == '-') { sign = -1; s++; }

    float out = 0.0f;
    int any = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        while ((*s >= '0' && *s <= '9') ||
               (*s >= 'a' && *s <= 'f') ||
               (*s >= 'A' && *s <= 'F')) {
            int d = (*s >= 'a') ? (*s - 'a' + 10)
                 : (*s >= 'A') ? (*s - 'A' + 10)
                 : (*s - '0');
            out = out * 16.0f + (float)d;
            s++; any = 1;
        }
    } else {
        while (*s >= '0' && *s <= '9') {
            out = out * 10.0f + (float)(*s - '0');
            s++; any = 1;
        }
        if (*s == '.') {
            s++;
            float scale = 1.0f;
            while (*s >= '0' && *s <= '9') {
                scale *= 10.0f;
                out = out + ((float)(*s - '0')) / scale;
                s++; any = 1;
            }
        }
        if ((*s == 'e' || *s == 'E') && any) {
            s++;
            int esign = 1;
            if (*s == '+') s++;
            else if (*s == '-') { esign = -1; s++; }
            int ex = 0;
            while (*s >= '0' && *s <= '9') { ex = ex * 10 + (*s - '0'); s++; }
            float factor = 1.0f;
            while (ex--) factor *= 10.0f;
            if (esign < 0) out = out / factor;
            else           out = out * factor;
        }
    }
    if (endp) *endp = (char *)s;
    return sign < 0 ? -out : out;
}

double yw5os_lua_strtod(const char *s, char **endp) { return (double)yw5os_lua_strtof(s, endp); }
double yw5os_lua_atof(const char *s) { return (double)yw5os_lua_strtof(s, (char **)0); }

/* -------- stdio.h shims -------- */

/* yw5os stdio FILE layout — matches ulib.h. */
struct _uFILE {
    int fd, flags;
    char *buf;
    int bufsiz;
    int rpos, rend, wpos;
};

int ungetc(int c, void *fp)
{
    struct _uFILE *f = (struct _uFILE *)fp;
    if (f->rpos > 0) {
        f->rpos--;
        f->buf[f->rpos] = (char)c;
        return c;
    }
    return -1;
}

int remove(const char *path) { return unlink(path); }

int setvbuf(void *f, char *buf, int mode, size_t size)
{ (void)f; (void)buf; (void)mode; (void)size; return 0; }

void *freopen(const char *path, const char *mode, void *f)
{ (void)path; (void)mode; return f; }

void *tmpfile(void) { return (void *)0; }
char *tmpnam(char *s) { (void)s; return (char *)0; }

/* fprintf/fputs/fputc/puts — ulib has these but under slightly different
 * signatures. We re-expose correct prototypes for Lua's needs. */
int fprintf(void *f, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    int n = vfprintf_u(f, fmt, ap);
    va_end(ap);
    return n;
}

/* Lua's lua_writestring/lua_writeline target stdout directly. ulib
 * already has puts-equivalent behavior through printf; give the real
 * puts signature so liblua's implicit decls don't mismatch. */
int puts(const char *s)
{
    extern int strlen(const char *);
    int n = strlen(s);
    write(1, s, n);
    write(1, "\n", 1);
    return 1;
}

int getc(void *f)      { extern int fgetc(void *); return fgetc(f); }
int putc(int c, void *f) { extern int fputc(int, void *); return fputc(c, f); }

/* -------- locale.h -------- */
struct lconv {
    char *decimal_point;
    char *thousands_sep;
    char *grouping;
};
static char _dp[] = ".";
static char _empty[] = "";
static struct lconv _lconv = { _dp, _empty, _empty };
struct lconv *localeconv(void) { return &_lconv; }
char *setlocale(int category, const char *locale)
{ (void)category; (void)locale; return (char *)"C"; }

/* -------- signal.h -------- */
int raise(int sig) { return kill(getpid(), sig); }

/* -------- time.h shims -------- */
/* ulib already provides `long time(long *)` and `long clock(void)` and
 * `localtime` — we only need to add difftime, gmtime, mktime, strftime. */
typedef long time_t;
struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year;
    int tm_wday, tm_yday, tm_isdst;
};

struct tm *gmtime(const time_t *tp)
{
    extern struct tm *localtime(const time_t *);
    return localtime(tp);
}

time_t mktime(struct tm *tm) { (void)tm; return (time_t)-1; }
double difftime(time_t a, time_t b) { return (double)(long)(a - b); }
size_t strftime(char *buf, size_t max, const char *fmt, const struct tm *tm)
{ (void)fmt; (void)tm; if (max > 0) buf[0] = 0; return 0; }
