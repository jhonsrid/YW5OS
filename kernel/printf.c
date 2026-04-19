/*
 * printf.c - Minimal printf for kernel use
 *
 * Supports: %d, %u, %x, %p, %s, %c, %%
 * No width/precision/padding (keep it simple for now).
 *
 * The format core (`vformat`) writes to an abstract sink so we can
 * share it between the console printf and a buffer-backed
 * vsnprintf_k used by klog().
 */

#include "types.h"
#include "printf.h"

typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

extern void vga_text_putc(int c);   /* vga_text.c */

/* COM1 serial output for debug (QEMU -serial stdio) */
static inline uint8 ser_inb(uint16 port)
{
    uint8 v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void ser_outb(uint16 port, uint8 v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}
static int serial_ok;
static void serial_init(void)
{
    ser_outb(0x3F9, 0x00);   /* disable interrupts */
    ser_outb(0x3FB, 0x80);   /* DLAB on */
    ser_outb(0x3F8, 0x01);   /* 115200 baud (divisor 1) */
    ser_outb(0x3F9, 0x00);
    ser_outb(0x3FB, 0x03);   /* 8N1 */
    ser_outb(0x3FC, 0x03);   /* DTR + RTS */
    serial_ok = 1;
}
static void serial_putc(int c)
{
    if (!serial_ok) serial_init();
    if (c == '\n') {
        while (!(ser_inb(0x3FD) & 0x20)) ;
        ser_outb(0x3F8, '\r');
    }
    while (!(ser_inb(0x3FD) & 0x20)) ;
    ser_outb(0x3F8, (uint8)c);
}

struct fmtsink {
    void (*putc)(struct fmtsink *, int);
    char *buf;
    int   max;
    int   pos;
};

static void cons_putc(struct fmtsink *s, int c)
{
    (void)s;
    vga_text_putc(c);
    serial_putc(c);
}

static void buf_putc(struct fmtsink *s, int c)
{
    if (s->pos < s->max - 1)
        s->buf[s->pos++] = (char)c;
}

static void sink_puts(struct fmtsink *s, const char *str)
{
    if (!str) str = "(null)";
    for (; *str; str++)
        s->putc(s, *str);
}

static void sink_uint(struct fmtsink *s, uint32 val, int base)
{
    char buf[12];
    int i = 0;
    if (val == 0) { s->putc(s, '0'); return; }
    while (val > 0) {
        uint32 d = val % base;
        buf[i++] = d < 10 ? '0' + d : 'a' + (d - 10);
        val /= base;
    }
    while (--i >= 0)
        s->putc(s, buf[i]);
}

static void sink_int(struct fmtsink *s, int32 val)
{
    if (val < 0) {
        s->putc(s, '-');
        sink_uint(s, (uint32)(-(val + 1)) + 1, 10);
    } else {
        sink_uint(s, (uint32)val, 10);
    }
}

static void vformat(struct fmtsink *s, const char *fmt, va_list ap)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            s->putc(s, *fmt);
            continue;
        }
        fmt++;
        switch (*fmt) {
        case 'd': sink_int(s, va_arg(ap, int32)); break;
        case 'u': sink_uint(s, va_arg(ap, uint32), 10); break;
        case 'x': sink_uint(s, va_arg(ap, uint32), 16); break;
        case 'p':
            sink_puts(s, "0x");
            sink_uint(s, va_arg(ap, uint32), 16);
            break;
        case 's': sink_puts(s, va_arg(ap, const char *)); break;
        case 'c': s->putc(s, (char)va_arg(ap, int)); break;
        case '%': s->putc(s, '%'); break;
        case '\0': return;
        default:
            s->putc(s, '%');
            s->putc(s, *fmt);
            break;
        }
    }
}

void printf(const char *fmt, ...)
{
    struct fmtsink s = { cons_putc, 0, 0, 0 };
    va_list ap;
    va_start(ap, fmt);
    vformat(&s, fmt, ap);
    va_end(ap);
}

/* Format into a NUL-terminated buffer (used by klog). Returns the
 * number of bytes written, not counting the terminator. */
int vsnprintf_k(char *out, int max, const char *fmt, va_list ap)
{
    if (max <= 0)
        return 0;
    struct fmtsink s = { buf_putc, out, max, 0 };
    vformat(&s, fmt, ap);
    out[s.pos] = 0;
    return s.pos;
}

void panic(const char *fmt, ...)
{
    struct fmtsink s = { cons_putc, 0, 0, 0 };
    sink_puts(&s, "PANIC: ");

    va_list ap;
    va_start(ap, fmt);
    vformat(&s, fmt, ap);
    va_end(ap);

    sink_puts(&s, "\n");

    for (;;)
        ;
}
