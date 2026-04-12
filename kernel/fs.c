/*
 * fs.c - Inode, directory, and pathname operations
 *
 * Based on xv6. Layers:
 *   1. Inode allocation/cache (ialloc, iget, iput, ilock, iunlock)
 *   2. Inode read/write (readi, writei)
 *   3. Directory (dirlookup, dirlink)
 *   4. Pathname resolution (namei, nameiparent)
 */

#include "types.h"
#include "fs.h"
#include "buf.h"
#include "log.h"
#include "stat.h"
#include "proc.h"
#include "printf.h"
#include "klog.h"
#include "string.h"
#include "x86.h"

struct superblock sb;

static struct inode icache[NINODE];

/* Forward declarations */
static uint32 bmap(struct inode *ip, uint32 bn);
/* Forward declaration */
struct inode *iget(uint32 dev, uint32 inum);

/*
 * fsinit - Read the superblock and initialize the filesystem.
 */
void fsinit(int dev)
{
    struct buf *b = bread(dev, 1);
    memcpy(&sb, b->data, sizeof(sb));
    brelse(b);

    if (sb.magic != FSMAGIC)
        panic("fsinit: invalid filesystem (bad magic %x)", sb.magic);

    klog("fsinit", "%u MiB (%u blocks @ %u B)",
         (sb.size * BSIZE) / (1024u * 1024u), sb.size, BSIZE);
    klog("fsinit", "nblocks=%u ninodes=%u nlog=%u",
         sb.nblocks, sb.ninodes, sb.nlog);
}

/* ---- Bitmap allocation ---- */

static uint32 balloc(uint32 dev)
{
    for (uint32 b = 0; b < sb.size; b += BPB) {
        struct buf *bp = bread(dev, BBLOCK(b, sb));
        for (uint32 bi = 0; bi < BPB && b + bi < sb.size; bi++) {
            uint32 m = 1 << (bi % 8);
            if ((bp->data[bi / 8] & m) == 0) {
                bp->data[bi / 8] |= m;
                log_write(bp);
                brelse(bp);
                struct buf *z = bread(dev, b + bi);
                memset(z->data, 0, BSIZE);
                log_write(z);
                brelse(z);
                return b + bi;
            }
        }
        brelse(bp);
    }
    panic("balloc: out of blocks");
    return 0;
}

static void bfree(uint32 dev, uint32 b)
{
    struct buf *bp = bread(dev, BBLOCK(b, sb));
    uint32 bi = b % BPB;
    uint32 m = 1 << (bi % 8);
    if ((bp->data[bi / 8] & m) == 0)
        panic("bfree: freeing free block %u", b);
    bp->data[bi / 8] &= ~m;
    log_write(bp);
    brelse(bp);
}

/* Walk the bitmap and count how many data blocks are still
 * available. Used by SYS_statfs / df. */
uint32 fs_free_blocks(void)
{
    uint32 free = 0;
    for (uint32 b = 0; b < sb.size; b += BPB) {
        struct buf *bp = bread(0, BBLOCK(b, sb));
        for (uint32 bi = 0; bi < BPB && b + bi < sb.size; bi++) {
            uint32 m = 1u << (bi % 8);
            if ((bp->data[bi / 8] & m) == 0)
                free++;
        }
        brelse(bp);
    }
    return free;
}

/* Walk the inode table and count free (type==0) entries. */
uint32 fs_free_inodes(void)
{
    uint32 free = 0;
    for (uint32 inum = 1; inum < sb.ninodes; inum++) {
        struct buf *bp = bread(0, IBLOCK(inum, sb));
        struct dinode *dip = (struct dinode *)bp->data + inum % IPB;
        if (dip->type == 0)
            free++;
        brelse(bp);
    }
    return free;
}

/* ---- Inode layer ---- */

struct inode *ialloc(uint32 dev, uint16 type)
{
    for (uint32 inum = 1; inum < sb.ninodes; inum++) {
        struct buf *bp = bread(dev, IBLOCK(inum, sb));
        struct dinode *dip = (struct dinode *)bp->data + inum % IPB;
        if (dip->type == 0) {
            memset(dip, 0, sizeof(*dip));
            dip->type = type;
            log_write(bp);
            brelse(bp);
            return iget(dev, inum);
        }
        brelse(bp);
    }
    panic("ialloc: no inodes");
    return NULL;
}

void iupdate(struct inode *ip)
{
    struct buf *bp = bread(ip->dev, IBLOCK(ip->inum, sb));
    struct dinode *dip = (struct dinode *)bp->data + ip->inum % IPB;
    dip->type = ip->type;
    dip->major = ip->major;
    dip->mode = ip->mode;
    dip->nlink = ip->nlink;
    dip->size = ip->size;
    memcpy(dip->addrs, ip->addrs, sizeof(ip->addrs));
    log_write(bp);
    brelse(bp);
}

struct inode *iget(uint32 dev, uint32 inum)
{
    struct inode *empty = NULL;

