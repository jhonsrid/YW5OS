/*
 * System shims that close the gap between what Lua 5.5 expects from
 * standard C and what yw5os's ulib provides. Uses the sysroot headers
 * (not ulib.h) to match Lua's view of the world.
 */

#include <stddef.h>
#include <stdarg.h>

/* ulib-internal helpers we need but don't want to re-prototype. */
extern int   read(int fd, void *buf, int n);
extern int   write(int fd, const void *buf, int n);
extern int   unlink(const char *path);
extern int   kill(int pid, int sig);
extern int   getpid(void);
extern unsigned int gettime(void);
extern int   uptime(void);
extern int   vsnprintf(char *buf, int size, const char *fmt, va_list ap);
extern int   vfprintf_u(void *f, const char *fmt, va_list ap)
              __asm__("vfprintf");
extern int   term_mode(void);
#define TERM_CONSOLE 1
#define TERM_SOCKET  2
#define TERM_PIPE    0

/* From stdio.h: fgets and stdin (libc.so). Use opaque pointer to
 * avoid pulling in the FILE struct definition. */
extern void *stdin;
extern char *fgets(char *s, int size, void *f);
extern int   strlen(const char *s);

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

/* Real double-precision number parser for Lua's lexer. ulib's strtod
 * is a fixed-address stub in libc.so that returns 0.0; we expose a
 * uniquely-named symbol that luaconf.h wires `lua_str2number` to. */
double yw5os_lua_strtod(const char *s, char **endp)
{
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    int sign = 1;
    if (*s == '+') s++;
    else if (*s == '-') { sign = -1; s++; }

    double out = 0.0;
    int any = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        while ((*s >= '0' && *s <= '9') ||
               (*s >= 'a' && *s <= 'f') ||
               (*s >= 'A' && *s <= 'F')) {
            int d = (*s >= 'a') ? (*s - 'a' + 10)
                 : (*s >= 'A') ? (*s - 'A' + 10)
                 : (*s - '0');
            out = out * 16.0 + (double)d;
            s++; any = 1;
        }
        if (*s == '.') {
            s++;
            double scale = 1.0;
            while ((*s >= '0' && *s <= '9') ||
                   (*s >= 'a' && *s <= 'f') ||
                   (*s >= 'A' && *s <= 'F')) {
                int d = (*s >= 'a') ? (*s - 'a' + 10)
                     : (*s >= 'A') ? (*s - 'A' + 10)
                     : (*s - '0');
                scale *= 16.0;
                out = out + ((double)d) / scale;
                s++; any = 1;
            }
        }
        if ((*s == 'p' || *s == 'P') && any) {
            s++;
            int esign = 1;
            if (*s == '+') s++;
            else if (*s == '-') { esign = -1; s++; }
            int ex = 0;
            while (*s >= '0' && *s <= '9') { ex = ex * 10 + (*s - '0'); s++; }
            /* binary exponent: multiply by 2^ex. ldexp would be ideal
             * but we don't want to pull a libm dep into this file --
             * the caller may have already linked libm but the order
             * of objects is fragile. Repeated doubling/halving is
             * fine for any realistic exponent. */
            if (esign > 0) while (ex--) out *= 2.0;
            else           while (ex--) out *= 0.5;
        }
    } else {
        while (*s >= '0' && *s <= '9') {
            out = out * 10.0 + (double)(*s - '0');
            s++; any = 1;
        }
        if (*s == '.') {
            s++;
            double scale = 1.0;
            while (*s >= '0' && *s <= '9') {
                scale *= 10.0;
                out = out + ((double)(*s - '0')) / scale;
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
            double factor = 1.0;
            while (ex--) factor *= 10.0;
            if (esign < 0) out = out / factor;
            else           out = out * factor;
        }
    }
    if (endp) *endp = (char *)s;
    return sign < 0 ? -out : out;
}

float  yw5os_lua_strtof(const char *s, char **endp) { return (float)yw5os_lua_strtod(s, endp); }
double yw5os_lua_atof  (const char *s)              { return yw5os_lua_strtod(s, (char **)0); }

