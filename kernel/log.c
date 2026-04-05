/*
 * log.c - Simplified logging layer (write-through)
 *
 * On our RAM disk (volatile, single-core), we use a write-through
 * approach: log_write immediately writes the buffer to disk.
 * begin_op/end_op are no-ops that maintain the API for xv6 compatibility.
 */

#include "types.h"
#include "log.h"
#include "buf.h"
#include "fs.h"
#include "printf.h"

void initlog(int dev, struct superblock *sp)
{
    (void)dev;
    (void)sp;
}

void begin_op(void)
{
}

void end_op(void)
{
}

/*
 * log_write - Write buffer to disk immediately.
 *             Caller still holds the buffer reference.
 */
void log_write(struct buf *b)
{
    bwrite(b);
}
