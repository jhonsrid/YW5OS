/*
 * setup.c - Install yw5os to an IDE hard disk from a floppy boot.
 *
 * Writes boot1 + boot2 + kernel + filesystem to the hard disk, then
 * copies all files from the running (ramdisk) filesystem.  Only works
 * when booted from floppy -- the diskrw() syscall refuses if the
 * kernel is running from IDE.
 *
 * Hard disk layout (CHS 820/6/17 = 83640 sectors):
 *   sector 0          boot1.bin  (MBR + 0xAA55)
 *   sectors 1..63     boot2.bin  (stage 2)
 *   sectors 64..2047  kernel.elf
 *   sectors 2048..    filesystem (4 KiB blocks)
 */

#include "ulib.h"

/* ---- Filesystem constants (must match kernel/include/fs.h) ---- */
#define BSIZE        4096
#define NDIRECT      11
#define NINDIRECT    (BSIZE / sizeof(uint32))
#define FSMAGIC      0x10203040
#define T_DIR        1
#define T_FILE       2
#define T_DEVICE     3

struct superblock {
    uint32 magic;
    uint32 size;
    uint32 nblocks;
    uint32 ninodes;
    uint32 nlog;
    uint32 logstart;
    uint32 inodestart;
    uint32 bmapstart;
};

/* ---- Disk geometry ---- */
#define DISK_SECTORS   83640
#define BOOT2_LBA      1
#define KERN_LBA       64
#define KERN_SECTORS   256       /* what boot2.S loads from floppy */
#define FS_LBA         2048
#define SECT_PER_BLK   (BSIZE / 512)

/* ---- Target filesystem parameters ---- */
#define T_FSSIZE       ((DISK_SECTORS - FS_LBA) / SECT_PER_BLK)
#define T_NINODES      1024
#define T_IPB          (BSIZE / sizeof(struct dinode))
#define T_BPB          (BSIZE * 8)

/* On-disk inode -- must match kernel struct dinode (64 bytes) */
struct dinode {
    uint16 type;
    uint16 major;
    uint16 mode;
    uint16 nlink;
    uint32 size;
    uint32 addrs[NDIRECT + 2];
};

/* Target FS state */
static uint32 t_freeblock;     /* next data block to allocate */
static uint32 t_freeinode;     /* next inode number to allocate */
static uint32 t_ninodeblocks;
static uint32 t_nmeta;

static struct superblock t_sb;
static char blk[BSIZE];        /* scratch buffer */
static char blk2[BSIZE];       /* second scratch buffer */

/* ---- Low-level target disk I/O ---- */

static void t_wsect(uint32 lba, void *data)
{
    if (diskrw(lba, data, 1, 1) < 0) {
        printf("sysinstall: disk write error at LBA %u\n", lba);
        exit(1);
    }
}

static void t_rsect(uint32 lba, void *data)
{
    if (diskrw(lba, data, 1, 0) < 0) {
        printf("sysinstall: disk read error at LBA %u\n", lba);
        exit(1);
    }
}

static void t_wblock(uint32 bno, void *data)
{
    uint32 lba = FS_LBA + bno * SECT_PER_BLK;
    for (int i = 0; i < SECT_PER_BLK; i++)
        t_wsect(lba + i, (char *)data + i * 512);
}

static void t_rblock(uint32 bno, void *data)
{
    uint32 lba = FS_LBA + bno * SECT_PER_BLK;
    for (int i = 0; i < SECT_PER_BLK; i++)
        t_rsect(lba + i, (char *)data + i * 512);
}

/* ---- Inode helpers ---- */

static void t_rinode(uint32 inum, struct dinode *ip)
{
    uint32 bn = t_sb.inodestart + inum / T_IPB;
    t_rblock(bn, blk2);
    *ip = ((struct dinode *)blk2)[inum % T_IPB];
}

static void t_winode(uint32 inum, struct dinode *ip)
{
    uint32 bn = t_sb.inodestart + inum / T_IPB;
    t_rblock(bn, blk2);
    ((struct dinode *)blk2)[inum % T_IPB] = *ip;
    t_wblock(bn, blk2);
}