/* ---- yw5os_lua_sprintf -- printf with %g/%f/%e/%a support ----
 *
 * ulib's vsnprintf has no %g/%f/%e/%a (the kernel has no FP, the
 * libc.so stub doesn't either). luaconf.h redirects Lua's `l_sprintf`
 * macro to this function so Lua's number-printing (%.14g, %.17g, and
 * any user `string.format` calls) routes through here.
 *
 * Lua only ever calls l_sprintf with a single conversion specifier per
 * call (lobject.c::tostringbuffFloat builds LUA_NUMBER_FMT, lstrlib.c
 * builds form one specifier at a time). We exploit that: scan for a
 * single conversion char and dispatch to either our FP formatter or
 * ulib's vsnprintf. */

extern int vsnprintf(char *buf, int size, const char *fmt, va_list ap);

/* Convert positive finite x to a digit string + decimal exponent.
 *   x = 0.<digits> * 10^(*e + 1), with `digits` of length `ndig`.
 * Round-half-up; ndig <= 17 (double can't usefully represent more).
 * Uses long-long cast (387's fistpll) -- safe up to 18 digits. */
static void d2digits(double x, int ndig, char *digits, int *e)
{
    if (x == 0.0) {
        for (int i = 0; i < ndig; i++) digits[i] = '0';
        *e = 0;
        return;
    }
    int ex = 0;
    while (x >= 10.0) { x *= 0.1; ex++; }
    while (x <  1.0)  { x *= 10.0; ex--; }
    /* x in [1, 10); shift to [10^(ndig-1), 10^ndig) and round */
    for (int i = 0; i < ndig - 1; i++) x *= 10.0;
    x = x + 0.5;
    long long iv = (long long)x;        /* fistpll, truncates toward zero */
    long long limit = 1;
    for (int i = 0; i < ndig; i++) limit *= 10;
    if (iv >= limit) { iv /= 10; ex++; }
    for (int i = ndig - 1; i >= 0; i--) {
        digits[i] = '0' + (int)(iv % 10);
        iv /= 10;
    }
    *e = ex;
}

/* Emit special-case strings for inf/nan. Returns chars written or -1 if
 * x is finite. Sign char (if any) is emitted into out. */
static int special_double(char *out, double x, char conv, int plus, int space)
{
    /* Use bit pattern of x to detect inf/nan. */
    union { double d; unsigned long long u; } u; u.d = x;
    int exp_bits = (int)((u.u >> 52) & 0x7FF);
    if (exp_bits != 0x7FF) return -1;
    int neg = (u.u >> 63) & 1;
    unsigned long long mant = u.u & ((1ULL << 52) - 1);
    int upper = (conv >= 'A' && conv <= 'Z');
    const char *body = mant ? (upper ? "NAN" : "nan")
                            : (upper ? "INF" : "inf");
    int n = 0;
    if (mant) {
        /* NaN -- no sign per ISO but glibc emits sign for -nan. Skip. */
    } else {
        if (neg)        out[n++] = '-';
        else if (plus)  out[n++] = '+';
        else if (space) out[n++] = ' ';
    }
    for (int i = 0; body[i]; i++) out[n++] = body[i];
    return n;
}

/* Format x as %f with `prec` fractional digits. Returns chars written. */
static int fmt_f(char *out, double x, int prec, int plus, int space, int alt)
{
    int s = special_double(out, x, 'f', plus, space);
    if (s >= 0) return s;
    int n = 0;
    int neg = 0;
    if (x < 0) { neg = 1; x = -x; }
    if (neg)        out[n++] = '-';
    else if (plus)  out[n++] = '+';
    else if (space) out[n++] = ' ';
    /* Round x to `prec` fractional digits. */
    double scale = 1.0;
    for (int i = 0; i < prec; i++) scale *= 10.0;
    double xr = x * scale + 0.5;
    /* Split into integer part and (rounded) fraction. */
    long long ipart = (long long)xr;
    /* Print integer part first by extracting digits backwards */
    char ibuf[32]; int ilen = 0;
    long long iv = ipart;
    /* The integer part of the printed number is ipart / 10^prec. */
    long long ifrac_base = 1;
    for (int i = 0; i < prec; i++) ifrac_base *= 10;
    long long ihi = (prec > 0) ? (iv / ifrac_base) : iv;
    long long ilo = (prec > 0) ? (iv % ifrac_base) : 0;
    if (ihi == 0) ibuf[ilen++] = '0';
    else while (ihi) { ibuf[ilen++] = '0' + (int)(ihi % 10); ihi /= 10; }
    while (ilen--) out[n++] = ibuf[ilen];
    if (prec > 0 || alt) out[n++] = '.';
    /* Fractional digits, leading-zero padded to `prec`. */
    if (prec > 0) {
        char fbuf[32]; int flen = 0;
        long long fv = ilo;
        for (int i = 0; i < prec; i++) {
            fbuf[i] = '0' + (int)(fv % 10);
            fv /= 10;
        }
        flen = prec;
        while (flen--) out[n++] = fbuf[flen];
    }
    return n;
}

