#include "ulib.h"

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    char buf[256];
    if (getcwd(buf, sizeof(buf)) == NULL) {
        printf("pwd: getcwd failed\n");
        return 1;
    }
    printf("%s\n", buf);
    return 0;
}