    for (int i = 0; i < NINODE; i++) {
        struct inode *ip = &icache[i];
        if (ip->ref > 0 && ip->dev == dev && ip->inum == inum) {
            ip->ref++;
            return ip;
        }
        if (empty == NULL && ip->ref == 0)
            empty = ip;
    }

    if (empty == NULL)
        panic("iget: no inodes");

    empty->dev = dev;
    empty->inum = inum;
    empty->ref = 1;
    empty->valid = 0;
    return empty;
}

struct inode *idup(struct inode *ip)
{
    ip->ref++;
    return ip;
}

void ilock(struct inode *ip)
{
    if (ip == NULL || ip->ref < 1)
        panic("ilock");

    if (!ip->valid) {
        struct buf *bp = bread(ip->dev, IBLOCK(ip->inum, sb));
        struct dinode *dip = (struct dinode *)bp->data + ip->inum % IPB;
        ip->type = dip->type;
        ip->major = dip->major;
        ip->mode = dip->mode;
        ip->nlink = dip->nlink;
        ip->minor = 0;
        ip->size = dip->size;
        memcpy(ip->addrs, dip->addrs, sizeof(ip->addrs));
        brelse(bp);
        ip->valid = 1;
        if (ip->type == 0)
            panic("ilock: no type");
    }
}

void iunlock(struct inode *ip)
{
    if (ip == NULL || ip->ref < 1)
        panic("iunlock");
    /* No actual lock to release on single-core */
}

void iput(struct inode *ip)
{
    if (ip->ref == 1 && ip->valid && ip->nlink == 0) {
        /* No links, no references -- free the inode */
        itrunc(ip);
        ip->type = 0;
        iupdate(ip);
        ip->valid = 0;
    }
    ip->ref--;
}

void iunlockput(struct inode *ip)
{
    iunlock(ip);
    iput(ip);
}

/* ---- Block mapping ---- */

static uint32 bmap(struct inode *ip, uint32 bn)
{
    uint32 addr;

    if (bn < NDIRECT) {
        if ((addr = ip->addrs[bn]) == 0)
            ip->addrs[bn] = addr = balloc(ip->dev);
        return addr;
    }

    bn -= NDIRECT;
    if (bn < NINDIRECT) {
        /* Single indirect */
        if ((addr = ip->addrs[NDIRECT]) == 0)
            ip->addrs[NDIRECT] = addr = balloc(ip->dev);
        struct buf *bp = bread(ip->dev, addr);
        uint32 *a = (uint32 *)bp->data;
        if ((addr = a[bn]) == 0) {
            a[bn] = addr = balloc(ip->dev);
            log_write(bp);
        }
        brelse(bp);
        return addr;
    }

    bn -= NINDIRECT;
    if (bn < NDINDIRECT) {
        /* Double indirect */
        if ((addr = ip->addrs[NDIRECT + 1]) == 0)
            ip->addrs[NDIRECT + 1] = addr = balloc(ip->dev);
        struct buf *bp = bread(ip->dev, addr);
        uint32 *a = (uint32 *)bp->data;
        uint32 idx1 = bn / NINDIRECT;
        uint32 idx2 = bn % NINDIRECT;
        if ((addr = a[idx1]) == 0) {
            a[idx1] = addr = balloc(ip->dev);
            log_write(bp);
        }
        brelse(bp);

        bp = bread(ip->dev, addr);
        a = (uint32 *)bp->data;
        if ((addr = a[idx2]) == 0) {
            a[idx2] = addr = balloc(ip->dev);
            log_write(bp);
        }
        brelse(bp);
        return addr;
    }

    panic("bmap: out of range");
    return 0;
}

void itrunc(struct inode *ip)
{
    for (int i = 0; i < NDIRECT; i++) {
        if (ip->addrs[i]) {
            bfree(ip->dev, ip->addrs[i]);
            ip->addrs[i] = 0;
        }
    }

    /* Free single indirect */
    if (ip->addrs[NDIRECT]) {
        struct buf *bp = bread(ip->dev, ip->addrs[NDIRECT]);
        uint32 *a = (uint32 *)bp->data;
        for (uint32 j = 0; j < NINDIRECT; j++) {
            if (a[j])
                bfree(ip->dev, a[j]);
        }
        brelse(bp);
        bfree(ip->dev, ip->addrs[NDIRECT]);
        ip->addrs[NDIRECT] = 0;
    }

    /* Free double indirect */
    if (ip->addrs[NDIRECT + 1]) {
        struct buf *bp = bread(ip->dev, ip->addrs[NDIRECT + 1]);
        uint32 *a = (uint32 *)bp->data;
        for (uint32 j = 0; j < NINDIRECT; j++) {
            if (a[j]) {
                struct buf *bp2 = bread(ip->dev, a[j]);
                uint32 *a2 = (uint32 *)bp2->data;
                for (uint32 k = 0; k < NINDIRECT; k++) {
                    if (a2[k])
                        bfree(ip->dev, a2[k]);
                }
                brelse(bp2);
                bfree(ip->dev, a[j]);
            }
        }
        brelse(bp);
        bfree(ip->dev, ip->addrs[NDIRECT + 1]);
        ip->addrs[NDIRECT + 1] = 0;
    }

    ip->size = 0;
    iupdate(ip);
}

