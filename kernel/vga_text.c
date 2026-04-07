/*
 * vga_text.c - Minimal VGA text-mode console at physical 0xB8000.
 *
 * After BIOS POST, every PC-compatible leaves the video card in
 * mode 3 (80x25 colour text) with the character buffer live at
 * physical 0xB8000. We can write to it directly with zero setup
 * and the characters appear immediately — no VBE mode-set, no
 * linear framebuffer, no font rasterisation. That makes this the
 * most reliable "something on the screen" path we have, and it
 * doubles as a debug console that works before (or instead of)
 * the graphical framebuffer console in bga.c.
 *
 * This is a SECONDARY output. kputc in printf.c calls both
 * uart_putc and fb_putc already; we add vga_text_putc to that
 * list so boot messages always land here as well. The graphical
 * framebuffer in bga.c is untouched — if/when VBE works and
 * fb_console_init runs, the framebuffer text console becomes the
 * "pretty" output while this remains a no-op-to-init safety net.
 *
 * Format of the VGA text buffer: each cell is two bytes,
 *   byte 0 = ASCII character
 *   byte 1 = attribute (low nibble fg, high nibble bg)
 * 80 columns x 25 rows = 4000 bytes total.
 */

#include "types.h"
#include "x86.h"

#define VGA_COLS        80
#define VGA_ROWS        25

/* Kernel virtual address of the VGA text buffer. The kernel high
 * half has PA [0, PHYSTOP) direct-mapped at VA [KERNBASE, ...),
 * so 0xB8000 shows up at 0xC00B8000. This is set up by vm_init
 * before anything tries to print, so vga_text_putc is safe from
 * the very first printf. */
#define VGA_TEXT_KVA    ((volatile uint16 *)0xC00B8000u)

/* Default attribute: light grey on black, matching the BIOS. */
#define VGA_ATTR        0x07u

static uint32 cur_col;
static uint32 cur_row;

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

/* Move the VGA hardware cursor via the CRTC index/data registers
 * so there's a visible blinking marker at the write position.
 * Optional — the text still appears even if this is skipped. */
static void vga_move_cursor(void)
{
    uint16 pos = (uint16)(cur_row * VGA_COLS + cur_col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8)((pos >> 8) & 0xFF));
}

void vga_text_clear(void)
{
    volatile uint16 *buf = VGA_TEXT_KVA;
    for (uint32 i = 0; i < VGA_COLS * VGA_ROWS; i++)
        buf[i] = (VGA_ATTR << 8) | ' ';
    cur_col = 0;
    cur_row = 0;
    vga_move_cursor();
}

void vga_text_putc(int c)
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
    } else if ((unsigned char)c >= 0x20 && (unsigned char)c < 0x7F) {
        buf[cur_row * VGA_COLS + cur_col] = (VGA_ATTR << 8) | (unsigned char)c;
        cur_col++;
        if (cur_col >= VGA_COLS) {
            cur_col = 0;
            cur_row++;
        }
    }

    if (cur_row >= VGA_ROWS)
        vga_scroll();

    vga_move_cursor();
}
