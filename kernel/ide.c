/*
 * ide.c - ATA PIO driver, primary channel master only.
 *
 * Polled, no DMA, no IRQ. Each call transfers one filesystem block
 * (BSIZE = 4096 bytes = 8 ATA sectors of 512 bytes).
 */

#include "types.h"
#include "x86.h"
#include "buf.h"
#include "fs.h"
#include "printf.h"
#include "klog.h"
#include "proc.h"
#include "string.h"
#include "vm.h"

#define IDE_DATA      0x1F0
#define IDE_ERROR     0x1F1
#define IDE_NSECT     0x1F2
#define IDE_LBA0      0x1F3
#define IDE_LBA1      0x1F4
#define IDE_LBA2      0x1F5
#define IDE_DRV       0x1F6
#define IDE_CMD       0x1F7
#define IDE_STATUS    0x1F7

#define IDE_CTL       0x3F6

#define IDE_CMD_READ  0x20
#define IDE_CMD_WRITE 0x30

#define IDE_BSY       0x80
#define IDE_DRDY      0x40
#define IDE_DF        0x20
#define IDE_ERR       0x01
#define IDE_DRQ       0x08

#define SECTOR_SIZE   512
#define SECT_PER_BLK  (BSIZE / SECTOR_SIZE)   /* 8 */

/* Sector offset of the filesystem on disk, set at boot from boot_info. */
uint32 fs_lba_offset;

/* RAM disk: if non-zero, filesystem is in memory (floppy boot). */
uint32 ramdisk_pa;
uint32 ramdisk_size;

static int ide_wait(int checkerr)
{
    uint8 r;
    /* Spin until BSY clears. */
    while ((r = inb(IDE_STATUS)) & IDE_BSY)
        ;
    if (checkerr && (r & (IDE_DF | IDE_ERR)))
        return -1;
    return 0;
}

void ide_init(void)
{
    /* Disable interrupts from the device -- we poll. */
    outb(IDE_CTL, 0x02);

    ide_wait(0);

    /* Select master with LBA mode bit. */
    outb(IDE_DRV, 0xE0);
    for (int i = 0; i < 1000; i++)
        (void)inb(IDE_STATUS);

    /* Real PCs return 0xFF (open-bus, no drive) for an absent device,
       not 0 -- so reject both. We don't *need* to fail hard here, the
       first ide_rw will panic loudly if reads don't work. */
    uint8 st = inb(IDE_STATUS);
    if (st == 0 || st == 0xFF)
        klog("ide", "no primary master? (status=0x%x)", st);
    else
        klog("ide", "primary master ready (status=0x%x, fs_lba_offset=%u)",
               st, fs_lba_offset);
}

/*
 * ide_rw - Read or write one buf->data of BSIZE bytes.
 *
 * The buf's blockno is in filesystem-block units; convert to LBA by
 * multiplying by SECT_PER_BLK.
 */
/*
 * ide_raw_rw - Read or write raw 512-byte sectors at absolute LBA.
 *
 * Bypasses the buffer cache and fs_lba_offset. Used by sysinstall
 * to write boot sectors and filesystem directly to an IDE disk.
 * Only safe when the kernel is running from ramdisk (floppy boot).
 */
int ide_raw_rw(uint32 lba, uint8 *buf, int write)
{
    ide_wait(0);

    outb(IDE_CTL,  0x02);
    outb(IDE_NSECT, 1);
    outb(IDE_LBA0,  lba         & 0xFF);
    outb(IDE_LBA1, (lba >>  8)  & 0xFF);
    outb(IDE_LBA2, (lba >> 16)  & 0xFF);
    outb(IDE_DRV,  0xE0 | ((lba >> 24) & 0x0F));
    outb(IDE_CMD,  write ? IDE_CMD_WRITE : IDE_CMD_READ);

    if (write) {
        if (ide_wait(1) < 0) return -1;
        outsl(IDE_DATA, buf, SECTOR_SIZE / 4);
        if (ide_wait(1) < 0) return -1;
    } else {
        if (ide_wait(1) < 0) return -1;
        insl(IDE_DATA, buf, SECTOR_SIZE / 4);
    }
    return 0;
}

void ide_rw(struct buf *b, int write)
{
    if (b->blockno >= 0xFFFFFFFFu / SECT_PER_BLK) {
        /* Capture caller so we can tell which fs.c path fed us garbage
           (most often a corrupt indirect block). Map ra0 to a function
           via `nm kernel.elf | sort`. */
        void *ra0 = __builtin_return_address(0);
        panic("ide_rw: block out of range (blockno=0x%x dev=%u write=%d ra0=%p)",
              b->blockno, b->dev, write, ra0);
    }

    /* RAM disk path: filesystem is in memory (floppy boot). */
    if (ramdisk_pa) {
        uint32 byte_off = b->blockno * BSIZE;
        if (byte_off + BSIZE > ramdisk_size) {
            panic("ide_rw: ramdisk read past end (block %u)", b->blockno);
        }
        uint8 *src = (uint8 *)(ramdisk_pa + KERNBASE + byte_off);
        if (write)
            memmove(src, b->data, BSIZE);
        else
            memmove(b->data, src, BSIZE);
        return;
    }

    uint32 lba = b->blockno * SECT_PER_BLK + fs_lba_offset;

    ide_wait(0);

    outb(IDE_CTL,  0x02);                          /* nIEN */
    outb(IDE_NSECT, SECT_PER_BLK);
    outb(IDE_LBA0,  lba         & 0xFF);
    outb(IDE_LBA1, (lba >>  8)  & 0xFF);
    outb(IDE_LBA2, (lba >> 16)  & 0xFF);
    outb(IDE_DRV,  0xE0 | (((lba >> 24) & 0x0F)));
    outb(IDE_CMD,  write ? IDE_CMD_WRITE : IDE_CMD_READ);

    if (write) {
        for (int s = 0; s < SECT_PER_BLK; s++) {
            if (ide_wait(1) < 0)
                panic("ide_rw: write error");
            outsl(IDE_DATA, b->data + s * SECTOR_SIZE, SECTOR_SIZE / 4);
        }
        if (ide_wait(1) < 0)
            panic("ide_rw: write flush error");
    } else {
        for (int s = 0; s < SECT_PER_BLK; s++) {
            if (ide_wait(1) < 0)
                panic("ide_rw: read error");
            insl(IDE_DATA, b->data + s * SECTOR_SIZE, SECTOR_SIZE / 4);
        }
    }
}
