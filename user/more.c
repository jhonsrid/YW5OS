/*
 * more.c - Simple pager
 *
 * Displays file contents one screen at a time on the 80x25 VGA
 * text console. Press Enter for next line, Space for next page,
 * q to quit. Without arguments, reads stdin.
 */

#include "ulib.h"

#define COLS            80
#define LINES_PER_PAGE  24    /* 25-row screen, one row for the prompt */

static int
show(int fd, const char *name)
{
    char buf[512];
    int  lines = 0;
    int  col   = 0;       /* visible column tracker (0..COLS-1)         */
    int  n;

    /* Clear the screen so the file always starts at the top
       regardless of where the cursor was when more was launched. */
    write(1, "\f", 1);

    if (name) {
        printf("=== %s ===\n", name);
        lines++;          /* the header counts toward the page */
    }

    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        /* Walk the buffer scoring page rows; flush in one write per
           run so we make ~1 syscall per chunk instead of one per byte.
           We mirror the kernel text console's wrap-at-column-80 rule
           so wrapped long lines correctly consume page rows. */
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
                if (col >= COLS) { col = 0; newline = 1; }
            }

            if (newline) {
                lines++;
                if (lines >= LINES_PER_PAGE) {
                    write(1, &buf[i + 1 - run], run);
                    run = 0;
                    write(1, "--more--", 8);
                    int c = readraw();
                    write(1, "\r        \r", 10);
                    if (c == 'q' || c == 'Q')
                        return 1;
                    if (c == ' ')
                        lines = 0;
                    else
                        lines = LINES_PER_PAGE - 1;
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
