/*
 * vga_text.c - VGA text-mode console with ANSI CSI escape sequences.
 *
 * Character buffer at physical 0xB8000 (80x25 colour text, mode 3).
 * Uses the standard VGA hardware cursor (positioned via CRTC
 * registers 0x0E/0x0F) -- no software cursor overhead.
 *
 * Supported CSI sequences (\e[...):
 *   \e[H  or \e[r;cH   cursor position (1-based, default 1;1)
 *   \e[nA/B/C/D         cursor up/down/forward/back
 *   \e[2J               clear entire screen
 *   \e[K  or \e[0K      clear from cursor to end of line
 *   \e[1K               clear from start of line to cursor
 *   \e[2K               clear entire line
 *   \e[0m               reset attributes to default
 *   \e[1m               bold (bright foreground)
 *   \e[7m               reverse video
 *   \e[30-37m           set foreground colour
 *   \e[40-47m           set background colour
 *   \e[90-97m           bright foreground colour
 *   \e[?25h / \e[?25l   show / hide cursor
 */

#include "types.h"
#include "x86.h"

#define VGA_COLS        80
#define VGA_ROWS        25

#define VGA_TEXT_KVA    ((volatile uint16 *)0xC00B8000u)

#define VGA_DEFAULT_ATTR 0x07u  /* light grey on black */

static uint32 cur_col;
static uint32 cur_row;
static uint8  cur_attr = VGA_DEFAULT_ATTR;

/* ---- Hardware cursor ------------------------------------------ */

static void hw_cursor_move(void)
{
    uint16 pos = (uint16)(cur_row * VGA_COLS + cur_col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8)((pos >> 8) & 0xFF));
}

static void hw_cursor_show(void)
{
    /* Block cursor: start scanline 0, end scanline 15. */
    outb(0x3D4, 0x0A);
    outb(0x3D5, 0x00);
    outb(0x3D4, 0x0B);
    outb(0x3D5, 0x0F);
}

static void hw_cursor_hide(void)
{
    outb(0x3D4, 0x0A);
    outb(0x3D5, 0x20);    /* bit 5 = cursor disable */
}

void vga_text_init_cursor(void)
{
    /* Called at boot -- set up a block cursor (scanlines 0-15)
       and position it at (0,0). TUI apps hide it with \e[?25l. */
    hw_cursor_show();
    hw_cursor_move();
}

/* ---- Scroll / clear ------------------------------------------- */

static void vga_scroll(void)
{
    volatile uint16 *buf = VGA_TEXT_KVA;
    for (uint32 y = 1; y < VGA_ROWS; y++)
        for (uint32 x = 0; x < VGA_COLS; x++)
            buf[(y - 1) * VGA_COLS + x] = buf[y * VGA_COLS + x];
    for (uint32 x = 0; x < VGA_COLS; x++)
        buf[(VGA_ROWS - 1) * VGA_COLS + x] = (cur_attr << 8) | ' ';
    cur_row = VGA_ROWS - 1;
}

void vga_text_clear(void)
{
    volatile uint16 *buf = VGA_TEXT_KVA;
    for (uint32 i = 0; i < VGA_COLS * VGA_ROWS; i++)
        buf[i] = (cur_attr << 8) | ' ';
    cur_col = 0;
    cur_row = 0;
    hw_cursor_move();
}

/* ---- ANSI CSI escape sequence parser -------------------------- */

static const uint8 ansi_to_vga[8] = {
    0, 4, 2, 6, 1, 5, 3, 7,
};

#define CSI_MAX_PARAMS 8

static enum { ST_NORMAL, ST_ESC, ST_CSI } esc_state;
static int  csi_params[CSI_MAX_PARAMS];
static int  csi_nparams;
static int  csi_qmark;

static void csi_reset(void)
{
    esc_state = ST_NORMAL;
    csi_nparams = 0;
    csi_qmark = 0;
}

static int csi_param(int idx, int def)
{
    if (idx >= csi_nparams || csi_params[idx] == 0)
        return def;
    return csi_params[idx];
}

static void apply_sgr(int p)
{
    if (p == 0) {
        cur_attr = VGA_DEFAULT_ATTR;
    } else if (p == 1) {
        cur_attr |= 0x08;
    } else if (p == 7) {
        cur_attr = (uint8)(((cur_attr & 0x07) << 4) |
                           ((cur_attr & 0x70) >> 4) |
                            (cur_attr & 0x88));
    } else if (p >= 30 && p <= 37) {
        cur_attr = (cur_attr & 0xF8) | ansi_to_vga[p - 30];
    } else if (p >= 40 && p <= 47) {
        cur_attr = (cur_attr & 0x8F) | (ansi_to_vga[p - 40] << 4);
    } else if (p >= 90 && p <= 97) {
        cur_attr = (cur_attr & 0xF0) | ansi_to_vga[p - 90] | 0x08;
    }
}

