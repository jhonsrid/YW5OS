/*
 * ulib.c - User-space library functions
 */

#include "ulib.h"

typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

/* ---- String functions ---- */

int strlen(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, int n)
{
    while (n > 0 && *a && *a == *b) { a++; b++; n--; }
    return n == 0 ? 0 : (unsigned char)*a - (unsigned char)*b;
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (*s == 0) return NULL;
    }
}

/*
 * memset / memcpy / memmove via rep stosl / rep movsl. The hot
 * path is bounce's per-frame 64 KiB blit through a PCD-uncached
 * PCI mapping; word-stride writes cut bus transactions 4x, which
 * is what matters on uncached destinations.
 */

void *memset(void *dst, int c, int n)
{
    unsigned char *d = (unsigned char *)dst;
    while (n > 0 && ((unsigned int)d & 3)) {
        *d++ = (unsigned char)c;
        n--;
    }
    if (n >= 4) {
        unsigned int v = (unsigned char)c;
        v |= v << 8;
        v |= v << 16;
        unsigned int words = (unsigned int)n >> 2;
        __asm__ volatile("cld; rep stosl"
                         : "+D"(d), "+c"(words)
                         : "a"(v)
                         : "memory");
        n &= 3;
    }
    while (n-- > 0)
        *d++ = (unsigned char)c;
    return dst;
}

void *memcpy(void *dst, const void *src, int n)
{
    unsigned char       *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if ((((unsigned int)d ^ (unsigned int)s) & 3) == 0) {
        while (n > 0 && ((unsigned int)d & 3)) {
            *d++ = *s++;
            n--;
        }
        if (n >= 4) {
            unsigned int words = (unsigned int)n >> 2;
            __asm__ volatile("cld; rep movsl"
                             : "+D"(d), "+S"(s), "+c"(words)
                             :
                             : "memory");
            n &= 3;
        }
    }
    while (n-- > 0)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, int n)
{
    /* Forward copy is safe when dst doesn't overlap src from
       above; otherwise copy backwards byte-at-a-time. The hot
       paths in the kernel use disjoint buffers so the forward
       case takes the fast memcpy. */
    if ((unsigned char *)dst < (const unsigned char *)src ||
        (const unsigned char *)src + n <= (unsigned char *)dst)
        return memcpy(dst, src, n);

    unsigned char       *d = (unsigned char *)dst + n;
    const unsigned char *s = (const unsigned char *)src + n;
    while (n-- > 0)
        *--d = *--s;
    return dst;
}

int memcmp(const void *a, const void *b, int n)
{
    const unsigned char *p = a, *q = b;
    for (int i = 0; i < n; i++)
        if (p[i] != q[i]) return p[i] - q[i];
    return 0;
}

char *strcpy(char *dst, const char *src)
{
    char *d = dst;
    while ((*d++ = *src++))
        ;
    return dst;
}

char *strncpy(char *dst, const char *src, int n)
{
    char *d = dst;
    while (n > 0 && *src) { *d++ = *src++; n--; }
    while (n > 0) { *d++ = 0; n--; }
    return dst;
}

char *strcat(char *dst, const char *src)
{
    char *d = dst + strlen(dst);
    while ((*d++ = *src++))
        ;
    return dst;
}

char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    for (; *s; s++)
        if (*s == (char)c) last = s;
    return (char *)last;
}

char *strstr(const char *haystack, const char *needle)
{
    int nlen = strlen(needle);
    if (nlen == 0) return (char *)haystack;
    for (; *haystack; haystack++)
        if (strncmp(haystack, needle, nlen) == 0)
            return (char *)haystack;
    return NULL;
}

char *strdup(const char *s)
{
    int len = strlen(s) + 1;
    char *p = malloc(len);
    if (p) memcpy(p, s, len);
    return p;
}

static char *strtok_save;

char *strtok(char *str, const char *delim)
{
    if (str) strtok_save = str;
    if (!strtok_save) return NULL;
    /* Skip leading delimiters */
    while (*strtok_save && strchr(delim, *strtok_save))
        strtok_save++;
    if (!*strtok_save) return NULL;
    char *tok = strtok_save;
    /* Find end of token */
    while (*strtok_save && !strchr(delim, *strtok_save))
        strtok_save++;
    if (*strtok_save)
        *strtok_save++ = 0;
    return tok;
}

