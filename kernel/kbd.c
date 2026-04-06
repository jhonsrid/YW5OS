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

void kbd_init(void)
{
    /* Drain anything still in the controller's output buffer. */
    while (inb(KBD_STATUS) & KBD_OBF)
        (void)inb(KBD_DATA);

    pic_unmask(1);                       /* IRQ1 = keyboard */
}

void kbd_intr(void)
{
    if (!(inb(KBD_STATUS) & KBD_OBF))
        return;
    uint8 sc = inb(KBD_DATA);

    int release = sc & 0x80;
    uint8 code  = sc & 0x7F;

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
        if (release) mods &= ~ALT;
        else         mods |=  ALT;
        return;
    case 0x3A:                           /* Caps lock */
        if (!release)
            mods ^= CAPS;
        return;
    }

    if (release)
        return;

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

    console_intr(c);
}
