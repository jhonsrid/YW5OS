/*
 * printf.c - Minimal printf for kernel use
 *
 * Supports: %d, %u, %x, %p, %s, %c, %%
 * No width/precision/padding (keep it simple for now).
 */

#include "types.h"
#include "uart.h"
#include "printf.h"

/* ARM variadic args — use built-in compiler support */
typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

static void print_uint(uint32 val, int base)
{
    char buf[12];  /* max 10 digits for uint32 + sign + null */
    int i = 0;

    if (val == 0) {
        uart_putc('0');
        return;
    }

    while (val > 0) {
        uint32 d = val % base;
        buf[i++] = d < 10 ? '0' + d : 'a' + (d - 10);
        val /= base;
    }

    while (--i >= 0)
        uart_putc(buf[i]);
}

static void print_int(int32 val)
{
    if (val < 0) {
        uart_putc('-');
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
                uart_putc('\r');
            uart_putc(*fmt);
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
            uart_puts("0x");
            print_uint(va_arg(ap, uint32), 16);
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            uart_puts(s ? s : "(null)");
            break;
        }
        case 'c':
            uart_putc((char)va_arg(ap, int));
            break;
        case '%':
            uart_putc('%');
            break;
        case '\0':
            goto done;
        default:
            uart_putc('%');
            uart_putc(*fmt);
            break;
        }
    }
done:
    va_end(ap);
}

void panic(const char *fmt, ...)
{
    uart_puts("PANIC: ");

    va_list ap;
    va_start(ap, fmt);

    /* Reuse printf logic — just print the message */
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            if (*fmt == '\n')
                uart_putc('\r');
            uart_putc(*fmt);
            continue;
        }
        fmt++;
        switch (*fmt) {
        case 'd': print_int(va_arg(ap, int32)); break;
        case 'u': print_uint(va_arg(ap, uint32), 10); break;
        case 'x': print_uint(va_arg(ap, uint32), 16); break;
        case 's': { const char *s = va_arg(ap, const char *); uart_puts(s ? s : "(null)"); break; }
        default: uart_putc('%'); uart_putc(*fmt); break;
        }
    }

    va_end(ap);
    uart_puts("\n");

    for (;;)
        ;
}
