/*
 * mkfs.c - Build an xv6-compatible filesystem image (host tool).
 *
 * Usage: ./mkfs fs.img
 * Creates an empty filesystem with a root directory.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <assert.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

/* Minimal type definitions for host compilation */
typedef unsigned char  uint8;
typedef unsigned short uint16;
typedef unsigned int   uint32;

/* Include only the FS constants and structures, not our kernel headers */
#define BSIZE       4096
#define NDIRECT     11
#define NINDIRECT   (BSIZE / sizeof(uint32))
#define NDINDIRECT  (NINDIRECT * NINDIRECT)
#define MAXFILE     (NDIRECT + NINDIRECT + NDINDIRECT)
#define ROOTINO     1
#define DIRSIZ      127     /* must match kernel/include/fs.h */
#define T_DIR       1
#define T_FILE      2
#define T_DEVICE    3
#define FSMAGIC     0x10203040

struct superblock {
    uint32 magic, size, nblocks, ninodes, nlog, logstart, inodestart, bmapstart;
};

struct dinode {
    uint16 type, major, mode, nlink;
    uint32 size;
    uint32 addrs[NDIRECT + 2];
};

/* Named fs_dirent to avoid clashing with the host's <dirent.h>. */
struct fs_dirent {
    uint16 inum;
    char name[DIRSIZ];
};

#define IPB (BSIZE / sizeof(struct dinode))
#define IBLOCK(i, sb) ((i) / IPB + (sb).inodestart)
#define BPB (BSIZE * 8)
#define BBLOCK(b, sb) ((b) / BPB + (sb).bmapstart)

#define FSSIZE  10192   /* Total blocks (~40 MiB at 4096 B/block). Sized
                           to fit in the disk.img partition starting at
                           sector 2048 on a type-40 drive (CHS 820/6/17,
                           83640 sectors total). */
#define NINODES 1024

/* static_assert that dinode is 64 bytes */
_Static_assert(sizeof(struct dinode) == 64, "dinode must be 64 bytes");

static int fsfd;
static struct superblock sb;
static char zeroes[BSIZE];
static uint32 freeblock;

static void wsect(uint32 sec, void *buf)
{
    if (lseek(fsfd, sec * BSIZE, SEEK_SET) != sec * BSIZE) {
        perror("lseek");
        exit(1);
    }
    if (write(fsfd, buf, BSIZE) != BSIZE) {
        perror("write");
        exit(1);
    }
}

static void rsect(uint32 sec, void *buf)
{
    if (lseek(fsfd, sec * BSIZE, SEEK_SET) != sec * BSIZE) {
        perror("lseek");
        exit(1);
    }
    if (read(fsfd, buf, BSIZE) != BSIZE) {
        perror("read");
        exit(1);
    }
}

static void winode(uint32 inum, struct dinode *ip)
{
    char buf[BSIZE];
    uint32 bn = IBLOCK(inum, sb);
    rsect(bn, buf);
    struct dinode *dip = ((struct dinode *)buf) + (inum % IPB);
    *dip = *ip;
    wsect(bn, buf);
}

static uint32 ialloc(uint16 type, uint16 mode)
{
    static uint32 freeinode = 1;
    uint32 inum = freeinode++;
    struct dinode din;
    memset(&din, 0, sizeof(din));
    din.type = type;
    din.mode = mode;
    din.nlink = 1;
    din.size = 0;
    winode(inum, &din);
    return inum;
}

static void balloc(uint32 used)
{
    uint32 nbitmap = sb.size / BPB + 1;
    for (uint32 b = 0; b < nbitmap; b++) {
        char buf[BSIZE];
        memset(buf, 0, BSIZE);
        uint32 base = b * BPB;
        for (uint32 i = 0; i < BPB && base + i < used; i++)
            buf[i / 8] |= (1 << (i % 8));
        wsect(sb.bmapstart + b, buf);
    }
}

static void iappend(uint32 inum, void *xp, int n);

/* Create a subdirectory under parent_inum, return its inum */
static uint32 mkfs_mkdir(uint32 parent_inum, const char *name)
{
    uint32 inum = ialloc(T_DIR, 0755);
    struct fs_dirent de;

    /* . and .. */
    memset(&de, 0, sizeof(de));
    de.inum = inum;
    strcpy(de.name, ".");
    iappend(inum, &de, sizeof(de));
    memset(&de, 0, sizeof(de));
    de.inum = parent_inum;
    strcpy(de.name, "..");
    iappend(inum, &de, sizeof(de));

    /* Add entry in parent */
    memset(&de, 0, sizeof(de));
    de.inum = inum;
    strncpy(de.name, name, DIRSIZ);
    iappend(parent_inum, &de, sizeof(de));

    return inum;
}

