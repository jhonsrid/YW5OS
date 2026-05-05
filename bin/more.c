/*
 * more.c - Simple pager
 *
 * Displays file contents one screen at a time. Press Enter for the
 * next line, Space for the next page, q to quit. Without arguments,
 * reads stdin.
 *
 * Terminal detection (via term_getc()):
 *   stdout is the kernel console  -> raw keystrokes
 *   stdout is a socket (telnetd)  -> line-buffered (the remote tty
 *                                    does the cooking, so the user
 *                                    has to hit Enter)
 *   stdout is a file or pipe      -> no pagination, just dump
 *
 * Screen size comes from $LINES / $COLUMNS if set, else 80x24 (the
 * VGA text console minus one row for the prompt).
 */

#include "ulib.h"
#include "tui.h"

static int mode;  /* TERM_PIPE, TERM_CONSOLE, or TERM_SOCKET */

static int screen_cols  = 80;
static int screen_lines = 24;   /* visible rows minus prompt row */

/* Block until the user hits a key. Returns byte or -1 on EOF. */
static int read_keypress(void)
{
    if (mode == TERM_PIPE) return -1;
    return term_getc();
}

static int
show(int fd, const char *name)
{
    char buf[512];
    int  lines = 0;
    int  col   = 0;       /* visible column tracker (0..screen_cols-1) */
    int  n;

    /* Clear the screen so the file always starts at the top
       regardless of where the cursor was when more was launched. */
    if (mode == TERM_CONSOLE) {
        tui_clear();
        tui_flush();
    }

    if (name) {
        printf("=== %s ===\n", name);
        lines++;          /* the header counts toward the page */
    }

    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        /* Walk the buffer scoring page rows; flush in one write per
           run so we make ~1 syscall per chunk instead of one per byte.
           We mirror the kernel text console's wrap-at-column rule so
           wrapped long lines correctly consume page rows. */
        int run = 0;
        for (int i = 0; i < n; i++) {
            char ch = buf[i];
            run++;

            int newline = 0;
            if (ch == '\n') {
                col = 0;
                newline = 1;
            } else if (ch == '\r') {
                col = 0;
            } else if (ch == '\b') {
                if (col > 0) col--;
            } else if ((unsigned char)ch >= 0x20 && (unsigned char)ch < 0x7F) {
                col++;
                if (col >= screen_cols) { col = 0; newline = 1; }
            }

            if (newline && mode != TERM_PIPE) {
                lines++;
                if (lines >= screen_lines) {
                    tui_putn(&buf[i + 1 - run], run);
                    tui_puts("--more--");
                    tui_flush();
                    run = 0;
                    int c = read_keypress();
                    tui_cr();
                    tui_clrtoeol();
                    tui_flush();
                    if (c < 0 || c == 4 || c == 'q' || c == 'Q')
                        return 1;
                    if (c == ' ')
                        lines = 0;
                    else
                        lines = screen_lines - 1;
                    col = 0;
                }
            }
        }
        if (run > 0) {
            tui_putn(&buf[n - run], run);
            tui_flush();
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    tui_open();
    mode = term_mode();

    /* Screen size from environment, with sane fallbacks. */
    char *e;
    if ((e = getenv("LINES"))   != NULL) {
        int v = atoi(e);
        if (v >= 4) screen_lines = v - 1;   /* leave a row for the prompt */
    }
    if ((e = getenv("COLUMNS")) != NULL) {
        int v = atoi(e);
        if (v >= 20) screen_cols = v;
    }

    if (argc <= 1) {
        show(0, NULL);
    } else {
        for (int i = 1; i < argc; i++) {
            int fd = open(argv[i], O_RDONLY);
            if (fd < 0) {
                printf("more: cannot open %s\n", argv[i]);
                continue;
            }
            show(fd, argc > 2 ? argv[i] : NULL);
            close(fd);
        }
    }
    return 0;
}
