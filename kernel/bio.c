/*
 * bio.c - Buffer cache
 *
 * LRU doubly-linked list of cached disk blocks.
 * bread() / bwrite() / brelse() interface.
 */

#include "types.h"
#include "buf.h"
#include "printf.h"
#include "string.h"

extern void emmc_rw(struct buf *b, int write);

static struct {
    struct buf buf[NBUF];
    struct buf head;  /* LRU list sentinel */
} bcache;

void binit(void)
{
    /* Initialize LRU list */
    bcache.head.prev = &bcache.head;
    bcache.head.next = &bcache.head;

    for (int i = 0; i < NBUF; i++) {
        struct buf *b = &bcache.buf[i];
        b->refcnt = 0;
        b->valid = 0;
        b->next = bcache.head.next;
        b->prev = &bcache.head;
        bcache.head.next->prev = b;
        bcache.head.next = b;
    }
}

/*
 * bget - Look through buffer cache for block on device dev.
 *        If not found, recycle the least recently used (LRU) unused buffer.
 */
static struct buf *bget(uint32 dev, uint32 blockno)
{
    /* Check if already cached */
    for (struct buf *b = bcache.head.next; b != &bcache.head; b = b->next) {
        if (b->dev == dev && b->blockno == blockno) {
            b->refcnt++;
            return b;
        }
    }

    /* Recycle LRU unused buffer (search from tail) */
    for (struct buf *b = bcache.head.prev; b != &bcache.head; b = b->prev) {
        if (b->refcnt == 0) {
            b->dev = dev;
            b->blockno = blockno;
            b->valid = 0;
            b->refcnt = 1;
            return b;
        }
    }

    panic("bget: no buffers");
    return NULL;
}

/*
 * bread - Return a buf with the contents of the indicated block.
 */
struct buf *bread(uint32 dev, uint32 blockno)
{
    struct buf *b = bget(dev, blockno);
    if (!b->valid) {
        emmc_rw(b, 0);  /* read from disk */
        b->valid = 1;
    }
    return b;
}

/*
 * bwrite - Write buf's data to disk.
 */
void bwrite(struct buf *b)
{
    emmc_rw(b, 1);  /* write to disk */
}

/*
 * brelse - Release a buffer. Move to head of LRU list.
 */
void brelse(struct buf *b)
{
    b->refcnt--;
    if (b->refcnt == 0) {
        /* Move to head of LRU (most recently used) */
        b->next->prev = b->prev;
        b->prev->next = b->next;
        b->next = bcache.head.next;
        b->prev = &bcache.head;
        bcache.head.next->prev = b;
        bcache.head.next = b;
    }
}