static uint32 t_ialloc(uint16 type, uint16 major, uint16 mode)
{
    uint32 inum = t_freeinode++;
    struct dinode di;
    memset(&di, 0, sizeof(di));
    di.type = type;
    di.major = major;
    di.mode = mode;
    di.nlink = 1;
    t_winode(inum, &di);
    return inum;
}

/* Append data to an inode on the target disk */
static void t_iappend(uint32 inum, void *xp, int n)
{
    struct dinode din;
    t_rinode(inum, &din);

    uint32 off = din.size;
    char *p = (char *)xp;

    while (n > 0) {
        uint32 fbn = off / BSIZE;
        uint32 dblk;

        if (fbn < NDIRECT) {
            if (din.addrs[fbn] == 0)
                din.addrs[fbn] = t_freeblock++;
            dblk = din.addrs[fbn];
        } else if (fbn < NDIRECT + NINDIRECT) {
            /* Single indirect */
            if (din.addrs[NDIRECT] == 0) {
                din.addrs[NDIRECT] = t_freeblock++;
                memset(blk, 0, BSIZE);
                t_wblock(din.addrs[NDIRECT], blk);
            }
            char ibuf[BSIZE];
            t_rblock(din.addrs[NDIRECT], ibuf);
            uint32 *a = (uint32 *)ibuf;
            uint32 idx = fbn - NDIRECT;
            if (a[idx] == 0) {
                a[idx] = t_freeblock++;
                t_wblock(din.addrs[NDIRECT], ibuf);
            }
            dblk = a[idx];
        } else {
            printf("sysinstall: file too large (double indirect)\n");
            exit(1);
        }

        uint32 boff = off % BSIZE;
        uint32 chunk = BSIZE - boff;
        if ((uint32)n < chunk) chunk = n;

        t_rblock(dblk, blk);
        memcpy(blk + boff, p, chunk);
        t_wblock(dblk, blk);

        off += chunk;
        p += chunk;
        n -= chunk;
    }

    din.size = off;
    t_winode(inum, &din);
}

/* ---- Directory helpers ---- */

static uint32 t_mkdir(uint32 parent, const char *name)
{
    uint32 inum = t_ialloc(T_DIR, 0, 0755);
    struct dirent de;

    memset(&de, 0, sizeof(de));
    de.inum = inum;
    strcpy(de.name, ".");
    t_iappend(inum, &de, sizeof(de));

    memset(&de, 0, sizeof(de));
    de.inum = parent;
    strcpy(de.name, "..");
    t_iappend(inum, &de, sizeof(de));

    memset(&de, 0, sizeof(de));
    de.inum = inum;
    strncpy(de.name, name, DIRSIZ);
    t_iappend(parent, &de, sizeof(de));

    return inum;
}

static void t_mknod(uint32 dir, const char *name, uint16 major)
{
    uint32 inum = t_ialloc(T_DEVICE, major, 0666);
    struct dirent de;
    memset(&de, 0, sizeof(de));
    de.inum = inum;
    strncpy(de.name, name, DIRSIZ);
    t_iappend(dir, &de, sizeof(de));
}

static void t_addfile(uint32 dir, const char *name, uint16 mode,
                      const char *srcpath)
{
    int fd = open(srcpath, O_RDONLY);
    if (fd < 0) {
        printf("  skip: %s (cannot open)\n", srcpath);
        return;
    }
    uint32 inum = t_ialloc(T_FILE, 0, mode);
    struct dirent de;
    memset(&de, 0, sizeof(de));
    de.inum = inum;
    strncpy(de.name, name, DIRSIZ);
    t_iappend(dir, &de, sizeof(de));

    char fbuf[BSIZE];
    int cc;
    while ((cc = read(fd, fbuf, sizeof(fbuf))) > 0)
        t_iappend(inum, fbuf, cc);
    close(fd);
}

/* Write the bitmap marking blocks 0..t_freeblock-1 as used */
static void t_write_bitmap(void)
{
    uint32 nbitmap = T_FSSIZE / T_BPB + 1;
    for (uint32 b = 0; b < nbitmap; b++) {
        memset(blk, 0, BSIZE);
        uint32 base = b * T_BPB;
        for (uint32 i = 0; i < T_BPB && base + i < t_freeblock; i++)
            blk[i / 8] |= (1 << (i % 8));
        t_wblock(t_sb.bmapstart + b, blk);
    }
}

