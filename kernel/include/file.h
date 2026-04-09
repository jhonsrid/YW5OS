#pragma once

#include "types.h"

/* Forward declarations */
struct inode;
struct stat;

/* File types */
#define FD_NONE     0
#define FD_INODE    1
#define FD_DEVICE   2
#define FD_PIPE     3
#define FD_SOCKET   4
#define FD_REMOTE   5    /* /host mount, served by tools/hostfs.py */

#define NFILE   200     /* System-wide open file limit */
#define NOFILE  32      /* Per-process open file limit */
#define NDEV    10      /* Max device major numbers */

struct file {
    int type;
    int ref;
    int readable;
    int writable;
    struct inode *ip;
    uint32 off;
    int major;
};

/* Device switch table */
struct devsw {
    int (*read)(int, char *, int);
    int (*write)(int, char *, int);
};

extern struct devsw devsw[NDEV];

struct file *filealloc(void);
struct file *filedup(struct file *f);
void        fileclose(struct file *f);
int         fileread(struct file *f, char *addr, int n);
int         filewrite(struct file *f, char *addr, int n);
int         filestat(struct file *f, struct stat *st);

void        fileinit(void);
