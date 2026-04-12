/*
 * tui.c - Minimal TUI library implementation.
 *
 * Uses ANSI CSI escape sequences for all output (cursor movement,
 * colours, clearing). Input uses readraw() on the local console
 * or read(0) on a socket/pipe, with escape-sequence decoding for
 * arrow keys and function keys.
 *
 * Box-drawing uses CP437 characters on the local VGA console.
 * Over telnet these render as whatever the remote terminal's
 * character set maps them to (usually fine with UTF-8 terminals
 * that fall back on code-page glyphs).
 */

#include "ulib.h"
#include "tui.h"

/* CP437 box-drawing characters. */
#define BOX_TL  0xDA   /* ┌ */
#define BOX_TR  0xBF   /* ┐ */
#define BOX_BL  0xC0   /* └ */
#define BOX_BR  0xD9   /* ┘ */
#define BOX_H   0xC4   /* ─ */
#define BOX_V   0xB3   /* │ */

static int tui_interactive;   /* 1 = local console, 0 = socket/pipe */

/* ---- Output buffer ---- */

#define TUI_BUFSZ 4096
static char tui_buf[TUI_BUFSZ];
static int  tui_bufpos;

static void tui_bufput(const char *s, int n)
{
    while (n > 0) {
        int space = TUI_BUFSZ - tui_bufpos;
        if (space <= 0) {
            write(1, tui_buf, tui_bufpos);
            tui_bufpos = 0;
            space = TUI_BUFSZ;
        }
        int chunk = n < space ? n : space;
        memmove(tui_buf + tui_bufpos, s, chunk);
        tui_bufpos += chunk;
        s += chunk;
        n -= chunk;
    }
}

static void tui_bufputs(const char *s)
{
    tui_bufput(s, strlen(s));
}

static void tui_bufputc(int c)
{
    char ch = (char)c;
    tui_bufput(&ch, 1);
}

void tui_flush(void)
{
    if (tui_bufpos > 0) {
        write(1, tui_buf, tui_bufpos);
        tui_bufpos = 0;
    }
}

void tui_init(void)
{
    struct stat st;
    tui_interactive = (fstat(0, &st) == 0 && st.type == T_DEVICE);
    tui_bufpos = 0;
    tui_clear();
    tui_hide_cursor();
    tui_flush();
}

void tui_end(void)
{
    tui_reset();
    tui_show_cursor();
    tui_clear();
    tui_flush();
}

void tui_goto(int row, int col)
{
    char tmp[16];
    snprintf(tmp, sizeof(tmp), "\x1b[%d;%dH", row + 1, col + 1);
    tui_bufputs(tmp);
}

void tui_show_cursor(void)
{
    tui_bufputs("\x1b[?25h");
}

void tui_hide_cursor(void)
{
    tui_bufputs("\x1b[?25l");
}

void tui_color(int fg, int bg, int bright)
{
    char tmp[20];
    if (bright)
        snprintf(tmp, sizeof(tmp), "\x1b[1;%d;%dm", 30 + fg, 40 + bg);
    else
        snprintf(tmp, sizeof(tmp), "\x1b[0;%d;%dm", 30 + fg, 40 + bg);
    tui_bufputs(tmp);
}

void tui_reset(void)
{
    tui_bufputs("\x1b[0m");
}

void tui_clear(void)
{
    tui_bufputs("\x1b[2J\x1b[H");
}

void tui_clrtoeol(void)
{
    tui_bufputs("\x1b[K");
}

void tui_puts(const char *s)
{
    tui_bufputs(s);
}

void tui_putc(int ch)
{
    tui_bufputc(ch);
}

void tui_write(int row, int col, const char *s)
{
    tui_goto(row, col);
    tui_puts(s);
}

void tui_fill(int row, int col, int h, int w, int ch)
{
    for (int r = 0; r < h; r++) {
        tui_goto(row + r, col);
        for (int c = 0; c < w; c++)
            tui_putc(ch);
    }
}

