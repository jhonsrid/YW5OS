/*
 * console.c - Line-buffered console
 *
 * Input: PS/2 keyboard interrupts feed console_intr().
 *        Special keys: backspace, Ctrl-U (kill line), Ctrl-D (EOF).
 *        Reader sleeps until a full line (or EOF) is available.
 *
 * Output: VGA text mode at 0xB8000.
 */

#include "types.h"
#include "x86.h"
#include "fs.h"
#include "file.h"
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
    int    want_releases;   /* opt-in: emit 0xFE,seq for key-up */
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
        vga_text_putc('\b');
        return;
    }
    vga_text_putc(c);
}

int consolewrite(int user, char *src, int n)
{
    (void)user;
    vga_text_write(src, n);
    return n;
}

int consoleread(int user, char *dst, int n)
{
    (void)user;
    cons.rawmode = 0;

    /* If a foreground process has been established (console_fg_pid != 0)
       and the caller is NOT it, return 0 (EOF) immediately. This
       prevents background processes from blocking on console input
       forever -- they just see end-of-file and exit, freeing their
       memory. Similar to Unix SIGTTIN but without signals. */
    if (console_fg_pid > 0 && curproc && curproc->pid != console_fg_pid)
        return 0;

    if (curproc)
        console_fg_pid = curproc->pid;
    int target = n;

    while (n > 0) {
        while (cons.r == cons.w) {
            if (curproc && (curproc->killed || curproc->pending_sig))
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
    if (curproc) {
        if (console_fg_pid != curproc->pid)
            cons.want_releases = 0;     /* new owner -- opts in if it wants */
        console_fg_pid = curproc->pid;
    }
    /* Bail out on a pending signal before consuming any input --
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
    /* Zero-extend: cons.buf is char[], which is signed on this
       toolchain. Without the cast, a 0xFE / 0xFF byte returns as
       -1 / -2, indistinguishable from the "no input" / signal
       sentinels callers test for. */
    int c = (unsigned char)cons.buf[cons.r % INPUT_BUF];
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
    if (curproc) {
        if (console_fg_pid != curproc->pid)
            cons.want_releases = 0;
        console_fg_pid = curproc->pid;
    }
    if (cons.r == cons.e)
        return -1;
    int c = (unsigned char)cons.buf[cons.r % INPUT_BUF];
    cons.r++;
    if (cons.w < cons.r)
        cons.w = cons.r;
    return c;
}

/* Push a key-release event into the raw input stream as the
   marker byte 0xFE followed by exactly the byte sequence the
   matching press would have emitted (a single byte for ASCII
   keys, "ESC [ X" for arrow keys, etc.). The consumer reads 0xFE
   as "next key sequence is a release". No-op unless the current
   reader has opted in via console_want_releases(1) -- the shell
   uses rawmode for line editing too but doesn't understand 0xFE,
   so emitting unconditionally would let release bytes (notably
   '\n' from Enter-up) get reinterpreted as fresh keypresses. */
void console_intr_release(const char *seq)
{
    if (!cons.want_releases) return;
    int n = 1;
    for (const char *p = seq; *p; p++) n++;
    if (cons.e - cons.r + n > INPUT_BUF) return;
    cons.buf[cons.e++ % INPUT_BUF] = 0xFE;
    for (const char *p = seq; *p; p++)
        cons.buf[cons.e++ % INPUT_BUF] = (unsigned char)*p;
    wakeup(&cons.r);
}

/* Opt-in for full key-up event delivery. Flag persists for the
   calling process: it gets cleared automatically when foreground
   ownership transfers to a different PID, so callers don't have 
   to remember to restore the default. */
void console_want_releases(int on)
{
    cons.want_releases = on ? 1 : 0;
}

void console_intr(int c)
{
    if (cons.rawmode) {
        if (c == C('C')) {
            /* Route to whoever last called into the console reader,
               not to whatever's running on the CPU at IRQ time --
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
