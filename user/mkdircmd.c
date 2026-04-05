#include "ulib.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: mkdir dir...\n");
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        if (mkdir(argv[i]) < 0) {
            printf("mkdir: %s failed\n", argv[i]);
            return 1;
        }
    }
    return 0;
}