/* Format x as %e with `prec` digits after the decimal point. */
static int fmt_e(char *out, double x, int prec, int upper, int plus, int space, int alt)
{
    int s = special_double(out, x, upper ? 'E' : 'e', plus, space);
    if (s >= 0) return s;
    int n = 0;
    int neg = 0;
    if (x < 0) { neg = 1; x = -x; }
    if (neg)        out[n++] = '-';
    else if (plus)  out[n++] = '+';
    else if (space) out[n++] = ' ';
    int ndig = prec + 1;
    if (ndig < 1) ndig = 1;
    if (ndig > 17) ndig = 17;
    char digs[20]; int e10;
    d2digits(x, ndig, digs, &e10);
    out[n++] = digs[0];
    if (prec > 0 || alt) out[n++] = '.';
    for (int i = 0; i < prec; i++)
        out[n++] = (i + 1 < ndig) ? digs[i + 1] : '0';
    out[n++] = upper ? 'E' : 'e';
    int ev = e10;
    if (ev < 0) { out[n++] = '-'; ev = -ev; }
    else        { out[n++] = '+'; }
    /* C requires at least 2 exponent digits. */
    char ebuf[8]; int el = 0;
    if (ev == 0) ebuf[el++] = '0';
    else while (ev) { ebuf[el++] = '0' + (ev % 10); ev /= 10; }
    while (el < 2) ebuf[el++] = '0';
    while (el--) out[n++] = ebuf[el];
    return n;
}

/* Format x as %g: chooses %e or %f based on exponent and precision,
 * trims trailing zeros (unless # flag). */
static int fmt_g(char *out, double x, int prec, int upper, int plus, int space, int alt)
{
    int s = special_double(out, x, upper ? 'G' : 'g', plus, space);
    if (s >= 0) return s;
    if (prec == 0) prec = 1;
    int ndig = prec;
    if (ndig > 17) ndig = 17;
    /* Need to know exponent first to choose %e vs %f. */
    if (x == 0.0) {
        /* Treat as %f with prec-1 fractional digits, trimmed. */
        int written = fmt_f(out, 0.0, 0, plus, space, alt);
        return written;
    }
    double ax = (x < 0) ? -x : x;
    int e10 = 0;
    {
        double t = ax;
        while (t >= 10.0) { t *= 0.1; e10++; }
        while (t <  1.0)  { t *= 10.0; e10--; }
    }
    /* Per C: if e10 < -4 or e10 >= prec, use %e with prec-1 frac digits.
     * Otherwise %f with (prec - 1 - e10) frac digits. */
    int n;
    if (e10 < -4 || e10 >= prec) {
        /* %e variant */
        n = fmt_e(out, x, prec - 1, upper, plus, space, alt);
    } else {
        int fprec = prec - 1 - e10;
        if (fprec < 0) fprec = 0;
        n = fmt_f(out, x, fprec, plus, space, alt);
    }
    /* Trim trailing zeros (and trailing '.') unless # flag. */
    if (!alt) {
        /* Find decimal point; if absent, nothing to trim. */
        int dot = -1, expat = -1;
        for (int i = 0; i < n; i++) {
            if (out[i] == '.') dot = i;
            else if (out[i] == 'e' || out[i] == 'E') { expat = i; break; }
        }
        if (dot >= 0) {
            int end = (expat >= 0) ? expat : n;
            int trim = end;
            while (trim > dot + 1 && out[trim - 1] == '0') trim--;
            if (trim == dot + 1) trim = dot;     /* drop the '.' too */
            int drop = end - trim;
            if (drop > 0) {
                for (int i = trim; i + drop < n; i++) out[i] = out[i + drop];
                n -= drop;
            }
        }
    }
    return n;
}

