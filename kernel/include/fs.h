#pragma once

/*
 * On-disk file system format (xv6-compatible).
 *
 * Block layout:
 *   [boot | super | log ... | bitmap ... | inodes ... | data ...]
 *
 * Compatible with both kernel and host (mkfs) compilation.
 */

#ifdef MKFS_HOST
#include <stdint.h>
typedef uint8_t  uint8;
typedef uint16_t uint16;
typedef uint32_t uint32;
#else
#include "types.h"
#endif

#define BSIZE       4096     /* Block size */
#define NDIRECT     11      /* Direct blocks per inode */
#define NINDIRECT   (BSIZE / sizeof(uint32))  /* 128 */
#define NDINDIRECT  (NINDIRECT * NINDIRECT)   /* 16384 */
#define MAXFILE     (NDIRECT + NINDIRECT + NDINDIRECT)  /* ~8 MB */

#define ROOTINO     1       /* Root inode number (0 is unused) */
#define DIRSIZ      127     /* Max filename length (struct dirent
                                is 2 + 127 = 129, padded to 130 by
                                u16 alignment of `inum`) */

/* Inode types */
#define T_DIR       1
#define T_FILE      2
#define T_DEVICE    3

/* File open flags */
#define O_RDONLY    0x000
#define O_WRONLY    0x001
#define O_RDWR      0x002
#define O_CREATE    0x200
#define O_TRUNC     0x400

/* Device numbers */
#define CONSOLE     1
#define DEV_NULL    2
#define DEV_ZERO    3
#define DEV_AUDIO   4

/* FS magic number */
#define FSMAGIC     0x10203040

/* Inodes per block */
#define IPB         (BSIZE / sizeof(struct dinode))

/* Block containing inode i */
#define IBLOCK(i, sb) ((i) / IPB + (sb).inodestart)

/* Bitmap bits per block */
#define BPB         (BSIZE * 8)

/* Block containing bit for block b */
#define BBLOCK(b, sb) ((b) / BPB + (sb).bmapstart)

/* Superblock -- always at block 1 */
struct superblock {
    uint32 magic;
    uint32 size;        /* Total blocks in filesystem */
    uint32 nblocks;     /* Number of data blocks */
    uint32 ninodes;     /* Number of inodes */
    uint32 nlog;        /* Number of log blocks */
    uint32 logstart;    /* Block number of first log block */
    uint32 inodestart;  /* Block number of first inode block */
    uint32 bmapstart;   /* Block number of first bitmap block */
};

/* File permission bits */
#define PERM_R  0x4     /* Read */
#define PERM_W  0x2     /* Write */
#define PERM_X  0x1     /* Execute */
#define MODE_RWXALL 0x1FF  /* rwxrwxrwx (9 bits, we only check owner bits) */

/* On-disk inode -- 64 bytes */
struct dinode {
    uint16 type;
    uint16 major;
    uint16 mode;        /* Permission bits (rwxrwxrwx, only owner bits checked) */
    uint16 nlink;
    uint32 size;
    uint32 addrs[NDIRECT + 2];  /* direct, indirect, double-indirect */
};

/* Directory entry -- 32 bytes */
struct dirent {
    uint16 inum;
    char name[DIRSIZ];
};

#ifndef MKFS_HOST
/* In-memory inode */
struct inode {
    uint32 dev;
    uint32 inum;
    int ref;
    int valid;      /* Has been read from disk */

    /* Copy of on-disk inode */
    uint16 type;
    uint16 major;
    uint16 mode;
    uint16 nlink;
    uint16 minor;       /* Not stored on disk -- only used for T_DEVICE at runtime */
    uint32 size;
    uint32 addrs[NDIRECT + 2];  /* direct, indirect, double-indirect */
};

#define NINODE  100

struct stat;  /* Forward declaration */

void        fsinit(int dev);
struct inode *ialloc(uint32 dev, uint16 type);
struct inode *iget(uint32 dev, uint32 inum);
struct inode *idup(struct inode *ip);
void        iput(struct inode *ip);
void        ilock(struct inode *ip);
void        iunlock(struct inode *ip);
void        iunlockput(struct inode *ip);
void        iupdate(struct inode *ip);
void        itrunc(struct inode *ip);
int         readi(struct inode *ip, char *dst, uint32 off, uint32 n);
int         writei(struct inode *ip, char *src, uint32 off, uint32 n);
void        stati(struct inode *ip, struct stat *st);

struct inode *dirlookup(struct inode *dp, const char *name, uint32 *poff);
int         dirlink(struct inode *dp, const char *name, uint32 inum);

struct inode *namei(const char *path);
struct inode *nameiparent(const char *path, char *name);

uint32 fs_free_blocks(void);
uint32 fs_free_inodes(void);

extern struct superblock sb;
#endif
