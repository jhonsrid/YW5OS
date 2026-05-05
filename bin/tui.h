#pragma once
/*
 * tui.h - Minimal TUI (Text User Interface) library.
 *
 * Provides cursor positioning, colours, box drawing, key input,
 * and simple dialogs on top of the kernel's ANSI CSI console.
 * Works both on the local VGA console and over telnet.
 */

/* Colours (ANSI indices). */
#define TUI_BLACK    0
#define TUI_RED      1
#define TUI_GREEN    2
#define TUI_YELLOW   3
#define TUI_BLUE     4
#define TUI_MAGENTA  5
#define TUI_CYAN     6
#define TUI_WHITE    7

/* Key codes returned by tui_getkey(). Printable ASCII is returned
 * as-is (0x20..0x7E). Special keys use values >= 256. */
#define TUI_KEY_UP      256
#define TUI_KEY_DOWN    257
#define TUI_KEY_LEFT    258
#define TUI_KEY_RIGHT   259
#define TUI_KEY_HOME    260
#define TUI_KEY_END     261
#define TUI_KEY_PGUP    262
#define TUI_KEY_PGDN    263
#define TUI_KEY_DEL     264
#define TUI_KEY_INSERT  265
#define TUI_KEY_F1      266
#define TUI_KEY_F2      267
#define TUI_KEY_F3      268
#define TUI_KEY_F4      269
#define TUI_KEY_F5      270
#define TUI_KEY_F10     275
#define TUI_KEY_ALT(c)  (512 + (c))  /* Alt+letter: TUI_KEY_ALT('f') etc */
#define TUI_KEY_ENTER   '\n'
#define TUI_KEY_TAB     '\t'
#define TUI_KEY_BS      '\b'
#define TUI_KEY_ESC     27
#define TUI_KEY_CTRL_C  3
#define TUI_KEY_CTRL_D  4
#define TUI_KEY_CTRL_F  6
#define TUI_KEY_CTRL_G  7
#define TUI_KEY_CTRL_H  8
#define TUI_KEY_CTRL_K  11
#define TUI_KEY_CTRL_O  15
#define TUI_KEY_CTRL_Q  17
#define TUI_KEY_CTRL_S  19
#define TUI_KEY_CTRL_U  21
#define TUI_KEY_CTRL_B  2
#define TUI_KEY_CTRL_N  14
#define TUI_KEY_CTRL_V  22
#define TUI_KEY_CTRL_X  24
#define TUI_KEY_CTRL_Y  25
#define TUI_KEY_CTRL_Z  26

#define TUI_COLS 80
#define TUI_ROWS 25

/* Full-screen initialisation: enter raw keyboard mode, clear the
 * screen, hide the cursor. Pair with tui_end() before exiting.
 * Use this for apps that take over the whole terminal (edit, menus,
 * dialogs). For inline drawing (pager updates, status redraws,
 * line editors) call tui_open() instead — same buffered output
 * machinery without the screen-takeover. */
void tui_init(void);

/* Lightweight initialisation: detect terminal mode and reset the
 * output buffer, but don't clear the screen or hide the cursor.
 * Safe to mix with regular printf/write to fd 1, as long as buffered
 * output is flushed via tui_flush() before any direct write. */
void tui_open(void);

/* Restore the console to normal: show cursor, reset colours,
 * clear screen. Symmetric counterpart to tui_init(); not needed
 * after tui_open(). */
void tui_end(void);

/* Move the cursor to (row, col), 0-based. */
void tui_goto(int row, int col);

/* Show / hide the cursor. */
void tui_show_cursor(void);
void tui_hide_cursor(void);

/* Set foreground and background colours. Use TUI_* constants.
 * Set bright=1 for high-intensity foreground. */
void tui_color(int fg, int bg, int bright);

/* Reset colours to default (light grey on black). */
void tui_reset(void);

/* Clear the entire screen. */
void tui_clear(void);