/* ---- Copy a directory tree from source fs ---- */

static void copy_dir(uint32 t_dir, const char *srcpath)
{
    int fd = open(srcpath, O_RDONLY);
    if (fd < 0) return;

    struct dirent de;
    while (read(fd, &de, sizeof(de)) == sizeof(de)) {
        if (de.inum == 0) continue;

        /* Extract null-terminated name */
        char name[DIRSIZ + 1];
        int i;
        for (i = 0; i < DIRSIZ && de.name[i]; i++)
            name[i] = de.name[i];
        name[i] = 0;

        /* Skip . and .. and /etc/install (boot payloads) */
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            continue;
        if (strcmp(srcpath, "/etc") == 0 && strcmp(name, "install") == 0)
            continue;

        /* Build source path (avoid "//" when srcpath is "/") */
        char path[256];
        int slen = strlen(srcpath);
        strcpy(path, srcpath);
        if (slen == 0 || srcpath[slen - 1] != '/')
            strcat(path, "/");
        strcat(path, name);

        struct stat st;
        int fd2 = open(path, O_RDONLY);
        if (fd2 < 0) continue;
        fstat(fd2, &st);
        close(fd2);

        if (st.type == T_DIR) {
            printf("  dir:  %s\n", path);
            uint32 sub = t_mkdir(t_dir, name);
            copy_dir(sub, path);
        } else if (st.type == T_DEVICE) {
            printf("  dev:  %s (major %u)\n", path, st.dev);
            /* stat.dev holds the filesystem dev, but for device nodes
               we need the major number. Re-read the raw dirent from
               the kernel's inode. Use a heuristic: match known names. */
            uint16 major = 0;
            if (strcmp(name, "console") == 0) major = 1;
            else if (strcmp(name, "null") == 0) major = 2;
            else if (strcmp(name, "zero") == 0) major = 3;
            else if (strcmp(name, "audio") == 0) major = 4;
            if (major) t_mknod(t_dir, name, major);
        } else {
            printf("  file: %s\n", path);
            t_addfile(t_dir, name, st.mode, path);
        }
    }
    close(fd);
}

/* ---- Read a host file into a malloc'd buffer ---- */

static char *readfile(const char *path, int *sizep)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    struct stat st;
    fstat(fd, &st);
    char *buf = malloc(st.size);
    if (!buf) { close(fd); return 0; }
    int off = 0;
    int cc;
    while ((cc = read(fd, buf + off, 4096)) > 0)
        off += cc;
    close(fd);
    *sizep = off;
    return buf;
}