/* ---- signals ---- *
 *
 * The kernel pushes (signum, 0=fake-return) onto the user stack
 * when delivering a signal and sets EIP to the handler. The
 * handler is required to call sigreturn() before it returns --
 * otherwise its `ret` pops the fake address 0 and the process
 * page-faults at eip=0.
 *
 * To spare every program from having to call sigreturn() by hand,
 * libc maintains its own table of user-supplied handlers and
 * always installs the same trampoline (sig_trampoline) with the
 * kernel. The trampoline calls the user's handler, then calls
 * sigreturn() -- which restores the saved trapframe and resumes
 * exactly where the signal interrupted.
 */

extern int _rlog(const char *system, const char *message);

void rlog(const char *system, const char *message)
{
    _rlog(system, message);
}

extern sighandler_t _kernel_signal(int sig, sighandler_t handler);

static sighandler_t user_handlers[NSIG];

static void sig_trampoline(int sig)
{
    if (sig >= 0 && sig < NSIG && user_handlers[sig] != NULL)
        user_handlers[sig](sig);
    sigreturn();
}

sighandler_t signal(int sig, sighandler_t handler)
{
    if (sig < 0 || sig >= NSIG)
        return SIG_DFL;
    sighandler_t old = user_handlers[sig];
    user_handlers[sig] = handler;

    /* SIG_DFL and SIG_IGN are handled entirely in the kernel -- no
       trampoline needed for those. For real handlers, install our
       trampoline so the kernel calls back into libc, which calls
       the user's function and then sigreturn()s cleanly. */
    sighandler_t to_install;
    if (handler == SIG_DFL || handler == SIG_IGN)
        to_install = handler;
    else
        to_install = sig_trampoline;
    _kernel_signal(sig, to_install);
    return old;
}

/* ---- misc ---- */

void sleep(int seconds)
{
    /* usleep yields the CPU between deadline checks instead of
       busy-spinning, which is what we want for whole-second sleeps. */
    if (seconds > 0)
        usleep((unsigned int)seconds * 1000000u);
}

/* ---- ctype ---- */

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isprint(int c) { return c >= ' ' && c <= '~'; }
int isgraph(int c) { return c > ' ' && c <= '~'; }
int iscntrl(int c) { return (c >= 0 && c < ' ') || c == 127; }
int ispunct(int c) { return isprint(c) && !isalnum(c) && !isspace(c); }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

int atoi(const char *s)
{
    int n = 0, neg = 0;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9')
        n = n * 10 + (*s++ - '0');
    return neg ? -n : n;
}

/* ---- I/O ---- */

char *gets(char *buf, int max)
{
    int n = read(0, buf, max - 1);
    if (n <= 0) return NULL;
    buf[n] = '\0';
    return buf;
}

/*
 * Unified formatter: outputs to a buffer (if buf != NULL) or fd 1.
 * Returns number of characters written.
 */
struct fmtstate {
    char *buf;
    int pos;
    int limit;  /* 0 = write to fd 1 */
};

static void fmtputc(struct fmtstate *st, char c)
{
    if (st->buf) {
        if (st->pos < st->limit - 1)
            st->buf[st->pos] = c;
        st->pos++;
    } else {
        write(1, &c, 1);
        st->pos++;
    }
}

static void fmtputs(struct fmtstate *st, const char *s)
{
    while (*s) fmtputc(st, *s++);
}

static void fmt_uint(struct fmtstate *st, unsigned int val, int base)
{
    char tmp[12];
    int i = 0;
    if (val == 0) { fmtputc(st, '0'); return; }
    while (val > 0) {
        unsigned int d = val % base;
        tmp[i++] = d < 10 ? '0' + d : 'a' + d - 10;
        val /= base;
    }
    while (--i >= 0) fmtputc(st, tmp[i]);
}



static void fmtpad(struct fmtstate *st, const char *s, int width, int left, char pad)
{
    int len = strlen(s);
    /* For numeric zero-padding of a negative number, the '-' must
       come *before* the zeros, not be padded. */
    if (pad == '0' && s[0] == '-') {
        fmtputc(st, '-');
        s++;
        len--;
    }
    if (!left)
        for (int i = len; i < width; i++) fmtputc(st, pad);
    fmtputs(st, s);
    if (left)
        for (int i = len; i < width; i++) fmtputc(st, ' ');
}

