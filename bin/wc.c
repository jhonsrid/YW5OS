#include "ulib.h"

static void wc(int fd, const char *name)
{
    int lines = 0, words = 0, bytes = 0;
    int inword = 0;
    char buf[512];
    int n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; i++) {
            bytes++;
            if (buf[i] == '\n') lines++;
            if (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\n') {
                inword = 0;
            } else if (!inword) {
                inword = 1;
                words++;
            }
        }
    }
    printf("%d %d %d %s\n", lines, words, bytes, name);
}

int main(int argc, char **argv)
{
    if (argc <= 1) {
        wc(0, "");
    } else {
        for (int i = 1; i < argc; i++) {
            int fd = open(argv[i], O_RDONLY);
            if (fd < 0) {
                printf("wc: cannot open %s\n", argv[i]);
                continue;
            }
            wc(fd, argv[i]);
            close(fd);
        }
    }
    return 0;
}
