/*
 * printf.c - Minimal printf for kernel use
 *
 * Supports: %d, %u, %x, %p, %s, %c, %%
 * No width/precision/padding (keep it simple for now).
 */

#include "types.h"
#include "uart.h"
#include "printf.h"
#include "bga.h"

typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

extern void vga_text_putc(int c);   /* vga_text.c — always works */

/* Output one character to every kernel console:
 *   - UART, for host-side capture (when 86Box COM1 is routed)
 *   - VGA text mode at 0xB8000, guaranteed-on after BIOS POST
 *   - Graphical framebuffer text console, after fb_console_init runs
 * The VGA and framebuffer sinks are both no-ops early in boot (the
 * VGA buffer is just live memory, and fb_putc guards on fb_kva_ptr),
 * so calling all three from the first printf is safe. */
static void kputc(int c)
{
    uart_putc((char)c);
    vga_text_putc(c);
    fb_putc(c);
}

static void kputs(const char *s)
{
    for (; *s; s++) {
        if (*s == '\n')
            kputc('\r');
        kputc(*s);
    }
}

static void print_uint(uint32 val, int base)
{
    char buf[12];  /* max 10 digits for uint32 + sign + null */
    int i = 0;

    if (val == 0) {
        kputc('0');
        return;
    }

    while (val > 0) {
        uint32 d = val % base;
        buf[i++] = d < 10 ? '0' + d : 'a' + (d - 10);
        val /= base;
    }

    while (--i >= 0)
        kputc(buf[i]);
}

static void print_int(int32 val)
{
    if (val < 0) {
        kputc('-');
        /* Handle INT_MIN carefully */
        print_uint((uint32)(-(val + 1)) + 1, 10);
    } else {
        print_uint((uint32)val, 10);
    }
}

void printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);

    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            if (*fmt == '\n')
                kputc('\r');
            kputc(*fmt);
            continue;
        }

        fmt++;
        switch (*fmt) {
        case 'd':
            print_int(va_arg(ap, int32));
            break;
        case 'u':
            print_uint(va_arg(ap, uint32), 10);
            break;
        case 'x':
            print_uint(va_arg(ap, uint32), 16);
            break;
        case 'p':
            kputs("0x");
            print_uint(va_arg(ap, uint32), 16);
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            kputs(s ? s : "(null)");
            break;
        }
        case 'c':
            kputc((char)va_arg(ap, int));
            break;
        case '%':
            kputc('%');
            break;
        case '\0':
            goto done;
        default:
            kputc('%');
            kputc(*fmt);
            break;
        }
    }
done:
    va_end(ap);
}

void panic(const char *fmt, ...)
{
    kputs("PANIC: ");

    va_list ap;
    va_start(ap, fmt);

    /* Reuse printf logic — just print the message */
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            if (*fmt == '\n')
                kputc('\r');
            kputc(*fmt);
            continue;
        }
        fmt++;
        switch (*fmt) {
        case 'd': print_int(va_arg(ap, int32)); break;
        case 'u': print_uint(va_arg(ap, uint32), 10); break;
        case 'x': print_uint(va_arg(ap, uint32), 16); break;
        case 's': { const char *s = va_arg(ap, const char *); kputs(s ? s : "(null)"); break; }
        default: kputc('%'); kputc(*fmt); break;
        }
    }

    va_end(ap);
    kputs("\n");

    for (;;)
        ;
}