/* Zero-pad the digit portion of `tmp` to at least `prec` digits. The
 * sign char (if any) is preserved at position 0. No-op if prec <= 0
 * or the digit count already meets it. Used to implement printf's
 * `.precision` modifier for integer formats. */
static void apply_int_prec(char *tmp, int prec)
{
    if (prec <= 0) return;
    char *digits = tmp;
    if (*digits == '-' || *digits == '+') digits++;
    int n = 0;
    while (digits[n]) n++;
    if (n >= prec) return;
    int need = prec - n;
    char buf[40];
    int o = 0;
    if (digits != tmp) buf[o++] = tmp[0];
    for (int i = 0; i < need; i++) buf[o++] = '0';
    for (int i = 0; i < n; i++) buf[o++] = digits[i];
    buf[o] = 0;
    strcpy(tmp, buf);
}

static int vformat(struct fmtstate *st, const char *fmt, va_list ap)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            fmtputc(st, *fmt);
            continue;
        }
        fmt++;

        /* Parse flags, width, and precision. Examples:
         *   %-Ns   left-aligned string in N-wide field
         *   %0Nd   zero-padded decimal in N-wide field
         *   %.Nd   decimal padded with zeros to at least N digits
         *   %.Ns   string truncated to at most N chars                  */
        int left_align = 0;
        int width = 0;
        int prec  = -1;
        char pad = ' ';
        if (*fmt == '-') { left_align = 1; fmt++; }
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            while (*fmt >= '0' && *fmt <= '9')
                prec = prec * 10 + (*fmt++ - '0');
        }
        /* Length modifier (l/ll/h/hh/z/L) is just consumed; we don't
         * support 64-bit ints in the formatter */
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z' || *fmt == 'L')
            fmt++;

        switch (*fmt) {
        case 'i':
        case 'd': {
            char tmp[40];
            int val = va_arg(ap, int);
            int neg = 0, ti = 0;
            unsigned int uv;
            if (val < 0) { neg = 1; uv = (unsigned int)(-(val+1)) + 1; }
            else uv = (unsigned int)val;
            if (uv == 0) tmp[ti++] = '0';
            else { char r[12]; int ri=0; while(uv){r[ri++]='0'+uv%10;uv/=10;} while(--ri>=0)tmp[ti++]=r[ri]; }
            tmp[ti] = 0;
            if (neg) { char t2[40]; t2[0]='-'; strcpy(t2+1,tmp); strcpy(tmp,t2); }
            apply_int_prec(tmp, prec);
            fmtpad(st, tmp, width, left_align, pad);
            break;
        }
        case 'u': {
            char tmp[40];
            unsigned int uv = va_arg(ap, unsigned int);
            int ti = 0;
            if (uv == 0) tmp[ti++] = '0';
            else { char r[12]; int ri=0; while(uv){r[ri++]='0'+uv%10;uv/=10;} while(--ri>=0)tmp[ti++]=r[ri]; }
            tmp[ti] = 0;
            apply_int_prec(tmp, prec);
            fmtpad(st, tmp, width, left_align, pad);
            break;
        }
        case 'X':
        case 'x': {
            char tmp[40];
            int upper = (*fmt == 'X');
            unsigned int uv = va_arg(ap, unsigned int);
            int ti = 0;
            if (uv == 0) tmp[ti++] = '0';
            else {
                char r[12]; int ri=0;
                while(uv) {
                    unsigned int d = uv % 16;
                    r[ri++] = d < 10 ? '0'+d : (upper ? 'A'+d-10 : 'a'+d-10);
                    uv /= 16;
                }
                while(--ri>=0) tmp[ti++]=r[ri];
            }
            tmp[ti] = 0;
            apply_int_prec(tmp, prec);
            fmtpad(st, tmp, width, left_align, pad);
            break;
        }
        case 'p':
            fmtputs(st, "0x");
            fmt_uint(st, va_arg(ap, unsigned int), 16);
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            /* %.Ns truncates -- copy at most prec chars into a temp. */
            if (prec >= 0) {
                char tmp[256];
                int n = 0;
                while (n < prec && n < (int)sizeof(tmp) - 1 && s[n]) {
                    tmp[n] = s[n];
                    n++;
                }
                tmp[n] = 0;
                fmtpad(st, tmp, width, left_align, ' ');
            } else {
                fmtpad(st, s, width, left_align, ' ');
            }
            break;
        }
        case 'c': fmtputc(st, (char)va_arg(ap, int)); break;
        case '%': fmtputc(st, '%'); break;
        case '\0': goto done;
        default: fmtputc(st, '%'); fmtputc(st, *fmt); break;
        }
    }