void tui_box(int row, int col, int h, int w, const char *title)
{
    /* Top border. */
    tui_goto(row, col);
    tui_putc(BOX_TL);
    for (int i = 0; i < w - 2; i++) tui_putc(BOX_H);
    tui_putc(BOX_TR);

    /* Title centred in top border. */
    if (title) {
        int tlen = strlen(title);
        int tpos = col + (w - tlen) / 2;
        tui_goto(row, tpos);
        tui_putc(' ');
        tui_puts(title);
        tui_putc(' ');
    }

    /* Sides. */
    for (int r = 1; r < h - 1; r++) {
        tui_goto(row + r, col);
        tui_putc(BOX_V);
        tui_goto(row + r, col + w - 1);
        tui_putc(BOX_V);
    }

    /* Bottom border. */
    tui_goto(row + h - 1, col);
    tui_putc(BOX_BL);
    for (int i = 0; i < w - 2; i++) tui_putc(BOX_H);
    tui_putc(BOX_BR);
}

void tui_hline(int row, int col, int w)
{
    tui_goto(row, col);
    for (int i = 0; i < w; i++) tui_putc(BOX_H);
}

int tui_puts_hl(const char *s, int hl_fg, int base_fg, int bg)
{
    int n = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '&' && p[1]) {
            tui_color(hl_fg, bg, 1);
            p++;
            tui_putc(*p);
            tui_color(base_fg, bg, 0);
        } else {
            tui_putc(*p);
        }
        n++;
    }
    return n;
}

void tui_status(const char *text, int fg, int bg)
{
    tui_color(fg, bg, 0);
    tui_goto(TUI_ROWS - 1, 0);
    tui_puts(text);
    tui_clrtoeol();
}

/* ---- Key input ------------------------------------------------ */

static int raw_read(void)
{
    if (tui_interactive)
        return readraw();
    char c;
    if (read(0, &c, 1) != 1) return -1;
    return (unsigned char)c;
}

/* Non-blocking read: returns -1 immediately if no data available.
   For VGA console uses readraw_nb(); for sockets tries a 1-byte read
   (sockets always have data ready or return immediately). */
static int raw_peek(void)
{
    if (tui_interactive)
        return readraw_nb();
    /* For non-interactive (telnet), do a short usleep then try
       non-blocking. If the ESC was part of a sequence, the rest
       of the bytes should already be in the TCP buffer. */
    usleep(5000);
    /* Fall back to blocking read -- telnet sequences arrive together. */
    return -1;
}

int tui_getkey(void)
{
    int c = raw_read();
    if (c < 0) return -1;

    if (c == 0x1B) {
        /* Try non-blocking read first. If nothing follows ESC
           immediately, it's a bare ESC (or bare Alt release). */
        int c2 = raw_peek();
        if (c2 < 0) return TUI_KEY_ESC;
        if (c2 != '[' && c2 != 'O') {
            if (c2 >= 0x20 && c2 <= 0x7E)
                return TUI_KEY_ALT(c2);
            return TUI_KEY_ESC;
        }

        int c3 = raw_read();
        if (c3 < 0) return TUI_KEY_ESC;

        /* Arrow keys: \e[A..D */
        switch (c3) {
        case 'A': return TUI_KEY_UP;
        case 'B': return TUI_KEY_DOWN;
        case 'C': return TUI_KEY_RIGHT;
        case 'D': return TUI_KEY_LEFT;
        case 'H': return TUI_KEY_HOME;
        case 'F': return TUI_KEY_END;
        }

        /* Extended keys: \e[N~ */
        if (c3 >= '0' && c3 <= '9') {
            int num = c3 - '0';
            int c4 = raw_read();
            if (c4 >= '0' && c4 <= '9') {
                num = num * 10 + (c4 - '0');
                raw_read();  /* consume '~' */
            }
            /* c4 should be '~' for single-digit codes */
            switch (num) {
            case 1:  return TUI_KEY_HOME;
            case 2:  return TUI_KEY_INSERT;
            case 3:  return TUI_KEY_DEL;
            case 4:  return TUI_KEY_END;
            case 5:  return TUI_KEY_PGUP;
            case 6:  return TUI_KEY_PGDN;
            case 11: return TUI_KEY_F1;
            case 12: return TUI_KEY_F2;
            case 13: return TUI_KEY_F3;
            case 14: return TUI_KEY_F4;
            case 15: return TUI_KEY_F5;
            case 20: return TUI_KEY_F10;
            }
        }

        /* F1-F4 via \eOP..\eOS */
        if (c2 == 'O') {
            switch (c3) {
            case 'P': return TUI_KEY_F1;
            case 'Q': return TUI_KEY_F2;
            case 'R': return TUI_KEY_F3;
            case 'S': return TUI_KEY_F4;
            }
        }

        return TUI_KEY_ESC;
    }

    /* Map common control codes. */
    if (c == 0x7F || c == 8) return TUI_KEY_BS;
    if (c == '\r') return TUI_KEY_ENTER;

    return c;
}

