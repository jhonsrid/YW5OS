#include "ulib.h"

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    write(1, "\f", 1);
    return 0;
}
