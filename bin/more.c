/*
 * more.c - Simple pager
 *
 * Displays file contents one screen at a time. Press Enter for the
 * next line, Space for the next page, q to quit. Without arguments,
 * reads stdin.
 *
 * Terminal detection:
 *   stdout is the kernel console  -> raw keystrokes via readraw()
 *   stdout is a socket (telnetd)  -> line-buffered read(0) (the
 *                                    remote tty does the cooking,
 *                                    so the user has to hit Enter)
 *   stdout is a file or pipe      -> no pagination, just dump
 *
 * Screen size comes from $LINES / $COLUMNS if set, else 80x24 (the
 * VGA text console minus one row for the prompt).
 */

#include "ulib.h"

/* Pagination mode, picked once at startup from stdout's fd type. */
#define MODE_DUMP    0   /* output is not a terminal -- no paging   */
#define MODE_CONSOLE 1   /* read keystrokes via readraw()          */
#define MODE_SOCKET  2   /* read via read(0) (line-buffered peer)  */
static int mode;

static int screen_cols  = 80;
static int screen_lines = 24;   /* visible rows minus prompt row */

/* Block until the user hits a key (or Enter, on a remote terminal).
 * Returns the byte read, or -1 on EOF / unsupported mode. */
static int read_keypress(void)
{
    if (mode == MODE_CONSOLE)
        return readraw();
    if (mode == MODE_SOCKET) {
        char c;
        if (read(0, &c, 1) != 1)
            return -1;
        /* Telnet is in character mode -- each keypress is one byte.
           If we got CR, swallow the following LF to avoid double-advance. */
        if (c == '\r') {
            int nb = read_nb(0);
            (void)nb;  /* discard LF if present */
            return '\n';
        }
        return (unsigned char)c;
    }
    return -1;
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
    if (mode == MODE_CONSOLE)
        write(1, "\f", 1);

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

            if (newline && mode != MODE_DUMP) {
                lines++;
                if (lines >= screen_lines) {
                    write(1, &buf[i + 1 - run], run);
                    run = 0;
                    write(1, "--more--", 8);
                    int c = read_keypress();
                    write(1, "\r        \r", 10);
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
        if (run > 0)
            write(1, &buf[n - run], run);
    }
    return 0;
}

int main(int argc, char **argv)
{
    /* Pick the pagination mode from stdout's fd type. fstat returns
       T_DEVICE for the kernel console and -1 for sockets/pipes. */
    struct stat st;
    if (fstat(1, &st) == 0) {
        mode = (st.type == T_DEVICE) ? MODE_CONSOLE : MODE_DUMP;
    } else {
        mode = MODE_SOCKET;
    }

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