/* ---- Menus ---------------------------------------------------- */

void tui_menubar_draw(struct tui_menu *menus, int nmenus,
                      int fg, int bg)
{
    tui_color(fg, bg, 0);
    tui_goto(0, 0);
    tui_clrtoeol();
    int col = 1;
    for (int i = 0; i < nmenus; i++) {
        tui_goto(0, col);
        tui_putc(' ');
        /* Highlight first letter in red. */
        tui_color(TUI_RED, bg, 1);
        tui_putc(menus[i].title[0]);
        tui_color(fg, bg, 0);
        tui_puts(menus[i].title + 1);
        tui_putc(' ');
        col += strlen(menus[i].title) + 2;
    }
}

/* Compute the column where menu `idx` starts in the bar. */
static int menu_col(struct tui_menu *menus, int idx)
{
    int col = 1;
    for (int i = 0; i < idx; i++)
        col += strlen(menus[i].title) + 2;
    return col;
}

/* Compute the width of a dropdown (widest label + shortcut + padding). */
/* Display length of a label (excludes '&' hotkey markers). */
static int label_len(const char *s)
{
    int n = 0;
    for (; *s; s++)
        if (*s != '&') n++;
    return n;
}

static int menu_width(struct tui_menu *m)
{
    int w = 0;
    for (int i = 0; i < m->nitems; i++) {
        if (!m->items[i].label) continue;
        int iw = label_len(m->items[i].label);
        if (m->items[i].shortcut)
            iw += 2 + strlen(m->items[i].shortcut);
        if (iw > w) w = iw;
    }
    return w + 4;
}

static void draw_dropdown(struct tui_menu *m, int col, int sel,
                          int fg, int bg, int sfg, int sbg)
{
    int w = menu_width(m);
    int h = m->nitems + 2;

    tui_color(fg, bg, 0);
    tui_box(1, col, h, w, 0);

    for (int i = 0; i < m->nitems; i++) {
        int row = 2 + i;
        if (!m->items[i].label) {
            /* Separator. */
            tui_color(fg, bg, 0);
            tui_goto(row, col);
            tui_putc(0xC3); /* ├ */
            for (int j = 0; j < w - 2; j++) tui_putc(0xC4); /* ─ */
            tui_putc(0xB4); /* ┤ */
            continue;
        }

        if (i == sel)
            tui_color(sfg, sbg, 0);
        else
            tui_color(fg, bg, 0);

        tui_goto(row, col + 1);
        tui_putc(' ');

        /* Draw label with '&' hotkey highlighting. */
        int basefg = (i == sel) ? sfg : fg;
        int basebg = (i == sel) ? sbg : bg;
        tui_color(basefg, basebg, 0);
        const char *lbl = m->items[i].label;
        int llen = tui_puts_hl(lbl, TUI_RED, basefg, basebg);

        /* Pad to width and draw shortcut right-aligned. */
        int slen = m->items[i].shortcut ? strlen(m->items[i].shortcut) : 0;
        int pad = w - 4 - llen - slen;
        for (int j = 0; j < pad; j++) tui_putc(' ');
        if (m->items[i].shortcut) {
            tui_color(basefg, basebg, 0);
            tui_puts(m->items[i].shortcut);
        }
        tui_putc(' ');
    }
}

