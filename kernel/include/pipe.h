#pragma once

#include "types.h"

struct file;

#define PIPESIZE 512

struct pipe {
    char data[PIPESIZE];
    uint32 nread;       /* Number of bytes read */
    uint32 nwrite;      /* Number of bytes written */
    int readopen;       /* Read fd still open */
    int writeopen;      /* Write fd still open */
};

int  pipealloc(struct file **f0, struct file **f1);
void pipeclose(struct pipe *pi, int writable);
int  piperead(struct pipe *pi, char *addr, int n);
int  pipewrite(struct pipe *pi, char *addr, int n);
