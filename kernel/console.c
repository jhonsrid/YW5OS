/*
 * console.c - Console device with IRQ-driven input
 *
 * Input: UART RX interrupt fills a line buffer.
 *        Special keys: backspace, Ctrl-U (kill line), Ctrl-D (EOF).
 *        Reader sleeps until a full line (or EOF) is available.
 *
 * Output: Direct UART write.
 */

#include "types.h"
#include "fs.h"
#include "file.h"
#include "uart.h"
#include "fb.h"
#include "proc.h"
#include "printf.h"
#include "proc.h"
#include "arm.h"

#define INPUT_BUF 128
#define BACKSPACE 0x08
#define C(x) ((x) - '@')  /* Ctrl-x */

static struct {
    char buf[INPUT_BUF];
    uint32 r;   /* Read index */
    uint32 w;   /* Write index (completed lines) */
    uint32 e;   /* Edit index (current typing position) */
    int rawmode;/* If set, skip line editing — buffer all chars as-is */
} cons;

static void consputc(int c)
{
    if (c == BACKSPACE) {
        uart_putc('\b');
        uart_putc(' ');
        uart_putc('\b');
    } else {
        if (c == '\n')
            uart_putc('\r');
        uart_putc(c);
    }
}

/*
 * consolewrite - Write to console (UART output).
 *                Called via devsw[CONSOLE].write.
 */
int consolewrite(int user, char *src, int n)
{
    (void)user;
    for (int i = 0; i < n; i++) {
        if (src[i] == '\f') {
            fb_putc('\f');  /* Clear framebuffer only, don't send to UART */
            continue;
        }
        if (src[i] == '\n')
            uart_putc('\r');
        uart_putc(src[i]);
    }
    return n;
}

/*
 * consoleread - Read from console input buffer.
 *               Blocks until a complete line is available.
 *               Called via devsw[CONSOLE].read.
 */
int consoleread(int user, char *dst, int n)
{
    (void)user;
    cons.rawmode = 0;
    int target = n;

    while (n > 0) {
        /* Wait for input */
        while (cons.r == cons.w) {
            if (curproc->killed)
                return -1;
            sleep(&cons.r);
        }

        int c = cons.buf[cons.r++ % INPUT_BUF];

        if (c == C('D')) {
            /* EOF — if we've read some data, return it;
               otherwise return 0 (end of file) */
            if (n < target)
                cons.r--;  /* Push back so next read sees EOF */
            break;
        }

        *dst++ = c;
        n--;

        if (c == '\n')
            break;
    }

    return target - n;
}

/*
 * console_readraw - Read one character without line buffering.
 *                   Returns the character, or -1 if killed.
 *                   Advances cons.r by one so line-buffered readers skip this char.
 */
int console_readraw(void)
{
    cons.rawmode = 1;
    /* Wait for a character beyond what we've already read */
    while (cons.r == cons.e) {
        if (curproc->killed)
            return -1;
        sleep(&cons.r);
    }

    int c = cons.buf[cons.r % INPUT_BUF];
    cons.r++;
    /* Keep w in sync so consoleread doesn't see partial lines */
    if (cons.w < cons.r)
        cons.w = cons.r;

    return c;
}

/*
 * consoleintr - Handle a character from the UART interrupt.
 *               Called from irq_handler when UART RX data is available.
 */
void consoleintr(int c)
{
    /*
     * Raw mode: buffer everything as-is, no echo, no line editing.
     * The user-space readline handles echo and editing.
     */
    if (cons.rawmode) {
        if (c == C('C')) {
            if (curproc && curproc->pid > 1)
                sendsig(curproc->pid, SIGINT);
            return;
        }
        if (c != 0 && cons.e - cons.r < INPUT_BUF) {
            cons.buf[cons.e++ % INPUT_BUF] = c;
            wakeup(&cons.r);
        }
        return;
    }

    /* Line-buffered mode: kernel handles echo and editing */
    switch (c) {
    case C('C'):
        consputc('^');
        consputc('C');
        consputc('\n');
        if (curproc && curproc->pid > 1)
            sendsig(curproc->pid, SIGINT);
        break;

    case C('U'):
        while (cons.e != cons.w &&
               cons.buf[(cons.e - 1) % INPUT_BUF] != '\n') {
            cons.e--;
            consputc(BACKSPACE);
        }
        break;

    case C('H'):
    case 0x7F:
        if (cons.e != cons.w) {
            cons.e--;
            consputc(BACKSPACE);
        }
        break;

    case C('D'):
        if (cons.e - cons.r < INPUT_BUF) {
            cons.buf[cons.e++ % INPUT_BUF] = C('D');
            cons.w = cons.e;
            wakeup(&cons.r);
        }
        break;

    default:
        if (c != 0 && cons.e - cons.r < INPUT_BUF) {
            c = (c == '\r') ? '\n' : c;
            consputc(c);
            cons.buf[cons.e++ % INPUT_BUF] = c;
            if (c == '\n')
                cons.w = cons.e;
            wakeup(&cons.r);
        }
        break;
    }
}

/* /dev/null — reads return 0 (EOF), writes succeed silently */
static int nullread(int user, char *dst, int n)
{
    (void)user; (void)dst; (void)n;
    return 0;
}

static int nullwrite(int user, char *src, int n)
{
    (void)user; (void)src;
    return n;
}

/* /dev/zero — reads return zeroes, writes succeed silently */
static int zeroread(int user, char *dst, int n)
{
    (void)user;
    for (int i = 0; i < n; i++)
        dst[i] = 0;
    return n;
}

/*
 * consoleinit - Register console, null, and zero devices.
 */
void consoleinit(void)
{
    cons.r = cons.w = cons.e = 0;
    devsw[CONSOLE].read = consoleread;
    devsw[CONSOLE].write = consolewrite;
    devsw[DEV_NULL].read = nullread;
    devsw[DEV_NULL].write = nullwrite;
    devsw[DEV_ZERO].read = zeroread;
    devsw[DEV_ZERO].write = nullwrite;
}
