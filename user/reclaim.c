/*
 * reclaim - Free the preserved kernel ELF image from low memory.
 *
 * When booted from floppy, 320 KiB of conventional memory (physical
 * 0x10000-0x5FFFF) is reserved to hold the raw kernel ELF for the
 * setup command.  This command releases that memory back to the page
 * allocator for general use and removes setup from /bin.
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    int n = reclaimkimg();
    if (n <= 0) {
        printf("reclaim: kernel image already reclaimed (or not floppy boot)\n");
        return 1;
    }
    printf("reclaim: freed %d pages (%d KiB)\n", n, n * 4);
    unlink("/bin/setup");
    return 0;
}
