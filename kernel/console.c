/*
 * console.c - Line-buffered console (full version)
 *
 * Input: PS/2 + UART RX interrupts feed console_intr().
 *        Special keys: backspace, Ctrl-U (kill line), Ctrl-D (EOF).
 *        Reader sleeps until a full line (or EOF) is available.
 *
 * Output: direct UART write.
 */

#include "types.h"
#include "x86.h"
#include "fs.h"
#include "file.h"
#include "uart.h"
#include "proc.h"
#include "printf.h"

#define INPUT_BUF 256
#define BACKSPACE 0x08
#define C(x) ((x) - '@')

static struct {
    char buf[INPUT_BUF];
    uint32 r;
    uint32 w;
    uint32 e;
    int    rawmode;
} cons;

/* PID of the foreground process for routing terminal signals. The
 * kernel's stand-in for POSIX process groups: this is whoever Ctrl-C
 * should signal. Set automatically by the console reader entry points
 * (so any process that does a console read becomes the foreground)
 * AND explicitly via the setfgpid syscall (so the shell can claim a
 * child as foreground for programs like bounce that never read the
 * console). The shell reclaims foreground itself on its next read. */
static int console_fg_pid;

void console_set_fg(int pid)
{
    console_fg_pid = pid;
}

extern void vga_text_putc(int c);              /* kernel/vga_text.c */
extern void vga_text_write(const char *s, int n);

static void consputc(int c)
{
    if (c == BACKSPACE) {
        uart_putc('\b'); uart_putc(' '); uart_putc('\b');
        vga_text_putc('\b');
        return;
    }
    if (c == '\n')
        uart_putc('\r');
    uart_putc((char)c);
    vga_text_putc(c);
}

int consolewrite(int user, char *src, int n)
{
    (void)user;
    /* UART is per-byte (with \r before \n) — terminal handles its
     * own redraw, no flicker concern there. VGA goes via the batch
     * write so the software cursor only erases/redraws once per
     * console write instead of once per character. */
    for (int i = 0; i < n; i++) {
        char c = src[i];
        if (c == '\n')
            uart_putc('\r');
        uart_putc(c);
    }
    vga_text_write(src, n);
    return n;
}

int consoleread(int user, char *dst, int n)
{
    (void)user;
    cons.rawmode = 0;
    if (curproc)
        console_fg_pid = curproc->pid;
    int target = n;

    while (n > 0) {
        while (cons.r == cons.w) {
            if (curproc && curproc->killed)
                return -1;
            sleep(&cons.r);
        }

        int c = cons.buf[cons.r++ % INPUT_BUF];

        if (c == C('D')) {
            if (n < target)
                cons.r--;
            break;
        }

        *dst++ = c;
        n--;

        if (c == '\n')
            break;
    }

    return target - n;
}

int console_readraw(void)
{
    cons.rawmode = 1;
    if (curproc)
        console_fg_pid = curproc->pid;
    /* Bail out on a pending signal before consuming any input —
       sendsig flips the proc back to RUNNABLE but doesn't wake the
       channel, so without this the loop would re-sleep and then
       consume the very next byte that arrives, effectively eating
       a character on Ctrl-C immediately followed by typing. */
    while (cons.r == cons.e) {
        if (curproc && (curproc->killed || curproc->pending_sig))
            return -1;
        sleep(&cons.r);
    }
    if (curproc && (curproc->killed || curproc->pending_sig))
        return -1;
    int c = cons.buf[cons.r % INPUT_BUF];
    cons.r++;
    if (cons.w < cons.r)
        cons.w = cons.r;
    return c;
}

/* Non-blocking variant: returns -1 if no input is available right now,
 * otherwise consumes and returns one byte. Sets rawmode like the
 * blocking variant so subsequent reads stay raw. */
int console_readraw_nb(void)
{
    cons.rawmode = 1;
    if (curproc)
        console_fg_pid = curproc->pid;
    if (cons.r == cons.e)
        return -1;
    int c = cons.buf[cons.r % INPUT_BUF];
    cons.r++;
    if (cons.w < cons.r)
        cons.w = cons.r;
    return c;
}

void console_intr(int c)
{
    if (cons.rawmode) {
        if (c == C('C')) {
            /* Route to whoever last called into the console reader,
               not to whatever's running on the CPU at IRQ time —
               the foreground process is almost always asleep in
               console_readraw, not curproc. */
            if (console_fg_pid > 1)
                sendsig(console_fg_pid, SIGINT);
            return;
        }
        if (c != 0 && cons.e - cons.r < INPUT_BUF) {
            cons.buf[cons.e++ % INPUT_BUF] = c;
            wakeup(&cons.r);
        }
        return;
    }

    switch (c) {
    case C('C'):
        consputc('^');
        consputc('C');
        consputc('\n');
        if (console_fg_pid > 1)
            sendsig(console_fg_pid, SIGINT);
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
            cons.buf[cons.e++ % INPUT_BUF] = (char)c;
            if (c == '\n')
                cons.w = cons.e;
            wakeup(&cons.r);
        }
        break;
    }
}

/* /dev/null */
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

/* /dev/zero */
static int zeroread(int user, char *dst, int n)
{
    (void)user;
    for (int i = 0; i < n; i++)
        dst[i] = 0;
    return n;
}

void consoleinit(void)
{
    cons.r = cons.w = cons.e = 0;
    devsw[CONSOLE].read  = consoleread;
    devsw[CONSOLE].write = consolewrite;
    devsw[DEV_NULL].read  = nullread;
    devsw[DEV_NULL].write = nullwrite;
    devsw[DEV_ZERO].read  = zeroread;
    devsw[DEV_ZERO].write = nullwrite;
}