static void csi_dispatch(int final)
{
    volatile uint16 *buf = VGA_TEXT_KVA;

    switch (final) {
    case 'H': case 'f': {
        int row = csi_param(0, 1) - 1;
        int col = csi_param(1, 1) - 1;
        if (row < 0) row = 0;
        if (row >= VGA_ROWS) row = VGA_ROWS - 1;
        if (col < 0) col = 0;
        if (col >= VGA_COLS) col = VGA_COLS - 1;
        cur_row = (uint32)row;
        cur_col = (uint32)col;
        break;
    }
    case 'A': {
        int n = csi_param(0, 1);
        if ((int)cur_row >= n) cur_row -= n; else cur_row = 0;
        break;
    }
    case 'B': {
        int n = csi_param(0, 1);
        cur_row += n;
        if (cur_row >= VGA_ROWS) cur_row = VGA_ROWS - 1;
        break;
    }
    case 'C': {
        int n = csi_param(0, 1);
        cur_col += n;
        if (cur_col >= VGA_COLS) cur_col = VGA_COLS - 1;
        break;
    }
    case 'D': {
        int n = csi_param(0, 1);
        if ((int)cur_col >= n) cur_col -= n; else cur_col = 0;
        break;
    }
    case 'J': {
        if (csi_param(0, 0) == 2) {
            for (uint32 i = 0; i < VGA_COLS * VGA_ROWS; i++)
                buf[i] = (cur_attr << 8) | ' ';
            cur_col = 0;
            cur_row = 0;
        }
        break;
    }
    case 'K': {
        int mode = csi_param(0, 0);
        if (mode == 0) {
            for (uint32 x = cur_col; x < VGA_COLS; x++)
                buf[cur_row * VGA_COLS + x] = (cur_attr << 8) | ' ';
        } else if (mode == 1) {
            for (uint32 x = 0; x <= cur_col; x++)
                buf[cur_row * VGA_COLS + x] = (cur_attr << 8) | ' ';
        } else if (mode == 2) {
            for (uint32 x = 0; x < VGA_COLS; x++)
                buf[cur_row * VGA_COLS + x] = (cur_attr << 8) | ' ';
        }
        break;
    }
    case 'm': {
        if (csi_nparams == 0)
            apply_sgr(0);
        else
            for (int i = 0; i < csi_nparams; i++)
                apply_sgr(csi_params[i]);
        break;
    }
    case 'h':
        if (csi_qmark && csi_param(0, 0) == 25)
            hw_cursor_show();
        break;
    case 'l':
        if (csi_qmark && csi_param(0, 0) == 25)
            hw_cursor_hide();
        break;
    }
}

static int esc_feed(int c)
{
    switch (esc_state) {
    case ST_NORMAL:
        if (c == 0x1B) {
            esc_state = ST_ESC;
            return 1;
        }
        return 0;

    case ST_ESC:
        if (c == '[') {
            esc_state = ST_CSI;
            csi_nparams = 0;
            csi_qmark = 0;
            for (int i = 0; i < CSI_MAX_PARAMS; i++)
                csi_params[i] = 0;
            return 1;
        }
        esc_state = ST_NORMAL;
        return 0;

    case ST_CSI:
        if (c == '?') {
            csi_qmark = 1;
            return 1;
        }
        if (c >= '0' && c <= '9') {
            if (csi_nparams == 0)
                csi_nparams = 1;
            csi_params[csi_nparams - 1] =
                csi_params[csi_nparams - 1] * 10 + (c - '0');
            return 1;
        }
        if (c == ';') {
            if (csi_nparams < CSI_MAX_PARAMS)
                csi_nparams++;
            return 1;
        }
        if (c >= 0x40 && c <= 0x7E) {
            csi_dispatch(c);
            csi_reset();
            return 1;
        }
        csi_reset();
        return 0;

    default:
        csi_reset();
        return 0;
    }
}

/* ---- Character output ----------------------------------------- */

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
            buf[cur_row * VGA_COLS + cur_col] = (cur_attr << 8) | ' ';
        }
    } else if (c == '\t') {
        uint32 next = (cur_col + 8) & ~7u;
        if (next > VGA_COLS) next = VGA_COLS;
        while (cur_col < next) {
            buf[cur_row * VGA_COLS + cur_col] = (cur_attr << 8) | ' ';
            cur_col++;
        }
        if (cur_col >= VGA_COLS) {
            cur_col = 0;
            cur_row++;
        }
    } else {
        buf[cur_row * VGA_COLS + cur_col] = (cur_attr << 8) | (unsigned char)c;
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
        vga_text_clear();
        return;
    }
    if (!esc_feed(c))
        putc_raw(c);
    hw_cursor_move();
}

void vga_text_write(const char *s, int n)
{
    for (int i = 0; i < n; i++) {
        if (s[i] == '\f') {
            vga_text_clear();
            continue;
        }
        if (!esc_feed((unsigned char)s[i]))
            putc_raw((unsigned char)s[i]);
    }
    hw_cursor_move();
}