/* Create a device node in a directory */
static void mkfs_mknod(uint32 dir_inum, const char *name, uint16 major)
{
    uint32 inum = ialloc(T_DEVICE, 0666);
    /* Set major in the inode */
    char buf[BSIZE];
    uint32 bn = IBLOCK(inum, sb);
    rsect(bn, buf);
    struct dinode *dip = (struct dinode *)buf + (inum % IPB);
    dip->major = major;
    wsect(bn, buf);

    struct fs_dirent de;
    memset(&de, 0, sizeof(de));
    de.inum = inum;
    strncpy(de.name, name, DIRSIZ);
    iappend(dir_inum, &de, sizeof(de));
    printf("mkfs:   %s (device major=%d)\n", name, major);
}

/* Add a host file to a directory in the FS image */
static void mkfs_addfile(uint32 dir_inum, const char *name, const char *hostpath)
{
    int fd = open(hostpath, O_RDONLY);
    if (fd < 0) { fprintf(stderr, "mkfs: cannot open %s\n", hostpath); return; }

    uint32 inum = ialloc(T_FILE, 0644);
    struct fs_dirent de;
    memset(&de, 0, sizeof(de));
    de.inum = inum;
    strncpy(de.name, name, DIRSIZ);
    iappend(dir_inum, &de, sizeof(de));

    char filebuf[BSIZE];
    int cc;
    while ((cc = read(fd, filebuf, sizeof(filebuf))) > 0)
        iappend(inum, filebuf, cc);
    close(fd);
    printf("mkfs:   %s (%s)\n", name, hostpath);
}

/* Scan a host directory and add every regular file to the given
 * yw5os directory inode. Skips subdirectories, dot-files, and
 * files that can't be opened. Returns the number of files added. */
static int mkfs_adddir(uint32 dir_inum, const char *hostdir)
{
    DIR *d = opendir(hostdir);
    if (!d) return 0;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;  /* skip . .. .hidden */
        /* Skip build artifacts. */
        int nlen = strlen(de->d_name);
        if (nlen > 2 && strcmp(de->d_name + nlen - 2, ".o") == 0) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", hostdir, de->d_name);
        struct stat st;
        if (stat(path, &st) < 0) continue;
        if (!S_ISREG(st.st_mode)) continue;  /* skip dirs, symlinks, etc. */
        mkfs_addfile(dir_inum, de->d_name, path);
        count++;
    }
    closedir(d);
    return count;
}

/* Like mkfs_adddir but also creates yw5os subdirectories for each
 * host subdirectory (one level deep only). */
static int mkfs_adddir_recursive(uint32 dir_inum, const char *hostdir)
{
    DIR *d = opendir(hostdir);
    if (!d) return 0;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", hostdir, de->d_name);
        struct stat st;
        if (stat(path, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)) {
            uint32 subdir = mkfs_mkdir(dir_inum, de->d_name);
            count += mkfs_adddir(subdir, path);
        } else if (S_ISREG(st.st_mode)) {
            mkfs_addfile(dir_inum, de->d_name, path);
            count++;
        }
    }
    closedir(d);
    return count;
}