int tui_menu_run(struct tui_menu *menus, int nmenus,
                 int start_menu, int bar_fg, int bar_bg,
                 int menu_fg, int menu_bg, int sel_fg, int sel_bg,
                 void (*redraw)(void))
{
    int cur_menu = start_menu;
    int cur_item = 0;
    int prev_menu = -1;

    /* Skip to first non-separator. */
    while (cur_item < menus[cur_menu].nitems &&
           !menus[cur_menu].items[cur_item].label)
        cur_item++;

    tui_hide_cursor();
    for (;;) {
        /* If switching menus, repaint background to clear old dropdown. */
        if (prev_menu != cur_menu && prev_menu >= 0 && redraw)
            redraw();
        prev_menu = cur_menu;

        /* Highlight current menu title in the bar. */
        tui_menubar_draw(menus, nmenus, bar_fg, bar_bg);
        int mc = menu_col(menus, cur_menu);
        tui_color(sel_fg, sel_bg, 0);
        tui_goto(0, mc);
        tui_putc(' ');
        tui_puts(menus[cur_menu].title);
        tui_putc(' ');

        /* Draw the dropdown. */
        draw_dropdown(&menus[cur_menu], mc, cur_item,
                      menu_fg, menu_bg, sel_fg, sel_bg);

        tui_flush();
        int key = tui_getkey();

        if (key == TUI_KEY_ESC) {
            tui_show_cursor();
            return -1;
        }

        if (key == TUI_KEY_LEFT) {
            cur_menu = (cur_menu + nmenus - 1) % nmenus;
            cur_item = 0;
            while (cur_item < menus[cur_menu].nitems &&
                   !menus[cur_menu].items[cur_item].label)
                cur_item++;
            continue;
        }
        if (key == TUI_KEY_RIGHT) {
            cur_menu = (cur_menu + 1) % nmenus;
            cur_item = 0;
            while (cur_item < menus[cur_menu].nitems &&
                   !menus[cur_menu].items[cur_item].label)
                cur_item++;
            continue;
        }
        if (key == TUI_KEY_UP) {
            do {
                cur_item = (cur_item + menus[cur_menu].nitems - 1)
                           % menus[cur_menu].nitems;
            } while (!menus[cur_menu].items[cur_item].label);
            continue;
        }
        if (key == TUI_KEY_DOWN) {
            do {
                cur_item = (cur_item + 1) % menus[cur_menu].nitems;
            } while (!menus[cur_menu].items[cur_item].label);
            continue;
        }
        if (key == TUI_KEY_ENTER) {
            tui_show_cursor();
            return menus[cur_menu].items[cur_item].id;
        }

        /* Alt+letter switches to a different menu. */
        if (key >= TUI_KEY_ALT('A') && key <= TUI_KEY_ALT('z')) {
            int ch = key - 512;
            if (ch >= 'a' && ch <= 'z') ch -= 32;
            for (int mi = 0; mi < nmenus; mi++) {
                if (menus[mi].title[0] == ch) {
                    cur_menu = mi;
                    cur_item = 0;
                    while (cur_item < menus[cur_menu].nitems &&
                           !menus[cur_menu].items[cur_item].label)
                        cur_item++;
                    break;
                }
            }
            continue;
        }

        /* Letter key selects item by '&' hotkey in current dropdown. */
        if (key >= 0x20 && key <= 0x7E) {
            int ch = key;
            if (ch >= 'A' && ch <= 'Z') ch += 32; /* to lower */
            struct tui_menu *m = &menus[cur_menu];
            for (int i = 0; i < m->nitems; i++) {
                if (!m->items[i].label) continue;
                const char *p = m->items[i].label;
                for (; *p; p++) {
                    if (*p == '&' && p[1]) {
                        int hk = p[1];
                        if (hk >= 'A' && hk <= 'Z') hk += 32;
                        if (hk == ch) {
                            tui_show_cursor();
                            return m->items[i].id;
                        }
                        break;
                    }
                }
            }
        }
    }
}

/* ---- Input dialog --------------------------------------------- */