done:
    return st->pos;
}

int printf(const char *fmt, ...)
{
    /* Format into a local buffer first so the whole line is one write()
     * syscall. The previous version had st.buf = NULL which made
     * fmtputc do write(1, &c, 1) per character -- a 60-char printf
     * cost 60 syscalls, and with fd 1 redirected to a file every
     * syscall hit the inode/block layer. */
    char buf[1024];
    struct fmtstate st = { buf, 0, sizeof(buf) };
    va_list ap;
    va_start(ap, fmt);
    int n = vformat(&st, fmt, ap);
    va_end(ap);
    int wrote = n < (int)sizeof(buf) - 1 ? n : (int)sizeof(buf) - 1;
    if (wrote > 0) write(1, buf, wrote);
    return n;
}

int sprintf(char *buf, const char *fmt, ...)
{
    struct fmtstate st = { buf, 0, 0x7FFFFFFF };
    va_list ap;
    va_start(ap, fmt);
    int n = vformat(&st, fmt, ap);
    va_end(ap);
    if (buf) buf[n] = 0;
    return n;
}

int snprintf(char *buf, int size, const char *fmt, ...)
{
    struct fmtstate st = { buf, 0, size };
    va_list ap;
    va_start(ap, fmt);
    int n = vformat(&st, fmt, ap);
    va_end(ap);
    if (buf && size > 0) buf[n < size ? n : size - 1] = 0;
    return n;
}

/* ---- Environment variables ---- */

#define MAXENV 64

static char *envp[MAXENV + 1];  /* NULL-terminated array of "KEY=VALUE" strings */
static int nenv;

void environ_init(void)
{
    nenv = 0;
    envp[0] = NULL;
}

char **environ_get(void)
{
    return envp;
}

/* Find index of name in envp, or -1 */
static int envfind(const char *name)
{
    int nlen = strlen(name);
    for (int i = 0; i < nenv; i++) {
        if (strncmp(envp[i], name, nlen) == 0 && envp[i][nlen] == '=')
            return i;
    }
    return -1;
}

char *getenv(const char *name)
{
    int i = envfind(name);
    if (i < 0) return NULL;
    return envp[i] + strlen(name) + 1;  /* Skip past "NAME=" */
}

int setenv(const char *name, const char *value)
{
    /* Build "NAME=VALUE" string */
    int nlen = strlen(name);
    int vlen = strlen(value);
    char *entry = malloc(nlen + 1 + vlen + 1);
    if (!entry) return -1;
    strcpy(entry, name);
    entry[nlen] = '=';
    strcpy(entry + nlen + 1, value);

    int i = envfind(name);
    if (i >= 0) {
        free(envp[i]);
        envp[i] = entry;
    } else {
        if (nenv >= MAXENV) { free(entry); return -1; }
        envp[nenv++] = entry;
        envp[nenv] = NULL;
    }
    return 0;
}

int unsetenv(const char *name)
{
    int i = envfind(name);
    if (i < 0) return -1;
    free(envp[i]);
    envp[i] = envp[--nenv];
    envp[nenv] = NULL;
    return 0;
}

/* ---- malloc/free (xv6 umalloc.c style) ---- */

/* Free-list header. Each free block has a header pointing to the next. */
struct mhdr {
    struct mhdr *next;
    uint32 size;  /* Size in units of sizeof(struct mhdr) */
};

static struct mhdr base;       /* Zero-size sentinel */
static struct mhdr *freep;     /* Free list pointer */

void free(void *ap)
{
    if (ap == NULL) return;
    struct mhdr *bp = (struct mhdr *)ap - 1;  /* Point to header */
    struct mhdr *p;

    /* Find where bp belongs in the sorted free list */
    for (p = freep; !(bp > p && bp < p->next); p = p->next)
        if (p >= p->next && (bp > p || bp < p->next))
            break;

    /* Merge with next block if adjacent */
    if (bp + bp->size == p->next) {
        bp->size += p->next->size;
        bp->next = p->next->next;
    } else {
        bp->next = p->next;
    }

    /* Merge with previous block if adjacent */
    if (p + p->size == bp) {
        p->size += bp->size;
        p->next = bp->next;
    } else {
        p->next = bp;
    }

    freep = p;
}