/* ---- Read / Write ---- */

int readi(struct inode *ip, char *dst, uint32 off, uint32 n)
{
    if (off > ip->size || off + n < off)
        return 0;
    if (off + n > ip->size)
        n = ip->size - off;

    uint32 tot, m;
    for (tot = 0; tot < n; tot += m, off += m, dst += m) {
        struct buf *bp = bread(ip->dev, bmap(ip, off / BSIZE));
        m = BSIZE - off % BSIZE;
        if (n - tot < m)
            m = n - tot;
        memcpy(dst, bp->data + off % BSIZE, m);
        brelse(bp);
    }
    return tot;
}

int writei(struct inode *ip, char *src, uint32 off, uint32 n)
{
    if (off > ip->size || off + n < off)
        return -1;
    if (off + n > MAXFILE * BSIZE)
        return -1;

    uint32 tot, m;
    for (tot = 0; tot < n; tot += m, off += m, src += m) {
        struct buf *bp = bread(ip->dev, bmap(ip, off / BSIZE));
        m = BSIZE - off % BSIZE;
        if (n - tot < m)
            m = n - tot;
        memcpy(bp->data + off % BSIZE, src, m);
        log_write(bp);
        brelse(bp);
    }

    if (off > ip->size)
        ip->size = off;
    iupdate(ip);
    return tot;
}

void stati(struct inode *ip, struct stat *st)
{
    st->dev = ip->dev;
    st->ino = ip->inum;
    st->type = ip->type;
    st->mode = ip->mode;
    st->nlink = ip->nlink;
    st->size = ip->size;
}

/* ---- Directory layer ---- */

struct inode *dirlookup(struct inode *dp, const char *name, uint32 *poff)
{
    if (dp->type != T_DIR)
        panic("dirlookup: not DIR");

    struct dirent de;
    for (uint32 off = 0; off < dp->size; off += sizeof(de)) {
        if (readi(dp, (char *)&de, off, sizeof(de)) != sizeof(de))
            panic("dirlookup: read");
        if (de.inum == 0)
            continue;
        int match = 1;
        for (int i = 0; i < DIRSIZ; i++) {
            if (name[i] != de.name[i]) { match = 0; break; }
            if (name[i] == 0) break;
        }
        if (match) {
            if (poff)
                *poff = off;
            return iget(dp->dev, de.inum);
        }
    }
    return NULL;
}

int dirlink(struct inode *dp, const char *name, uint32 inum)
{
    /* Check that name is not already present */
    struct inode *ip = dirlookup(dp, name, NULL);
    if (ip != NULL) {
        iput(ip);
        return -1;
    }

    /* Find an empty dirent slot */
    struct dirent de;
    uint32 off;
    for (off = 0; off < dp->size; off += sizeof(de)) {
        if (readi(dp, (char *)&de, off, sizeof(de)) != sizeof(de))
            panic("dirlink: read");
        if (de.inum == 0)
            break;
    }

    /* Fill in the entry */
    memset(&de, 0, sizeof(de));
    de.inum = inum;
    for (int i = 0; i < DIRSIZ && name[i]; i++)
        de.name[i] = name[i];

    if (writei(dp, (char *)&de, off, sizeof(de)) != sizeof(de))
        panic("dirlink: write");

    return 0;
}

/* ---- Pathname resolution ---- */

/*
 * skipelem - Parse the next path element from path.
 *            Copies the element name into 'name' and returns
 *            a pointer to the rest of the path.
 */
static const char *skipelem(const char *path, char *name)
{
    while (*path == '/')
        path++;
    if (*path == 0)
        return NULL;

    const char *s = path;
    while (*path != '/' && *path != 0)
        path++;

    int len = path - s;
    if (len >= DIRSIZ) {
        memcpy(name, s, DIRSIZ);
    } else {
        memcpy(name, s, len);
        name[len] = 0;
    }

    while (*path == '/')
        path++;
    return path;
}

/*
 * namex - Common code for namei and nameiparent.
 *         If nameiparent is true, stop one level early and copy
 *         the final element into 'name'.
 */
static struct inode *namex(const char *path, int nameiparent, char *name)
{
    struct inode *ip;

    if (*path == '/') {
        ip = iget(0, ROOTINO);
    } else {
        ip = idup(curproc->cwd);
    }

    while ((path = skipelem(path, name)) != NULL) {
        ilock(ip);
        if (ip->type != T_DIR) {
            iunlockput(ip);
            return NULL;
        }
        if (nameiparent && *path == '\0') {
            /* Stop one level early */
            iunlock(ip);
            return ip;
        }
        struct inode *next = dirlookup(ip, name, NULL);
        iunlockput(ip);
        if (next == NULL)
            return NULL;
        ip = next;
    }

    if (nameiparent) {
        iput(ip);
        return NULL;
    }
    return ip;
}

struct inode *namei(const char *path)
{
    char name[DIRSIZ];
    return namex(path, 0, name);
}

struct inode *nameiparent(const char *path, char *name)
{
    return namex(path, 1, name);
}
