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

/*
 * FS_LBA_OFFSET -- sector offset (in 512-byte units) at which the
 * filesystem image starts on disk. Defaults to 0 for the legacy
 * "qemu -drive file=fs.img" build, where fs.img *is* the disk and
 * block 0 is at LBA 0. The disk-image build (kernel-disk.elf) is
 * compiled with -DFS_LBA_OFFSET=2048 because in disk.img the
 * filesystem starts 1 MiB in, after the boot1/boot2/kernel region.
 */
#ifndef FS_LBA_OFFSET
#define FS_LBA_OFFSET 0u
#endif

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
               st, (uint32)FS_LBA_OFFSET);
}

/*
 * ide_rw - Read or write one buf->data of BSIZE bytes.
 *
 * The buf's blockno is in filesystem-block units; convert to LBA by
 * multiplying by SECT_PER_BLK.
 */
void ide_rw(struct buf *b, int write)
{
    if (b->blockno >= 0xFFFFFFFFu / SECT_PER_BLK) {
        extern struct proc *curproc;
        klog("ide", "block out of range: blockno=0x%x dev=%u pid=%d (%s)",
             b->blockno, b->dev,
             curproc ? curproc->pid : -1,
             curproc ? curproc->name : "none");
        panic("ide_rw: block out of range (blockno=0x%x)", b->blockno);
    }

    uint32 lba = b->blockno * SECT_PER_BLK + FS_LBA_OFFSET;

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
