/*
 * kbd.c - i8042 PS/2 keyboard driver
 *
 * IRQ1 fires whenever the controller has a byte for us. We read it from
 * port 0x60 and translate set-1 scancodes into ASCII / control chars,
 * which we then push into the console input buffer.
 *
 * Modifier state (shift / ctrl / caps lock) is tracked locally.
 */

#include "types.h"
#include "x86.h"
#include "kbd.h"
#include "pic.h"
#include "console.h"

#define KBD_DATA   0x60
#define KBD_STATUS 0x64

#define KBD_OBF    0x01     /* output buffer full */

/* Modifier flags */
#define SHIFT  (1 << 0)
#define CTL    (1 << 1)
#define ALT    (1 << 2)
#define CAPS   (1 << 3)

/* Scancode set 1 -> ASCII, no shift */
static const char map_normal[128] = {
    0,    27,   '1',  '2',  '3',  '4',  '5',  '6',
    '7',  '8',  '9',  '0',  '-',  '=',  '\b', '\t',
    'q',  'w',  'e',  'r',  't',  'y',  'u',  'i',
    'o',  'p',  '[',  ']',  '\n', 0,    'a',  's',
    'd',  'f',  'g',  'h',  'j',  'k',  'l',  ';',
    '\'', '`',  0,    '\\', 'z',  'x',  'c',  'v',
    'b',  'n',  'm',  ',',  '.',  '/',  0,    '*',
    0,    ' ',  0,
};

/* Scancode set 1 -> ASCII, shifted */
static const char map_shift[128] = {
    0,    27,   '!',  '@',  '#',  '$',  '%',  '^',
    '&',  '*',  '(',  ')',  '_',  '+',  '\b', '\t',
    'Q',  'W',  'E',  'R',  'T',  'Y',  'U',  'I',
    'O',  'P',  '{',  '}',  '\n', 0,    'A',  'S',
    'D',  'F',  'G',  'H',  'J',  'K',  'L',  ':',
    '"',  '~',  0,    '|',  'Z',  'X',  'C',  'V',
    'B',  'N',  'M',  '<',  '>',  '?',  0,    '*',
    0,    ' ',  0,
};

static uint8 mods;

/* Tracks whether the previous byte from the controller was 0xE0,
 * the prefix the keyboard sends before extended-set scancodes
 * (arrow keys, home/end, insert/delete, right-side ctrl, etc.). */
static int e0_pending;

/* Wait until controller can accept a host->kbd command, then send it. */
static void kbd_send(uint8 b)
{
    /* Bit 1 of status (input buffer full) must be clear before we
       can write to data port. Bounded so a stuck/missing keyboard
       can't hang boot. */
    for (int i = 0; i < 100000 && (inb(KBD_STATUS) & 0x02); i++) { }
    outb(KBD_DATA, b);
}

void kbd_init(void)
{
    /* Drain anything still in the controller's output buffer. */
    while (inb(KBD_STATUS) & KBD_OBF)
        (void)inb(KBD_DATA);

    /* Set typematic rate to fastest (delay 250 ms, repeat 30 Hz)
       so apps that infer key-up from byte cadence don't see a 500
       ms dead spot between the press and the first repeat. Command
       0xF3 takes one data byte: bits 6..5 = delay (00=250 ms),
       bits 4..0 = rate (00000=30 Hz). 0x00 = both fastest. We read
       back the controller's ACK (0xFA) to keep the protocol in
       sync, but tolerate any response so a keyboard-less boot
       doesn't stall here. */
    kbd_send(0xF3);
    for (int i = 0; i < 100000 && !(inb(KBD_STATUS) & KBD_OBF); i++) { }
    if (inb(KBD_STATUS) & KBD_OBF) (void)inb(KBD_DATA);
    kbd_send(0x00);
    for (int i = 0; i < 100000 && !(inb(KBD_STATUS) & KBD_OBF); i++) { }
    if (inb(KBD_STATUS) & KBD_OBF) (void)inb(KBD_DATA);

    pic_unmask(1);                       /* IRQ1 = keyboard */
}

