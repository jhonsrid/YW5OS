/*
 * vga_text.c - VGA text-mode console at physical 0xB8000.
 *
 * After BIOS POST every PC-compatible leaves the video card in mode
 * 3 (80x25 colour text) with the character buffer live at physical
 * 0xB8000. We write to it directly with zero setup and characters
 * appear immediately — no font, no LFB. This is the kernel's only
 * console output path; printf.c and console.c both feed
 * vga_text_putc.
 *
 * Format of each cell (two bytes):
 *   byte 0 = character code
 *   byte 1 = attribute (bits 0..3 fg, bits 4..6 bg, bit 7 blink/intensity)
 *
 * Cursor: the standard VGA hardware cursor blinks at a fixed rate
 * with no documented way to turn the blink off, so we use a
 * SOFTWARE cursor instead — disable the hardware cursor at boot,
 * then on every position change we save the cell currently under
 * the cursor, write an inverted-attribute version on top, and
 * restore the saved cell when the cursor moves on. The result is a
 * static, non-blinking block cursor.
 */

#include "types.h"
#include "x86.h"

#define VGA_COLS        80
#define VGA_ROWS        25

#define VGA_TEXT_KVA    ((volatile uint16 *)0xC00B8000u)

#define VGA_ATTR        0x07u    /* light grey on black */

static uint32 cur_col;
static uint32 cur_row;

/* Software cursor state. cell_under_cursor holds the cell value
 * that was at (cursor_col, cursor_row) before we drew the inverted
 * cursor on top, so we can restore it when the cursor moves. */
static uint32 cursor_col;
static uint32 cursor_row;
static uint16 cell_under_cursor;
static int    cursor_drawn;

/* Swap the foreground and background nibbles of a VGA attribute
 * byte to produce an inverse-video version. Bits 0..3 are fg,
 * bits 4..6 are bg, bit 7 is blink/intensity (left alone). */
static inline uint8 invert_attr(uint8 attr)
{
    return (uint8)(((attr & 0x07) << 4) |
                   ((attr & 0x70) >> 4) |
                    (attr & 0x88));
}

static void cursor_erase(void)
{
    if (!cursor_drawn) return;
    VGA_TEXT_KVA[cursor_row * VGA_COLS + cursor_col] = cell_under_cursor;
    cursor_drawn = 0;
}

static void cursor_draw(void)
{
    cursor_col = cur_col;
    cursor_row = cur_row;
    uint32 idx = cursor_row * VGA_COLS + cursor_col;
    uint16 cell = VGA_TEXT_KVA[idx];
    cell_under_cursor = cell;
    uint8 ch   = (uint8)(cell & 0xFF);
    uint8 attr = (uint8)((cell >> 8) & 0xFF);
    VGA_TEXT_KVA[idx] = (uint16)((invert_attr(attr) << 8) | ch);
    cursor_drawn = 1;
}

static void vga_scroll(void)
{
    volatile uint16 *buf = VGA_TEXT_KVA;
    /* Shift rows 1..ROWS-1 up one line. */
    for (uint32 y = 1; y < VGA_ROWS; y++)
        for (uint32 x = 0; x < VGA_COLS; x++)
            buf[(y - 1) * VGA_COLS + x] = buf[y * VGA_COLS + x];
    /* Blank the new bottom row. */
    for (uint32 x = 0; x < VGA_COLS; x++)
        buf[(VGA_ROWS - 1) * VGA_COLS + x] = (VGA_ATTR << 8) | ' ';
    cur_row = VGA_ROWS - 1;
}

void vga_text_clear(void)
{
    volatile uint16 *buf = VGA_TEXT_KVA;
    for (uint32 i = 0; i < VGA_COLS * VGA_ROWS; i++)
        buf[i] = (VGA_ATTR << 8) | ' ';
    cur_col = 0;
    cur_row = 0;
    cursor_drawn = 0;
    cursor_draw();
}

/* Disable the hardware text-mode cursor by setting bit 5 of CR0A
 * (Cursor Start) — the "cursor disable" bit. We rely on the
 * software cursor above instead. Called once at boot, BEFORE
 * vga_save_text_state(), so any subsequent restore from Mode X
 * also leaves the hardware cursor disabled. */
void vga_text_disable_hw_cursor(void)
{
    outb(0x3D4, 0x0A);
    outb(0x3D5, 0x20);    /* bit 5 = cursor disable */
}

/* Internal: write one character without touching the software cursor.
 * Handles \f via clear (which redraws the cursor itself, so callers
 * must bail out cleanly afterwards). All other characters mutate the
 * buffer/position only. The caller is responsible for bracketing
 * runs of these calls with cursor_erase / cursor_draw so the cursor
 * doesn't flicker across each character. */
static void putc_raw(int c)
{
    volatile uint16 *buf = VGA_TEXT_KVA;

    if (c == '\r') {
        cur_col = 0;
    } else if (c == '\n') {
        cur_col = 0;
        cur_row++;
    } else if (c == '\b') {
        if (cur_col > 0) {
            cur_col--;
            buf[cur_row * VGA_COLS + cur_col] = (VGA_ATTR << 8) | ' ';
        }
    } else {
        /* Everything else is rendered as a CP437 glyph straight from
           the BIOS-provided VGA character ROM. That covers printable
           ASCII (0x20..0x7E), the rubout cell at 0x7F, and the full
           upper half (0x80..0xFF) used for box-drawing, accents, and
           the smiley/heart/etc. low-byte glyphs (0x01..0x07,
           0x0B, 0x0E..0x1F). The four explicit control bytes
           handled above (\b \n \r \f) are filtered out before
           reaching here. */
        buf[cur_row * VGA_COLS + cur_col] = (VGA_ATTR << 8) | (unsigned char)c;
        cur_col++;
        if (cur_col >= VGA_COLS) {
            cur_col = 0;
            cur_row++;
        }
    }

    if (cur_row >= VGA_ROWS)
        vga_scroll();
}

void vga_text_putc(int c)
{
    if (c == '\f') {
        /* Form feed: clear and home. vga_text_clear handles the
           cursor itself, so no erase/redraw bracket needed. */
        vga_text_clear();
        return;
    }
    cursor_erase();
    putc_raw(c);
    cursor_draw();
}

/* Batch write: erase the cursor once, write the whole run, draw the
 * cursor once at the end. consolewrite uses this for any multi-byte
 * console write so the cursor doesn't visibly fly across the line
 * during a printf. \f inside a batch still works — putc_raw skips it,
 * so we honour it inline by closing the current batch, doing the
 * clear, and reopening it. */
void vga_text_write(const char *s, int n)
{
    cursor_erase();
    for (int i = 0; i < n; i++) {
        if (s[i] == '\f') {
            cursor_draw();
            vga_text_clear();
            cursor_erase();
            continue;
        }
        putc_raw((unsigned char)s[i]);
    }
    cursor_draw();
}