/* ---- Main ---- */

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    printf("yw5os system installer\n\n");

    /* Safety: verify we're floppy-booted by trying a disk read */
    char tbuf[512];
    if (diskrw(0, tbuf, 1, 0) < 0) {
        printf("Error: not booted from floppy, or no IDE disk.\n");
        printf("sysinstall only works from a floppy boot.\n");
        exit(1);
    }
    printf("IDE hard disk detected.\n");
    printf("WARNING: This will ERASE the hard disk and install yw5os.\n");
    printf("Continue? (y/n) ");

    term_init();
    int c = term_getc();
    if (c != 'y' && c != 'Y') {
        printf("\nAborted.\n");
        exit(0);
    }
    printf("\n\nInstalling...\n\n");

    /* Step 1: Write boot1 (MBR) */
    printf("[1/6] Writing boot sector...\n");
    {
        int sz;
        char *boot1 = readfile("/etc/install/boot1.bin", &sz);
        if (!boot1 || sz < 512) {
            printf("Error: cannot read /etc/install/boot1.bin\n");
            exit(1);
        }
        t_wsect(0, boot1);
        free(boot1);
        printf("  boot1: 512 bytes -> sector 0\n");
    }

    /* Step 2: Write boot2 */
    printf("[2/6] Writing stage 2 bootloader...\n");
    {
        int sz;
        char *boot2 = readfile("/etc/install/boot2.bin", &sz);
        if (!boot2 || sz == 0) {
            printf("Error: cannot read /etc/install/boot2.bin\n");
            exit(1);
        }
        int nsect = (sz + 511) / 512;
        /* Zero-pad to sector boundary */
        for (int i = 0; i < nsect; i++) {
            memset(tbuf, 0, 512);
            int chunk = sz - i * 512;
            if (chunk > 512) chunk = 512;
            if (chunk > 0) memcpy(tbuf, boot2 + i * 512, chunk);
            t_wsect(BOOT2_LBA + i, tbuf);
        }
        /* Zero remaining sectors up to 63 */
        memset(tbuf, 0, 512);
        for (int i = nsect; i < 63; i++)
            t_wsect(BOOT2_LBA + i, tbuf);
        free(boot2);
        printf("  boot2: %d bytes -> sectors 1-%d\n", sz, nsect);
    }

    /* Step 3: Write kernel ELF (from preserved memory at 0x10000) */
    printf("[3/6] Writing kernel...\n");
    {
        char kbuf[512];
        for (int i = 0; i < KERN_SECTORS; i++) {
            if (readkimg(kbuf, i * 512, 512) < 0) {
                printf("Error: readkimg failed at offset %d\n", i * 512);
                exit(1);
            }
            t_wsect(KERN_LBA + i, kbuf);
        }
        /* Zero remaining kernel area */
        memset(kbuf, 0, 512);
        for (uint32 i = KERN_LBA + KERN_SECTORS; i < FS_LBA; i++)
            t_wsect(i, kbuf);
        printf("  kernel: %d sectors -> sectors %d-%d\n",
               KERN_SECTORS, KERN_LBA, KERN_LBA + KERN_SECTORS - 1);
    }

    /* Step 4: Create filesystem */
    printf("[4/6] Creating filesystem...\n");
    {
        uint32 nbitmap = T_FSSIZE / T_BPB + 1;
        t_ninodeblocks = T_NINODES / T_IPB + 1;
        t_nmeta = 2 + 0 + t_ninodeblocks + nbitmap;

        memset(&t_sb, 0, sizeof(t_sb));
        t_sb.magic = FSMAGIC;
        t_sb.size = T_FSSIZE;
        t_sb.nblocks = T_FSSIZE - t_nmeta;
        t_sb.ninodes = T_NINODES;
        t_sb.nlog = 0;
        t_sb.logstart = 2;
        t_sb.inodestart = 2;
        t_sb.bmapstart = 2 + t_ninodeblocks;

        t_freeblock = t_nmeta;
        t_freeinode = 1;

        printf("  fs: %u blocks (%u data), %u inodes\n",
               T_FSSIZE, t_sb.nblocks, T_NINODES);

        /* Zero metadata blocks */
        memset(blk, 0, BSIZE);
        for (uint32 i = 0; i < t_nmeta; i++)
            t_wblock(i, blk);

        /* Write superblock */
        memset(blk, 0, BSIZE);
        memcpy(blk, &t_sb, sizeof(t_sb));
        t_wblock(1, blk);

        /* Create root directory (inode 1) */
        uint32 rootino = t_ialloc(T_DIR, 0, 0755);
        struct dirent de;
        memset(&de, 0, sizeof(de));
        de.inum = rootino;
        strcpy(de.name, ".");
        t_iappend(rootino, &de, sizeof(de));
        memset(&de, 0, sizeof(de));
        de.inum = rootino;
        strcpy(de.name, "..");
        t_iappend(rootino, &de, sizeof(de));
    }

    /* Step 5: Copy files from running system */
    printf("[5/6] Copying files...\n");
    {
        /* Create the same directory structure and copy everything.
           We walk the source filesystem using normal open/read. */
        uint32 rootino = 1;
        copy_dir(rootino, "/");
    }

    /* Step 6: Write bitmap and verify */
    printf("[6/6] Finalizing...\n");
    t_write_bitmap();
    printf("  %u data blocks used\n", t_freeblock - t_nmeta);

    /* Verify: read back superblock */
    t_rblock(1, blk);
    struct superblock *vsb = (struct superblock *)blk;
    if (vsb->magic != FSMAGIC) {
        printf("Error: superblock verify failed!\n");
        exit(1);
    }

    /* Verify: boot signature */
    t_rsect(0, tbuf);
    if ((uint8)tbuf[510] != 0x55 || (uint8)tbuf[511] != 0xAA) {
        printf("Error: boot signature verify failed!\n");
        exit(1);
    }

    printf("\nInstallation complete!\n");
    printf("Remove the floppy disk and reboot.\n");
    return 0;
}