/* Clear from cursor to end of current line. */
void tui_clrtoeol(void);

/* Write a string at the current cursor position. */
void tui_puts(const char *s);

/* Write a single character. */
void tui_putc(int ch);

/* Write `n` raw bytes (no NUL terminator required). */
void tui_putn(const char *s, int n);

/* Carriage return: move cursor to column 0 of the current row. */
void tui_cr(void);

/* Move the cursor left/right by `n` columns. n<=0 is a no-op.
 * Emitted as a single CSI sequence rather than n separate steps. */
void tui_left(int n);
void tui_right(int n);

/* Flush buffered output to the screen. Call once per frame after
 * all drawing is done. All tui_* output functions write to an
 * internal buffer; nothing appears on screen until tui_flush(). */
void tui_flush(void);

/* Write a string at a specific (row, col) position. */
void tui_write(int row, int col, const char *s);

/* Fill a rectangle with a character. */
void tui_fill(int row, int col, int h, int w, int ch);

/* Draw a box with single-line border. Title is centred in the
 * top border (NULL for no title). */
void tui_box(int row, int col, int h, int w, const char *title);

/* Draw a horizontal line of length w at (row, col). */
void tui_hline(int row, int col, int w);

/* Write a string with '&' hotkey highlighting. The character after
 * '&' is drawn in hl_fg (bright). Other chars use the current
 * colour. '&' itself is not printed. Returns display length. */
int tui_puts_hl(const char *s, int hl_fg, int base_fg, int bg);

/* Draw a status bar on the last row. Pads with spaces/clrtoeol. */
void tui_status(const char *text, int fg, int bg);

/* Read one keypress (blocking). Decodes arrow keys, function keys,
 * and other escape sequences into TUI_KEY_* constants. */
int tui_getkey(void);

/* ---- Menus ---------------------------------------------------- */

/* A menu item. Set label=NULL for a separator line. shortcut is
 * displayed right-justified (e.g. "Ctrl-S"); can be NULL. */
struct tui_menu_item {
    const char *label;
    const char *shortcut;
    int         id;         /* returned by tui_menu_run on selection */
};

/* A dropdown menu (one column in the menu bar). */
struct tui_menu {
    const char *title;
    struct tui_menu_item *items;
    int nitems;
};

/* Draw the menu bar across row 0 with the given colour. */
void tui_menubar_draw(struct tui_menu *menus, int nmenus,
                      int fg, int bg);

/* Enter menu interaction mode. Draws dropdowns, handles arrow-key
 * navigation, and returns the selected item's `id`, or -1 on
 * Escape. `redraw` (if non-NULL) is called before switching
 * dropdowns so the caller can repaint the area behind the old one.
 * The caller is responsible for a full redraw after this returns. */
int tui_menu_run(struct tui_menu *menus, int nmenus,
                 int start_menu, int bar_fg, int bar_bg,
                 int menu_fg, int menu_bg, int sel_fg, int sel_bg,
                 void (*redraw)(void));

/* ---- Simple input dialog -------------------------------------- */

/* Show a one-line input prompt at (row, col) of width w. Pre-fills
 * buf (which must be at least maxlen bytes). Returns 1 if the user
 * pressed Enter (buf updated), 0 if Escape (buf unchanged). */
int tui_input(int row, int col, int w, const char *prompt,
              char *buf, int maxlen,
              int fg, int bg);

/* Show a message box centred on screen. Waits for any keypress. */
void tui_msgbox(const char *title, const char *msg,
                int fg, int bg);

/* Show a question box with up to 4 buttons. Returns the 0-based
 * index of the selected button, or -1 on Escape. `defbtn` is the
 * initially highlighted button (0-based). Button labels are passed
 * as a NULL-terminated array of strings, e.g. {"OK","Cancel",NULL}.
 * Left/Right or Tab switches buttons, Enter confirms. */
int tui_askbox(const char *title, const char *msg,
               const char **buttons, int defbtn,
               int fg, int bg);