/* Push an ANSI escape sequence (e.g. "\x1b[A" for up arrow) into
 * the console one byte at a time. The shell's readline() in
 * bin/sh.c knows to parse these. */
static void push_escape(const char *seq)
{
    while (*seq)
        console_intr((unsigned char)*seq++);
}

static int alt_used;

void kbd_intr(void)
{
    if (!(inb(KBD_STATUS) & KBD_OBF))
        return;
    uint8 sc = inb(KBD_DATA);

    /* 0xE0 is the prefix byte for an extended scancode -- the next
     * byte we read identifies the actual key. We don't have a real
     * state machine, just a one-shot flag. 0xE1 (used for Pause)
     * is ignored. */
    if (sc == 0xE0) {
        e0_pending = 1;
        return;
    }

    int release = sc & 0x80;
    uint8 code  = sc & 0x7F;

    /* Extended-set keys (E0 prefix). Translate the ones we care
     * about into ANSI escape sequences and push to the console.
     * Modifier-state isn't tracked for these -- Shift+Up still
     * sends plain Up, which is fine for the current shell.
     * Releases emit the same sequence prefixed by a 0xFE release
     * marker (rawmode only) so multi-key apps can track real edges. */
    if (e0_pending) {
        e0_pending = 0;
        const char *seq = 0;
        switch (code) {
        case 0x48: seq = "\x1b[A";  break;   /* Up arrow      */
        case 0x50: seq = "\x1b[B";  break;   /* Down arrow    */
        case 0x4D: seq = "\x1b[C";  break;   /* Right arrow   */
        case 0x4B: seq = "\x1b[D";  break;   /* Left arrow    */
        case 0x47: seq = "\x1b[H";  break;   /* Home          */
        case 0x4F: seq = "\x1b[F";  break;   /* End           */
        case 0x53: seq = "\x1b[3~"; break;   /* Delete        */
        case 0x49: seq = "\x1b[5~"; break;   /* Page Up       */
        case 0x51: seq = "\x1b[6~"; break;   /* Page Down     */
        }
        if (seq) {
            if (release)
                console_intr_release(seq);
            else
                push_escape(seq);
        }
        return;
    }

    /* Modifier keys */
    switch (code) {
    case 0x2A: case 0x36:                /* L/R shift */
        if (release) mods &= ~SHIFT;
        else         mods |=  SHIFT;
        return;
    case 0x1D:                           /* Ctrl */
        if (release) mods &= ~CTL;
        else         mods |=  CTL;
        return;
    case 0x38:                           /* Alt */
        if (release) {
            if (mods & ALT) {
                mods &= ~ALT;
                if (!alt_used)
                    console_intr(0x1B); /* bare Alt → ESC */
            }
        } else {
            mods |= ALT;
            alt_used = 0;
        }
        return;
    case 0x3A:                           /* Caps lock */
        if (!release)
            mods ^= CAPS;
        return;
    }

    char c = (mods & SHIFT) ? map_shift[code] : map_normal[code];
    if (c == 0)
        return;

    /* Caps lock toggles letters. */
    if ((mods & CAPS) && c >= 'a' && c <= 'z')
        c = c - 'a' + 'A';
    else if ((mods & CAPS) && c >= 'A' && c <= 'Z')
        c = c - 'A' + 'a';

    /* Ctrl + letter -> control character. */
    if ((mods & CTL) && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
        c = (c & 0x1F);

    if (release) {
        /* Emit "0xFE,c" so rawmode consumers (with kbd_releases(1)
           opted in) see release events. The cooked shell, which
           would treat the release byte as a duplicate keypress,
           is shielded by the want_releases gate inside the helper.
           The Alt-prefix ESC isn't replayed */
        char seq[2] = { c, 0 };
        console_intr_release(seq);
        return;
    }

    /* Alt + key -> ESC prefix (matches terminal convention). */
    if ((mods & ALT) && c >= 0x20) {
        console_intr(0x1B);
        alt_used = 1;
    }

    console_intr(c);
}
