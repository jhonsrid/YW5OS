#include "ulib.h"

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: chmod MODE file\n");
        printf("  MODE is octal, e.g. 755, 644, 600\n");
        return 1;
    }

    /* Parse octal mode */
    int mode = 0;
    for (const char *s = argv[1]; *s; s++) {
        if (*s < '0' || *s > '7') {
            printf("chmod: invalid mode '%s'\n", argv[1]);
            return 1;
        }
        mode = mode * 8 + (*s - '0');
    }

    if (chmod(argv[2], mode) < 0) {
        printf("chmod: cannot chmod %s\n", argv[2]);
        return 1;
    }
    return 0;
}
