/*
 * more.c - Simple pager
 *
 * Displays file contents one screen at a time (30 lines).
 * Press Enter for next line, Space for next page, q to quit.
 * Without arguments, reads stdin.
 */

#include "ulib.h"

#define LINES_PER_PAGE 28  /* Leave 2 lines for prompt */

static int
show(int fd, const char *name)
{
    char buf[512];
    int lines = 0;
    int n;

    if (name)
        printf("=== %s ===\n", name);

    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; i++) {
            write(1, &buf[i], 1);
            if (buf[i] == '\n') {
                lines++;
                if (lines >= LINES_PER_PAGE) {
                    write(1, "\r--more--", 9);
                    int c = readraw();
                    write(1, "\r         \r", 11);
                    if (c == 'q' || c == 'Q')
                        return 1;
                    if (c == ' ')
                        lines = 0;  /* Next page */
                    else
                        lines = LINES_PER_PAGE - 1;  /* Next line */
                }
            }
        }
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
