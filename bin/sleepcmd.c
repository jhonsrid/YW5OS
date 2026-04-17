#include "ulib.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: sleep seconds\n");
        return 1;
    }
    int n = atoi(argv[1]);
    if (n > 0)
        sleep(n);
    return 0;
}
