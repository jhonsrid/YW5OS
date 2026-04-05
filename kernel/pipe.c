/*
 * pipe.c - Pipe implementation
 *
 * Circular buffer with reader/writer sleep/wakeup.
 */

#include "types.h"
#include "pipe.h"
#include "file.h"
#include "kalloc.h"
#include "proc.h"
#include "printf.h"
#include "string.h"

int pipealloc(struct file **f0, struct file **f1)
{
    struct pipe *pi = NULL;
    *f0 = *f1 = NULL;

    *f0 = filealloc();
    if (*f0 == NULL)
        goto bad;
    *f1 = filealloc();
    if (*f1 == NULL)
        goto bad;

    pi = (struct pipe *)kalloc();
    if (pi == NULL)
        goto bad;

    pi->readopen = 1;
    pi->writeopen = 1;
    pi->nread = 0;
    pi->nwrite = 0;

    (*f0)->type = FD_PIPE;
    (*f0)->readable = 1;
    (*f0)->writable = 0;
    (*f0)->ip = (struct inode *)pi;  /* Stash pipe pointer in ip field */

    (*f1)->type = FD_PIPE;
    (*f1)->readable = 0;
    (*f1)->writable = 1;
    (*f1)->ip = (struct inode *)pi;

    return 0;

bad:
    if (*f0) fileclose(*f0);
    if (*f1) fileclose(*f1);
    if (pi) kfree(pi);
    return -1;
}

void pipeclose(struct pipe *pi, int writable)
{
    if (writable) {
        pi->writeopen = 0;
        wakeup(&pi->nread);
    } else {
        pi->readopen = 0;
        wakeup(&pi->nwrite);
    }

    if (!pi->readopen && !pi->writeopen)
        kfree(pi);
}

int pipewrite(struct pipe *pi, char *addr, int n)
{
    for (int i = 0; i < n; i++) {
        /* Wait for space in the buffer */
        while (pi->nwrite == pi->nread + PIPESIZE) {
            if (!pi->readopen || curproc->killed)
                return -1;
            wakeup(&pi->nread);
            sleep(&pi->nwrite);
        }
        pi->data[pi->nwrite++ % PIPESIZE] = addr[i];
    }

    wakeup(&pi->nread);
    return n;
}

int piperead(struct pipe *pi, char *addr, int n)
{
    /* Wait for data */
    while (pi->nread == pi->nwrite && pi->writeopen) {
        if (curproc->killed)
            return -1;
        sleep(&pi->nread);
    }

    int i;
    for (i = 0; i < n; i++) {
        if (pi->nread == pi->nwrite)
            break;
        addr[i] = pi->data[pi->nread++ % PIPESIZE];
    }

    wakeup(&pi->nwrite);
    return i;
}