int tui_input(int row, int col, int w, const char *prompt,
              char *buf, int maxlen,
              int fg, int bg)
{
    tui_color(fg, bg, 0);
    tui_box(row, col, 3, w, prompt);
    tui_fill(row + 1, col + 1, 1, w - 2, ' ');
    tui_show_cursor();

    int pos = strlen(buf);
    int field_w = w - 4;
    if (pos > field_w) pos = field_w;
    if (pos >= maxlen) pos = maxlen - 1;

    for (;;) {
        /* Draw the field content. */
        tui_color(fg, bg, 0);
        tui_goto(row + 1, col + 2);
        int i;
        for (i = 0; i < field_w && buf[i]; i++)
            tui_putc(buf[i]);
        for (; i < field_w; i++)
            tui_putc(' ');
        tui_goto(row + 1, col + 2 + pos);
        tui_flush();

        int key = tui_getkey();
        if (key == TUI_KEY_ENTER) {
            tui_hide_cursor();
            return 1;
        }
        if (key == TUI_KEY_ESC) {
            tui_hide_cursor();
            return 0;
        }
        if (key == TUI_KEY_BS) {
            if (pos > 0) {
                memmove(buf + pos - 1, buf + pos, strlen(buf + pos) + 1);
                pos--;
            }
        } else if (key == TUI_KEY_DEL) {
            if (buf[pos])
                memmove(buf + pos, buf + pos + 1, strlen(buf + pos));
        } else if (key == TUI_KEY_LEFT) {
            if (pos > 0) pos--;
        } else if (key == TUI_KEY_RIGHT) {
            if (buf[pos]) pos++;
        } else if (key == TUI_KEY_HOME) {
            pos = 0;
        } else if (key == TUI_KEY_END) {
            pos = strlen(buf);
        } else if (key >= 32 && key < 127) {
            int len = strlen(buf);
            if (len < maxlen - 1 && len < field_w) {
                memmove(buf + pos + 1, buf + pos, len - pos + 1);
                buf[pos++] = (char)key;
            }
        }
    }
}

void tui_msgbox(const char *title, const char *msg,
                int fg, int bg)
{
    int mlen = strlen(msg);
    int tlen = title ? strlen(title) : 0;
    int w = mlen + 4;
    if (tlen + 4 > w) w = tlen + 4;
    if (w > TUI_COLS - 4) w = TUI_COLS - 4;
    int h = 5;
    int row = (TUI_ROWS - h) / 2;
    int col = (TUI_COLS - w) / 2;

    tui_hide_cursor();
    tui_color(fg, bg, 0);
    tui_box(row, col, h, w, title);
    tui_fill(row + 1, col + 1, h - 2, w - 2, ' ');
    tui_goto(row + 1, col + 2);
    tui_puts(msg);
    tui_goto(row + 3, col + (w - 6) / 2);
    tui_puts("[ OK ]");
    tui_flush();
    tui_getkey();
    tui_show_cursor();
}

int tui_askbox(const char *title, const char *msg,
               const char **buttons, int defbtn,
               int fg, int bg)
{
    int nbtn = 0;
    int btotal = 0;
    while (buttons[nbtn]) {
        btotal += strlen(buttons[nbtn]) + 4; /* "[ label ]" */
        nbtn++;
    }
    btotal += nbtn - 1;  /* gaps between buttons */
    if (nbtn == 0) return -1;

    int mlen = strlen(msg);
    int tlen = title ? strlen(title) : 0;
    int w = mlen + 4;
    if (btotal + 2 > w) w = btotal + 2;
    if (tlen + 4 > w) w = tlen + 4;
    if (w > TUI_COLS - 4) w = TUI_COLS - 4;
    int h = 5;
    int row = (TUI_ROWS - h) / 2;
    int col = (TUI_COLS - w) / 2;

    int sel = defbtn;
    if (sel < 0 || sel >= nbtn) sel = 0;

    tui_hide_cursor();
    for (;;) {
        tui_color(fg, bg, 0);
        tui_box(row, col, h, w, title);
        tui_fill(row + 1, col + 1, h - 2, w - 2, ' ');
        tui_goto(row + 1, col + 2);
        tui_puts(msg);

        /* Draw buttons centred on the bottom row. */
        int bx = col + (w - btotal) / 2;
        for (int i = 0; i < nbtn; i++) {
            tui_goto(row + 3, bx);
            if (i == sel)
                tui_color(bg, fg, 0);  /* inverted */
            else
                tui_color(fg, bg, 0);
            tui_puts("[ ");
            tui_puts(buttons[i]);
            tui_puts(" ]");
            tui_color(fg, bg, 0);
            bx += strlen(buttons[i]) + 4;
            if (i < nbtn - 1) {
                tui_putc(' ');
                bx++;
            }
        }
        tui_flush();

        int key = tui_getkey();
        if (key == TUI_KEY_ENTER) {
            tui_show_cursor();
            return sel;
        }
        if (key == TUI_KEY_ESC) {
            tui_show_cursor();
            return -1;
        }
        if (key == TUI_KEY_LEFT || key == TUI_KEY_BS) {
            if (sel > 0) sel--;
        }
        if (key == TUI_KEY_RIGHT || key == TUI_KEY_TAB) {
            if (sel < nbtn - 1) sel++;
        }
    }
}