static struct mhdr *morecore(uint32 nu)
{
    if (nu < 4096 / sizeof(struct mhdr))
        nu = 4096 / sizeof(struct mhdr);

    char *p = sbrk(nu * sizeof(struct mhdr));
    if (p == (char *)-1)
        return NULL;

    struct mhdr *hp = (struct mhdr *)p;
    hp->size = nu;
    free((void *)(hp + 1));
    return freep;
}

void *malloc(uint32 nbytes)
{
    uint32 nunits = (nbytes + sizeof(struct mhdr) - 1) / sizeof(struct mhdr) + 1;

    struct mhdr *prevp = freep;
    if (prevp == NULL) {
        /* First call -- initialize free list */
        base.next = &base;
        base.size = 0;
        freep = prevp = &base;
    }

    for (struct mhdr *p = prevp->next; ; prevp = p, p = p->next) {
        if (p->size >= nunits) {
            if (p->size == nunits) {
                /* Exact fit */
                prevp->next = p->next;
            } else {
                /* Split block */
                p->size -= nunits;
                p += p->size;
                p->size = nunits;
            }
            freep = prevp;
            return (void *)(p + 1);
        }
        if (p == freep) {
            /* Wrapped around -- need more memory */
            p = morecore(nunits);
            if (p == NULL)
                return NULL;
        }
    }
}

void *calloc(uint32 nmemb, uint32 size)
{
    if (nmemb && size > (uint32)-1 / nmemb) return NULL;  /* Overflow check */
    uint32 total = nmemb * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *ptr, uint32 size)
{
    if (ptr == NULL) return malloc(size);
    if (size == 0) { free(ptr); return NULL; }

    /* Get the old block size from the header */
    struct mhdr *hp = (struct mhdr *)ptr - 1;
    uint32 oldsz = (hp->size - 1) * sizeof(struct mhdr);

    if (size <= oldsz) return ptr;  /* Fits in existing block */

    void *newp = malloc(size);
    if (newp == NULL) return NULL;
    memmove(newp, ptr, oldsz < size ? oldsz : size);
    free(ptr);
    return newp;
}

/* ---- strtol / strtoul ---- */

unsigned long strtoul(const char *s, char **endp, int base)
{
    while (isspace(*s)) s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;

    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') { base = 8; s++; }
        else base = 10;
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }

    unsigned long val = 0;
    while (*s) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'f') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'F') d = *s - 'A' + 10;
        else break;
        if (d >= base) break;
        val = val * base + d;
        s++;
    }
    if (endp) *endp = (char *)s;
    return neg ? (unsigned long)(-(long)val) : val;
}

long strtol(const char *s, char **endp, int base)
{
    return (long)strtoul(s, endp, base);
}

/* ---- qsort ---- */

static void swap_bytes(char *a, char *b, int size)
{
    while (size-- > 0) {
        char t = *a; *a = *b; *b = t;
        a++; b++;
    }
}

void qsort(void *base, int nmemb, int size, int (*cmp)(const void *, const void *))
{
    /* Simple insertion sort (fine for small arrays) */
    char *arr = (char *)base;
    for (int i = 1; i < nmemb; i++) {
        for (int j = i; j > 0 && cmp(arr + j*size, arr + (j-1)*size) < 0; j--)
            swap_bytes(arr + j*size, arr + (j-1)*size, size);
    }
}

void abort(void)
{
    write(2, "abort\n", 6);
    exit(134);
}

int abs(int n)
{
    return n < 0 ? -n : n;
}

/* ---- errno ---- */
int errno;

/* ---- opendir / readdir / closedir ---- */

static struct dirent _readdir_de;

DIR *opendir(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    fstat(fd, &st);
    if (st.type != T_DIR) { close(fd); return NULL; }
    DIR *d = malloc(sizeof(DIR));
    if (!d) { close(fd); return NULL; }
    d->fd = fd;
    return d;
}