/* Format x as %a (hex float). Shipped pragmatically -- the FPU's
 * fxtract gives us an exact mantissa+exponent; we emit it in
 * the C99 form 0x1.<mantissa-hex>p±EE. */
static int fmt_a(char *out, double x, int prec, int upper, int plus, int space, int alt)
{
    (void)prec; (void)alt;
    int s = special_double(out, x, upper ? 'A' : 'a', plus, space);
    if (s >= 0) return s;
    int n = 0;
    int neg = 0;
    if (x < 0) { neg = 1; x = -x; }
    if (neg)        out[n++] = '-';
    else if (plus)  out[n++] = '+';
    else if (space) out[n++] = ' ';
    out[n++] = '0';
    out[n++] = upper ? 'X' : 'x';
    if (x == 0.0) {
        out[n++] = '0';
        out[n++] = upper ? 'P' : 'p';
        out[n++] = '+'; out[n++] = '0';
        return n;
    }
    union { double d; unsigned long long u; } u; u.d = x;
    int   ex = (int)((u.u >> 52) & 0x7FF) - 1023;
    unsigned long long mant = u.u & ((1ULL << 52) - 1);
    out[n++] = '1';
    if (mant != 0 || alt) {
        out[n++] = '.';
        /* 13 hex digits (52 bits / 4) */
        const char *hex = upper ? "0123456789ABCDEF" : "0123456789abcdef";
        for (int i = 12; i >= 0; i--) {
            int nib = (int)((mant >> (i * 4)) & 0xF);
            out[n++] = hex[nib];
        }
        /* Trim trailing zeros (unless # flag). */
        if (!alt) {
            while (n > 0 && out[n - 1] == '0') n--;
            if (n > 0 && out[n - 1] == '.') n--;
        }
    }
    out[n++] = upper ? 'P' : 'p';
    if (ex < 0) { out[n++] = '-'; ex = -ex; }
    else        { out[n++] = '+'; }
    char ebuf[8]; int el = 0;
    if (ex == 0) ebuf[el++] = '0';
    else while (ex) { ebuf[el++] = '0' + (ex % 10); ex /= 10; }
    while (el--) out[n++] = ebuf[el];
    return n;
}

/* Format `x` according to a single conversion spec embedded in `fmt`,
 * copying surrounding literal text verbatim. Returns chars written
 * (excluding NUL). NUL-terminates if outsize > 0. */
