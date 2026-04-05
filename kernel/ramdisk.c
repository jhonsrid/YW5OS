/*
 * ramdisk.c - RAM disk driver
 *
 * Uses an embedded filesystem image as a read/write memory region.
 */

#include "types.h"
#include "buf.h"
#include "string.h"

extern char ramdisk_start[];
extern char ramdisk_end[];

void ramdisk_rw(struct buf *b, int write)
{
    uint32 offset = b->blockno * BSIZE;
    char *addr = ramdisk_start + offset;

    if (addr + BSIZE > ramdisk_end) {
        /* Out of bounds — zero for reads, ignore writes */
        if (!write)
            memset(b->data, 0, BSIZE);
        return;
    }

    if (write)
        memcpy(addr, b->data, BSIZE);
    else
        memcpy(b->data, addr, BSIZE);
}