struct dirent *readdir(DIR *d)
{
    while (1) {
        int n = read(d->fd, &_readdir_de, sizeof(struct dirent));
        if (n != sizeof(struct dirent)) return NULL;
        if (_readdir_de.inum != 0) return &_readdir_de;
    }
}

int closedir(DIR *d)
{
    int r = close(d->fd);
    free(d);
    return r;
}

/* ---- access ---- */

int access(const char *path, int mode)
{
    (void)mode;
    struct stat st;
    if (stat(path, &st) < 0) return -1;
    return 0;  /* No permissions model -- if it exists, it's accessible */
}

/* ---- sscanf (minimal) ---- */

int sscanf(const char *str, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int count = 0;

    while (*fmt && *str) {
        if (*fmt != '%') {
            if (*fmt == *str) { fmt++; str++; continue; }
            else break;
        }
        fmt++;
        if (*fmt == 'd') {
            int *p = va_arg(ap, int *);
            char *end;
            *p = (int)strtol(str, &end, 10);
            if (end == str) break;
            str = end;
            count++;
        } else if (*fmt == 'u') {
            unsigned int *p = va_arg(ap, unsigned int *);
            char *end;
            *p = (unsigned int)strtoul(str, &end, 10);
            if (end == str) break;
            str = end;
            count++;
        } else if (*fmt == 'x') {
            unsigned int *p = va_arg(ap, unsigned int *);
            char *end;
            *p = (unsigned int)strtoul(str, &end, 16);
            if (end == str) break;
            str = end;
            count++;
        } else if (*fmt == 's') {
            char *p = va_arg(ap, char *);
            while (*str && !isspace(*str)) *p++ = *str++;
            *p = 0;
            count++;
        } else if (*fmt == 'c') {
            char *p = va_arg(ap, char *);
            *p = *str++;
            count++;
        } else {
            break;
        }
        fmt++;
    }
    va_end(ap);
    return count;
}

/* ---- 64-bit string conversions ---- */

unsigned long long strtoull(const char *s, char **endp, int base)
{
    while (isspace(*s)) s++;
    if (base == 0) {
        if (s[0]=='0' && (s[1]=='x'||s[1]=='X')) { base=16; s+=2; }
        else if (s[0]=='0') { base=8; s++; }
        else base=10;
    } else if (base==16 && s[0]=='0' && (s[1]=='x'||s[1]=='X')) s+=2;
    unsigned long long val = 0;
    while (*s) {
        int d;
        if (*s>='0'&&*s<='9') d=*s-'0';
        else if (*s>='a'&&*s<='f') d=*s-'a'+10;
        else if (*s>='A'&&*s<='F') d=*s-'A'+10;
        else break;
        if (d>=base) break;
        val = val*base+d;
        s++;
    }
    if (endp) *endp=(char*)s;
    return val;
}

long long strtoll(const char *s, char **endp, int base)
{
    while (isspace(*s)) s++;
    int neg = 0;
    if (*s=='-') { neg=1; s++; } else if (*s=='+') s++;
    unsigned long long v = strtoull(s, endp, base);
    return neg ? -(long long)v : (long long)v;
}

/* ---- vsnprintf / vfprintf ---- */

int vsnprintf(char *buf, int size, const char *fmt, va_list ap)
{
    struct fmtstate st = { buf, 0, size };
    int n = vformat(&st, fmt, ap);
    if (buf && size > 0) buf[n < size ? n : size - 1] = 0;
    return n;
}

int vfprintf(void *f, const char *fmt, va_list ap)
{
    char buf[256];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    /* Write via fd -- extract fd from FILE* (first field) */
    int fd = *(int *)f;
    write(fd, buf, n < 256 ? n : 255);
    return n;
}

/* ---- waitpid ---- */

int waitpid(int pid, int *status, int options)
{
    (void)options;
    /* If pid == -1, wait for any child (same as wait2) */
    if (pid <= 0)
        return wait2(status);
    /* Otherwise loop until we get the specific pid */
    for (;;) {
        int st;
        int ret = wait2(&st);
        if (ret < 0) return -1;
        if (ret == pid) {
            if (status) *status = st;
            return ret;
        }
        /* Got a different child -- keep going */
    }
}

/* ---- Time functions ---- */

static struct { int tm_sec,tm_min,tm_hour,tm_mday,tm_mon,tm_year,tm_wday,tm_yday,tm_isdst; } _tm_buf;