static int format_with_double(char *out, int outsize, const char *fmt, double x, char conv)
{
    (void)conv;
    char *o = out;
    char *oend = (outsize > 0) ? (out + outsize - 1) : out;
    int written = 0;
    while (*fmt) {
        if (*fmt != '%') {
            if (o < oend) *o++ = *fmt;
            written++; fmt++; continue;
        }
        if (fmt[1] == '%') {
            if (o < oend) *o++ = '%';
            written++; fmt += 2; continue;
        }
        /* Parse spec */
        fmt++;
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0;
        for (;;) {
            if      (*fmt == '-') { left  = 1; fmt++; }
            else if (*fmt == '0') { zero  = 1; fmt++; }
            else if (*fmt == '+') { plus  = 1; fmt++; }
            else if (*fmt == ' ') { space = 1; fmt++; }
            else if (*fmt == '#') { alt   = 1; fmt++; }
            else break;
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        int prec = -1;
        if (*fmt == '.') {
            fmt++; prec = 0;
            while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        if (*fmt == 'l' || *fmt == 'L' || *fmt == 'h') fmt++;
        char c = *fmt; if (c) fmt++;
        if (prec < 0) prec = 6;
        char tmp[64]; int n = 0;
        switch (c) {
        case 'f': case 'F': n = fmt_f(tmp, x, prec, plus, space, alt); break;
        case 'e':           n = fmt_e(tmp, x, prec, 0, plus, space, alt); break;
        case 'E':           n = fmt_e(tmp, x, prec, 1, plus, space, alt); break;
        case 'g':           n = fmt_g(tmp, x, prec, 0, plus, space, alt); break;
        case 'G':           n = fmt_g(tmp, x, prec, 1, plus, space, alt); break;
        case 'a':           n = fmt_a(tmp, x, prec, 0, plus, space, alt); break;
        case 'A':           n = fmt_a(tmp, x, prec, 1, plus, space, alt); break;
        default:
            /* Should never reach here; caller pre-checked conv. */
            break;
        }
        int npad = width - n; if (npad < 0) npad = 0;
        char padchar = (zero && !left) ? '0' : ' ';
        if (!left) {
            for (int i = 0; i < npad; i++) {
                if (o < oend) *o++ = padchar;
                written++;
            }
        }
        for (int i = 0; i < n; i++) {
            if (o < oend) *o++ = tmp[i];
            written++;
        }
        if (left) {
            for (int i = 0; i < npad; i++) {
                if (o < oend) *o++ = ' ';
                written++;
            }
        }
    }
    if (outsize > 0) *o = 0;
    return written;
}

/* ---- yw5os_lua_readline -- echo-aware REPL line input ----
 *
 * On the local console, the kernel TTY does its own line discipline
 * (echo, backspace, CR/LF), so a plain `fgets(stdin)` works. Over
 * telnet, telnetd negotiates char-at-a-time mode with server-side
 * echo (see bin/telnetd.c); each keystroke arrives as a single byte
 * and nothing is echoed back unless we do it. ulib's fgets does not,
 * so the user types blind and the line gets corrupted by literal
 * backspace bytes. The REPL is unusable.
 *
 * This function mirrors bin/sh.c's input loop in miniature:
 * char-by-char read, echo, handle Enter / Backspace / Ctrl-C /
 * Ctrl-D, and return a buffer with a trailing '\n' that
 * matches fgets() conventions. Console mode falls through to the
 * stock fgets path. */

#define LUA_READLINE_BUFMAX  510    /* matches LUA_MAXINPUT in lua.c minus \n\0 */

char *yw5os_lua_readline(char *buf, const char *prompt)
{
    int plen = strlen(prompt);
    if (plen > 0) write(1, prompt, plen);

    if (term_mode() != TERM_SOCKET)
        return fgets(buf, LUA_READLINE_BUFMAX + 2, stdin);

    int len = 0;
    for (;;) {
        char c;
        int n = read(0, &c, 1);
        if (n <= 0) {
            if (len == 0) return (char *)0;          /* EOF -> exit REPL */
            buf[len] = 0;
            return buf;
        }
        if (c == 0) continue;                        /* IAC-stripping leftover */
        if (c == '\r' || c == '\n') {
            write(1, "\r\n", 2);
            buf[len++] = '\n';
            buf[len] = 0;
            return buf;
        }
        if (c == 3) {                                /* Ctrl-C */
            write(1, "^C\r\n", 4);
            buf[0] = 0;
            return buf;                              /* empty line, REPL re-prompts */
        }
        if (c == 4) {                                /* Ctrl-D = EOF if line empty */
            if (len == 0) return (char *)0;
            continue;
        }
        if (c == '\b' || c == 0x7F) {                /* Backspace */
            if (len > 0) {
                len--;
                write(1, "\b \b", 3);
            }
            continue;
        }
        if ((unsigned char)c < 0x20) continue;       /* ignore other ctrl chars */
        if (len >= LUA_READLINE_BUFMAX) continue;    /* line too long */
        buf[len++] = c;
        write(1, &c, 1);                             /* echo */
    }
}

int yw5os_lua_sprintf(char *out, int outsize, const char *fmt, ...)
{
    /* Find the (single) conversion specifier in fmt. */
    char conv = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') continue;
        if (p[1] == '%') { p++; continue; }
        p++;
        /* Skip flags */
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0') p++;
        /* Skip width */
        while (*p >= '0' && *p <= '9') p++;
        /* Skip precision */
        if (*p == '.') { p++; while (*p >= '0' && *p <= '9') p++; }
        /* Skip length modifier */
        if (*p == 'l' || *p == 'L' || *p == 'h') p++;
        conv = *p;
        break;
    }
    va_list ap;
    va_start(ap, fmt);
    int n;
    if (conv == 'g' || conv == 'G' || conv == 'f' || conv == 'F' ||
        conv == 'e' || conv == 'E' || conv == 'a' || conv == 'A') {
        double x = va_arg(ap, double);
        n = format_with_double(out, outsize, fmt, x, conv);
    } else {
        n = vsnprintf(out, outsize, fmt, ap);
    }
    va_end(ap);
    return n;
}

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
