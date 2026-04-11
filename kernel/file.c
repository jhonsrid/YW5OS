/*
 * file.c - File descriptor operations and device switch table
 */

#include "types.h"
#include "file.h"
#include "fs.h"
#include "stat.h"
#include "log.h"
#include "pipe.h"
#include "printf.h"
#include "uart.h"
#include "string.h"
#include "net.h"
#include "hostfs.h"

struct devsw devsw[NDEV];

static struct file ftable[NFILE];

void fileinit(void)
{
    for (int i = 0; i < NFILE; i++)
        ftable[i].ref = 0;
}

struct file *filealloc(void)
{
    for (int i = 0; i < NFILE; i++) {
        if (ftable[i].ref == 0) {
            ftable[i].ref = 1;
            return &ftable[i];
        }
    }
    return NULL;
}

struct file *filedup(struct file *f)
{
    if (f->ref < 1)
        panic("filedup");
    f->ref++;
    return f;
}

void fileclose(struct file *f)
{
    if (f->ref < 1)
        panic("fileclose");
    f->ref--;
    if (f->ref > 0)
        return;

    /* Last reference — clean up */
    struct file ff = *f;
    f->ref = 0;
    f->type = FD_NONE;

    if (ff.type == FD_PIPE)
        pipeclose((struct pipe *)ff.ip, ff.writable);
    else if (ff.type == FD_SOCKET)
        tcp_socket_close((struct tcb *)ff.ip);
    else if (ff.type == FD_REMOTE)
        hostfs_close(ff.major);
    else if (ff.type == FD_INODE) {
        begin_op();
        iput(ff.ip);
        end_op();
    }
}

/* Count unique open pipe objects. Each pipe has two fds (read +
 * write); we count each pipe once by only counting the writable
 * side. Used by SYS_meminfo. Each pipe is one kalloc'd page. */
int file_count_pipes(void)
{
    int n = 0;
    for (int i = 0; i < NFILE; i++) {
        if (ftable[i].ref > 0 && ftable[i].type == FD_PIPE &&
            ftable[i].writable)
            n++;
    }
    return n;
}

int filestat(struct file *f, struct stat *st)
{
    if (f->type == FD_INODE || f->type == FD_DEVICE) {
        ilock(f->ip);
        stati(f->ip, st);
        iunlock(f->ip);
        return 0;
    }
    if (f->type == FD_REMOTE)
        return hostfs_stat_rfd(f->major, st);
    return -1;
}

int fileread(struct file *f, char *addr, int n)
{
    if (!f->readable)
        return -1;

    if (f->type == FD_PIPE)
        return piperead((struct pipe *)f->ip, addr, n);

    if (f->type == FD_SOCKET)
        return tcp_socket_read((struct tcb *)f->ip, addr, n);

    if (f->type == FD_REMOTE)
        return hostfs_read(f->major, addr, &f->off, n);

    if (f->type == FD_DEVICE) {
        if (f->major < 0 || f->major >= NDEV || !devsw[f->major].read)
            return -1;
        return devsw[f->major].read(1, addr, n);
    }

    if (f->type == FD_INODE) {
        ilock(f->ip);
        int r = readi(f->ip, addr, f->off, n);
        if (r > 0)
            f->off += r;
        iunlock(f->ip);
        return r;
    }

    return -1;
}

int filewrite(struct file *f, char *addr, int n)
{
    if (!f->writable)
        return -1;

    if (f->type == FD_PIPE)
        return pipewrite((struct pipe *)f->ip, addr, n);

    if (f->type == FD_SOCKET)
        return tcp_socket_write((struct tcb *)f->ip, addr, n);

    if (f->type == FD_REMOTE)
        return hostfs_write(f->major, addr, &f->off, n);

    if (f->type == FD_DEVICE) {
        if (f->major < 0 || f->major >= NDEV || !devsw[f->major].write)
            return -1;
        return devsw[f->major].write(1, addr, n);
    }

    if (f->type == FD_INODE) {
        /* Write in chunks to stay within log limits */
        int max = ((BSIZE / sizeof(uint32)) - 1 - 1 - 2) / 2 * BSIZE;
        int i = 0;
        while (i < n) {
            int n1 = n - i;
            if (n1 > max)
                n1 = max;

            begin_op();
            ilock(f->ip);
            int r = writei(f->ip, addr + i, f->off, n1);
            if (r > 0)
                f->off += r;
            iunlock(f->ip);
            end_op();

            if (r != n1)
                break;
            i += r;
        }
        return (i == n) ? n : -1;
    }

    return -1;
}