/* Days in each month (non-leap) */
static const int _mdays[] = {31,28,31,30,31,30,31,31,30,31,30,31};

void *localtime(const long *t)
{
    long ts = t ? *t : (long)gettime();
    if (ts == 0)
        return &_tm_buf;  /* Clock not set */

    int sec = ts % 60; ts /= 60;
    int min = ts % 60; ts /= 60;
    int hour = ts % 24; ts /= 24;

    /* ts is now days since 1970-01-01 */
    int wday = (ts + 4) % 7;  /* 1970-01-01 was Thursday (4) */

    int year = 1970;
    for (;;) {
        int leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
        int ydays = 365 + leap;
        if (ts < ydays) break;
        ts -= ydays;
        year++;
    }

    int leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    int yday = ts;
    int mon = 0;
    for (; mon < 12; mon++) {
        int d = _mdays[mon] + (mon == 1 && leap);
        if (ts < d) break;
        ts -= d;
    }

    _tm_buf.tm_sec = sec;
    _tm_buf.tm_min = min;
    _tm_buf.tm_hour = hour;
    _tm_buf.tm_mday = ts + 1;
    _tm_buf.tm_mon = mon;
    _tm_buf.tm_year = year - 1900;
    _tm_buf.tm_wday = wday;
    _tm_buf.tm_yday = yday;
    _tm_buf.tm_isdst = 0;
    return &_tm_buf;
}

/* ---- Soft-float stubs (TCC needs these but we don't use FP) ----
 *
 * On i486 with -mno-80387 we have no FPU and no compiler-rt soft-float.
 * Return zero unconditionally -- yw5os user programs don't actually use
 * any floating point. The symbols just need to exist for header parity.
 */

double ldexp(double x, int exp) { (void)x; (void)exp; return 0.0; }
double strtod(const char *s, char **endp)
{
    (void)strtol(s, endp, 10);
    return 0.0;
}
double strtold(const char *s, char **endp) { return strtod(s, endp); }
double strtof(const char *s, char **endp)  { return strtod(s, endp); }

/* ---- String tokenizing ---- */

char *strpbrk(const char *s, const char *accept)
{
    for (; *s; s++)
        for (const char *a = accept; *a; a++)
            if (*s == *a) return (char *)s;
    return NULL;
}

int strspn(const char *s, const char *accept)
{
    int n = 0;
    for (; *s; s++) {
        const char *a;
        for (a = accept; *a; a++)
            if (*s == *a) break;
        if (!*a) break;
        n++;
    }
    return n;
}

int strcspn(const char *s, const char *reject)
{
    int n = 0;
    for (; *s; s++) {
        for (const char *r = reject; *r; r++)
            if (*s == *r) return n;
        n++;
    }
    return n;
}

/* ---- bsearch ---- */