static void iappend(uint32 inum, void *xp, int n)
{
    char buf[BSIZE];
    struct dinode din;
    uint32 bn = IBLOCK(inum, sb);
    rsect(bn, buf);
    din = *((struct dinode *)buf + (inum % IPB));

    uint32 off = din.size;
    char *p = (char *)xp;

    while (n > 0) {
        uint32 fbn = off / BSIZE;
        assert(fbn < MAXFILE);

        uint32 blk;
        if (fbn < NDIRECT) {
            if (din.addrs[fbn] == 0)
                din.addrs[fbn] = freeblock++;
            blk = din.addrs[fbn];
        } else if (fbn < NDIRECT + NINDIRECT) {
            /* Single indirect */
            if (din.addrs[NDIRECT] == 0)
                din.addrs[NDIRECT] = freeblock++;
            char ibuf[BSIZE];
            rsect(din.addrs[NDIRECT], ibuf);
            uint32 *a = (uint32 *)ibuf;
            if (a[fbn - NDIRECT] == 0) {
                a[fbn - NDIRECT] = freeblock++;
                wsect(din.addrs[NDIRECT], ibuf);
            }
            blk = a[fbn - NDIRECT];
        } else {
            /* Double indirect */
            uint32 fbn2 = fbn - NDIRECT - NINDIRECT;
            if (din.addrs[NDIRECT + 1] == 0)
                din.addrs[NDIRECT + 1] = freeblock++;
            char ibuf[BSIZE];
            rsect(din.addrs[NDIRECT + 1], ibuf);
            uint32 *a = (uint32 *)ibuf;
            uint32 idx1 = fbn2 / NINDIRECT;
            uint32 idx2 = fbn2 % NINDIRECT;
            if (a[idx1] == 0) {
                a[idx1] = freeblock++;
                wsect(din.addrs[NDIRECT + 1], ibuf);
            }
            char ibuf2[BSIZE];
            rsect(a[idx1], ibuf2);
            uint32 *a2 = (uint32 *)ibuf2;
            if (a2[idx2] == 0) {
                a2[idx2] = freeblock++;
                wsect(a[idx1], ibuf2);
            }
            blk = a2[idx2];
        }

        uint32 n1 = BSIZE - (off % BSIZE);
        if ((uint32)n < n1)
            n1 = n;

        rsect(blk, buf);
        memcpy(buf + (off % BSIZE), p, n1);
        wsect(blk, buf);

        n -= n1;
        off += n1;
        p += n1;
    }

    din.size = off;
    winode(inum, &din);
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "usage: mkfs fs.img [files...]\n");
        exit(1);
    }

    assert(BSIZE % sizeof(struct dinode) == 0);
    /* dirent is 130 bytes (2 + 127, padded for u16 alignment) and
       does NOT divide BSIZE evenly — that's fine: both iappend
       (mkfs) and readi (kernel) handle block-spanning records by
       splitting at the boundary. */

    fsfd = open(argv[1], O_RDWR | O_CREAT | O_TRUNC, 0666);
    if (fsfd < 0) {
        perror(argv[1]);
        exit(1);
    }

    /* Compute layout */
    uint32 nbitmap = FSSIZE / (BSIZE * 8) + 1;
    uint32 ninodeblocks = NINODES / IPB + 1;
    uint32 nlog = 30;
    uint32 nmeta = 2 + nlog + nbitmap + ninodeblocks; /* boot + super + log + bitmap + inodes */
    uint32 nblocks = FSSIZE - nmeta;

    sb.magic = FSMAGIC;
    sb.size = FSSIZE;
    sb.nblocks = nblocks;
    sb.ninodes = NINODES;
    sb.nlog = nlog;
    sb.logstart = 2;
    sb.bmapstart = 2 + nlog;
    sb.inodestart = 2 + nlog + nbitmap;

    printf("mkfs: layout: meta %d (boot, super, log %d, bitmap %d, inode %d) data %d total %d\n",
           nmeta, nlog, nbitmap, ninodeblocks, nblocks, FSSIZE);

    freeblock = nmeta;

    /* Zero entire image */
    for (uint32 i = 0; i < FSSIZE; i++)
        wsect(i, zeroes);

    /* Write superblock */
    char buf[BSIZE];
    memset(buf, 0, BSIZE);
    memcpy(buf, &sb, sizeof(sb));
    wsect(1, buf);

    /* Create root directory (inode 1) */
    uint32 rootino = ialloc(T_DIR, 0755);
    assert(rootino == ROOTINO);

    /* Add "." and ".." entries */
    struct fs_dirent de;
    memset(&de, 0, sizeof(de));
    de.inum = rootino;
    strcpy(de.name, ".");
    iappend(rootino, &de, sizeof(de));

    memset(&de, 0, sizeof(de));
    de.inum = rootino;
    strcpy(de.name, "..");
    iappend(rootino, &de, sizeof(de));

    /* Fix root directory nlink (. points to self) */
    struct dinode din;
    memset(&din, 0, sizeof(din));
    uint32 bn = IBLOCK(rootino, sb);
    rsect(bn, buf);
    din = *((struct dinode *)buf + (rootino % IPB));
    din.nlink = 1;
    winode(rootino, &din);

    /* Create /bin directory */
    uint32 bindir = ialloc(T_DIR, 0755);
    {
        struct dinode din2;
        uint32 bn2 = IBLOCK(bindir, sb);
        rsect(bn2, buf);
        din2 = *((struct dinode *)buf + (bindir % IPB));
        din2.nlink = 1;
        winode(bindir, &din2);
    }
    /* Add . and .. to /bin */
    memset(&de, 0, sizeof(de));
    de.inum = bindir;
    strcpy(de.name, ".");
    iappend(bindir, &de, sizeof(de));
    memset(&de, 0, sizeof(de));
    de.inum = rootino;
    strcpy(de.name, "..");
    iappend(bindir, &de, sizeof(de));
    /* Add /bin entry to root */
    memset(&de, 0, sizeof(de));
    de.inum = bindir;
    strcpy(de.name, "bin");
    iappend(rootino, &de, sizeof(de));

    /* Add user programs from command line */
    for (int i = 2; i < argc; i++) {
        /* Extract clean filename: strip path, leading _, and .bin suffix */
        char cleanname[DIRSIZ + 1];
        memset(cleanname, 0, sizeof(cleanname));
        const char *raw = argv[i];
        const char *slash = strrchr(raw, '/');
        if (slash) raw = slash + 1;
        if (raw[0] == '_') raw++;
        strncpy(cleanname, raw, DIRSIZ);
        /* Strip .bin suffix */
        char *dot = strrchr(cleanname, '.');
        if (dot && strcmp(dot, ".bin") == 0) *dot = 0;
        const char *name = cleanname;

        printf("mkfs: adding %s (from %s)\n", name, argv[i]);

        /* Read the binary file */
        int binfd = open(argv[i], O_RDONLY);
        if (binfd < 0) {
            perror(argv[i]);
            exit(1);
        }

        /* Create inode for the file */
        uint32 inum = ialloc(T_FILE, 0755);

        /* Add to /bin directory */
        memset(&de, 0, sizeof(de));
        de.inum = inum;
        strncpy(de.name, name, DIRSIZ);
        iappend(bindir, &de, sizeof(de));

        /* Copy file contents */
        char filebuf[BSIZE];
        int cc;
        while ((cc = read(binfd, filebuf, sizeof(filebuf))) > 0)
            iappend(inum, filebuf, cc);

        close(binfd);
    }

    /* Create /etc with boot config */
    printf("mkfs: creating /etc\n");
    uint32 etcdir = mkfs_mkdir(rootino, "etc");
    /* Write current build timestamp to /etc/epoch */
    {
        uint32 epoch_inum = ialloc(T_FILE, 0644);
        struct fs_dirent de;
        memset(&de, 0, sizeof(de));
        de.inum = epoch_inum;
        strncpy(de.name, "epoch", DIRSIZ);
        iappend(etcdir, &de, sizeof(de));
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%ld", (long)time(NULL));
        iappend(epoch_inum, tbuf, strlen(tbuf));
        printf("mkfs:   epoch=%s\n", tbuf);
    }
    /* Add /etc/autoexec.txt (boot services) */
    mkfs_addfile(etcdir, "autoexec.txt", "etc/autoexec.txt");
    /* Add /etc/1st.md (welcome message) */
    mkfs_addfile(etcdir, "1st.md", "etc/1st.md");

    /* Add README.md to root */
    mkfs_addfile(rootino, "README.md", "README.md");

    /* Create /dev with device nodes */
    printf("mkfs: creating /dev\n");
    uint32 devdir = mkfs_mkdir(rootino, "dev");
    mkfs_mknod(devdir, "console", 1);
    mkfs_mknod(devdir, "null", 2);
    mkfs_mknod(devdir, "zero", 3);
    mkfs_mknod(devdir, "audio", 4);

    /* Create /lib with shared library + TCC build artifacts */
    printf("mkfs: creating /lib\n");
    uint32 libdir = mkfs_mkdir(rootino, "lib");
    mkfs_addfile(libdir, "libc.so", "user/libc.so");
    mkfs_addfile(libdir, "crt1.o", "tcc_build/crt1.o");
    mkfs_addfile(libdir, "crti.o", "tcc_build/crti.o");
    mkfs_addfile(libdir, "crtn.o", "tcc_build/crtn.o");
    mkfs_addfile(libdir, "libc.a", "tcc_build/libc.a");
    mkfs_addfile(libdir, "libtcc1.a", "tcc_build/libtcc1_combined.a");

    /* Create /include from sysroot/include (with sys/ subdir). */
    printf("mkfs: creating /include\n");
    uint32 incdir = mkfs_mkdir(rootino, "include");
    mkfs_adddir_recursive(incdir, "sysroot/include");

    /* Create /tests from tests/ directory. */
    printf("mkfs: creating /tests\n");
    uint32 testdir = mkfs_mkdir(rootino, "tests");
    mkfs_adddir(testdir, "tests");

    /* Create /docs from DOCUMENTATION/ directory. */
    printf("mkfs: creating /docs\n");
    uint32 docdir = mkfs_mkdir(rootino, "docs");
    mkfs_adddir(docdir, "DOCUMENTATION");

    /* Create /media from media/ directory (if it exists). */
    printf("mkfs: creating /media\n");
    uint32 mediadir = mkfs_mkdir(rootino, "media");
    mkfs_adddir(mediadir, "media");

    /* Write bitmap */
    balloc(freeblock);

    printf("mkfs: wrote %d/%d data blocks\n", freeblock - nmeta, nblocks);

    close(fsfd);
    return 0;
}
