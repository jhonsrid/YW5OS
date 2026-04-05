#pragma once

#include "types.h"
#include "buf.h"

void initlog(int dev, struct superblock *sp);
void begin_op(void);
void end_op(void);
void log_write(struct buf *b);