void *bsearch(const void *key, const void *base, int nmemb, int size,
              int (*cmp)(const void *, const void *))
{
    int lo = 0, hi = nmemb - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const void *p = (const char *)base + mid * size;
        int r = cmp(key, p);
        if (r == 0) return (void *)p;
        if (r < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return NULL;
}

/* ---- perror / strerror ---- */

static const char *_errnames[] = {
    [0] = "Success",
    [ENOENT] = "No such file or directory",
    [EBADF] = "Bad file descriptor",
    [ENOMEM] = "Out of memory",
    [EACCES] = "Permission denied",
    [EEXIST] = "File exists",
    [EINVAL] = "Invalid argument",
    [ENOSYS] = "Function not implemented",
};

char *strerror(int errnum)
{
    if (errnum >= 0 && errnum < (int)(sizeof(_errnames)/sizeof(_errnames[0]))
        && _errnames[errnum])
        return (char *)_errnames[errnum];
    return "Unknown error";
}

void perror(const char *s)
{
    if (s && *s)
        printf("%s: %s\n", s, strerror(errno));
    else
        printf("%s\n", strerror(errno));
}

/* ---- getopt ---- */

int optind = 1;
int optopt;
char *optarg;

int getopt(int argc, char **argv, const char *optstring)
{
    static int sp = 1;

    if (optind >= argc || argv[optind][0] != '-' || argv[optind][1] == 0)
        return -1;
    if (strcmp(argv[optind], "--") == 0) { optind++; return -1; }

    int c = argv[optind][sp];
    const char *cp = strchr(optstring, c);

    if (cp == NULL) {
        optopt = c;
        if (argv[optind][++sp] == 0) { optind++; sp = 1; }
        return '?';
    }

    if (cp[1] == ':') {
        /* Option takes an argument */
        if (argv[optind][sp + 1]) {
            optarg = &argv[optind][sp + 1];
        } else if (optind + 1 < argc) {
            optarg = argv[++optind];
        } else {
            optopt = c;
            optind++;
            sp = 1;
            return '?';
        }
        optind++;
        sp = 1;
    } else {
        if (argv[optind][++sp] == 0) { optind++; sp = 1; }
        optarg = NULL;
    }

    return c;
}

/* ---- atexit ---- */

#define ATEXIT_MAX 16
static void (*_atexit_funcs[ATEXIT_MAX])(void);
static int _atexit_count;

int atexit(void (*func)(void))
{
    if (_atexit_count >= ATEXIT_MAX) return -1;
    _atexit_funcs[_atexit_count++] = func;
    return 0;
}

/* Called from _start before exit -- run registered functions in reverse order */
void _run_atexit(void)
{
    for (int i = _atexit_count - 1; i >= 0; i--)
        _atexit_funcs[i]();
}

/* ---- isatty ---- */

int isatty(int fd)
{
    struct stat st;
    if (fstat(fd, &st) < 0) return 0;
    return st.type == T_DEVICE;
}

/* ---- POSIX compatibility stubs ---- */

int remove(const char *path) { return unlink(path); }

int execv(const char *path, char **argv) { return exec(path, argv); }

void _exit(int status) { exit(status); }

long time(long *t) {
    long v = (long)gettime();
    if (t) *t = v;
    return v;
}

long clock(void) { return uptime(); }

/* rename: create link then unlink original */
int rename(const char *oldpath, const char *newpath)
{
    unlink(newpath);
    if (link(oldpath, newpath) < 0) return -1;
    unlink(oldpath);
    return 0;
}

/* ---- Path utilities ---- */

const char *basename(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' && p[1] != 0)
            base = p + 1;
    return base;
}

int isdir(const char *path)
{
    struct stat st;
    if (stat(path, &st) < 0)
        return 0;
    return st.type == T_DIR;
}

void joinpath(char *buf, int bufsz, const char *dir, const char *name)
{
    int len = strlen(dir);
    if (len >= bufsz - 2) len = bufsz - 2;
    memmove(buf, dir, len);
    if (len > 0 && buf[len - 1] != '/')
        buf[len++] = '/';
    int nlen = strlen(name);
    if (nlen > bufsz - len - 1) nlen = bufsz - len - 1;
    memmove(buf + len, name, nlen);
    buf[len + nlen] = 0;
}

/* ---- Process state name ---- */

const char *statename(int s)
{
    switch (s) {
    case PS_EMBRYO:   return "embryo";
    case PS_RUNNABLE: return "ready";
    case PS_RUNNING:  return "run";
    case PS_SLEEPING: return "sleep";
    case PS_ZOMBIE:   return "zombie";
    default:          return "?";
    }
}

/* ---- Terminal input abstraction ---- */

static int term_current_mode = -1;  /* -1 = not initialised */

void term_init(void)
{
    struct stat st;
    if (fstat(0, &st) == 0 && st.type == T_DEVICE)
        term_current_mode = TERM_CONSOLE;
    else if (fstat(1, &st) < 0)
        term_current_mode = TERM_SOCKET;  /* fstat fails on sockets */
    else
        term_current_mode = TERM_PIPE;
}

int term_mode(void)
{
    if (term_current_mode < 0) term_init();
    return term_current_mode;
}

int term_getc(void)
{
    if (term_current_mode < 0) term_init();
    if (term_current_mode == TERM_CONSOLE)
        return readraw();
    /* Socket/pipe: read one byte */
    char c;
    if (read(0, &c, 1) != 1) return -1;
    /* Telnet sends CR LF for Enter -- swallow the LF */
    if (c == '\r') {
        read_nb(0);  /* discard LF if present */
        return '\n';
    }
    return (unsigned char)c;
}

int term_getc_nb(void)
{
    if (term_current_mode < 0) term_init();
    if (term_current_mode == TERM_CONSOLE)
        return readraw_nb();
    return read_nb(0);
}
