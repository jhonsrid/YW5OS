#pragma once

#include "types.h"
#include "fs.h"

#define NBUF 256

struct buf {
    int valid;
    int disk;       /* Buffer has been sent to disk */
    uint32 dev;
    uint32 blockno;
    uint32 refcnt;
    struct buf *prev;
    struct buf *next;
    uint8 data[BSIZE];
};

void        binit(void);
struct buf  *bread(uint32 dev, uint32 blockno);
void        bwrite(struct buf *b);
void        brelse(struct buf *b);
