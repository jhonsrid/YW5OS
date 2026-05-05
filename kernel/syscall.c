/*
 * syscall.c - i386 syscall dispatcher and implementations
 *
 * ABI: int $0x80 with eax = syscall number, ebx/ecx/edx/esi/edi = args.
 * Return value goes back in eax. The trapframe is built by alltraps.
 */

#include "types.h"
#include "x86.h"
#include "trap.h"
#include "proc.h"
#include "fs.h"
#include "file.h"
#include "stat.h"
#include "log.h"
#include "pipe.h"
#include "vm.h"
#include "kalloc.h"
#include "printf.h"
#include "string.h"
#include "timer.h"
#include "elf.h"
#include "gdt.h"
#include "fbinfo.h"
#include "vga_mode13.h"
#include "opl3.h"
#include "net.h"
#include "klog.h"
#include "hostfs.h"
#include "buf.h"

extern int  console_readraw(void);
extern int  console_readraw_nb(void);
extern void console_set_fg(int pid);
extern int  audioflush(void);

#define A0(tf) ((tf)->ebx)
#define A1(tf) ((tf)->ecx)
#define A2(tf) ((tf)->edx)
#define A3(tf) ((tf)->esi)
#define A4(tf) ((tf)->edi)

/* True if curproc holds an open fd referring to the local kernel
 * console (a FD_DEVICE with major == CONSOLE). Used to gate syscalls
 * that touch hardware bound to whoever's at the keyboard/screen -- a
 * remote shell over telnet has only socket fds, so it would silently
 * steal keystrokes or fight over the framebuffer otherwise. */
static int proc_has_console(void)
{
    for (int fd = 0; fd < NOFILE; fd++) {
        struct file *f = curproc->ofile[fd];
        if (f && f->type == FD_DEVICE && f->major == CONSOLE)
            return 1;
    }
    return 0;
}

static int fdalloc(struct file *f)
{
    for (int fd = 0; fd < NOFILE; fd++) {
        if (curproc->ofile[fd] == 0) {
            curproc->ofile[fd] = f;
            return fd;
        }
    }
    return -1;
}

static int sys_read(int fd, char *buf, int n)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0)
        return -1;
    return fileread(curproc->ofile[fd], buf, n);
}

static int sys_write(int fd, char *buf, int n)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0)
        return -1;
    return filewrite(curproc->ofile[fd], buf, n);
}

static int sys_close(int fd)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0)
        return -1;
    fileclose(curproc->ofile[fd]);
    curproc->ofile[fd] = 0;
    return 0;
}

static int sys_dup(int fd)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0)
        return -1;
    struct file *f = curproc->ofile[fd];
    int newfd = fdalloc(filedup(f));
    if (newfd < 0) {
        fileclose(f);
        return -1;
    }
    return newfd;
}

static int sys_fstat(int fd, struct stat *st)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0)
        return -1;
    return filestat(curproc->ofile[fd], st);
}

static int useraddr_ok(uint32 va);    /* defined later in this file */
static void normalize_abs(char *out, int outsz, const char *in);
static int resolve_remote_relative(const char *path, char *out, int outsz);

static int sys_open(const char *path, int omode)
{
    if (!useraddr_ok((uint32)path))
        return -1;

    /* If we're inside the /host tree and `path` is relative,
       splice it onto the remote cwd so the rest of the function
       can treat it like an absolute /host/... path. */
    char rresolved[256];
    if (resolve_remote_relative(path, rresolved, sizeof(rresolved)))
        path = rresolved;

    /* /host paths bypass the disk filesystem entirely. */
    if (hostfs_is_remote_path(path)) {
        int rfd = hostfs_open(path, omode);
        if (rfd < 0) return -1;
        struct file *f = filealloc();
        if (!f) { hostfs_close(rfd); return -1; }
        int fd = fdalloc(f);
        if (fd < 0) { fileclose(f); hostfs_close(rfd); return -1; }
        f->type     = FD_REMOTE;
        f->major    = rfd;
        f->off      = 0;
        f->ip       = 0;
        f->readable = !(omode & O_WRONLY);
        f->writable = (omode & O_WRONLY) || (omode & O_RDWR);
        return fd;
    }

    begin_op();

    struct inode *ip;
    char name[DIRSIZ] = {0};

    if (omode & O_CREATE) {
        struct inode *dp = nameiparent(path, name);
        if (!dp) { end_op(); return -1; }
        ilock(dp);
        ip = dirlookup(dp, name, 0);
        if (ip) {
            iunlockput(dp);
            ilock(ip);
            if (ip->type == T_DIR && (omode & (O_WRONLY | O_RDWR))) {
                iunlockput(ip);
                end_op();
                return -1;
            }
        } else {
            ip = ialloc(dp->dev, T_FILE);
            if (!ip) { iunlockput(dp); end_op(); return -1; }
            ilock(ip);
            ip->mode  = 0644;
            ip->nlink = 1;
            iupdate(ip);
            dirlink(dp, name, ip->inum);
            iunlockput(dp);
        }
    } else {
        ip = namei(path);
        if (!ip) { end_op(); return -1; }
        ilock(ip);
        if (ip->type == T_DIR && (omode & (O_WRONLY | O_RDWR))) {
            iunlockput(ip);
            end_op();
            return -1;
        }
    }

    if (ip->type != T_DEVICE) {
        uint16 m = ip->mode >> 6;
        int want_read  = !(omode & O_WRONLY);
        int want_write = (omode & O_WRONLY) || (omode & O_RDWR);
        if (want_read && !(m & PERM_R))  { iunlockput(ip); end_op(); return -1; }
        if (want_write && !(m & PERM_W)) { iunlockput(ip); end_op(); return -1; }
    }
    if (ip->type == T_DEVICE && ip->major >= NDEV) {
        iunlockput(ip);
        end_op();
        return -1;
    }

    struct file *f = filealloc();
    if (!f) { iunlockput(ip); end_op(); return -1; }
    int fd = fdalloc(f);
    if (fd < 0) { fileclose(f); iunlockput(ip); end_op(); return -1; }

    if (ip->type == T_DEVICE) {
        f->type  = FD_DEVICE;
        f->major = ip->major;
    } else {
        f->type = FD_INODE;
        f->off  = 0;
    }
    f->ip       = ip;
    f->readable = !(omode & O_WRONLY);
    f->writable = (omode & O_WRONLY) || (omode & O_RDWR);

    if ((omode & O_TRUNC) && ip->type == T_FILE)
        itrunc(ip);

    iunlock(ip);
    end_op();
    return fd;
}

static int sys_mknod(const char *path, int major, int minor)
{
    if (!useraddr_ok((uint32)path)) return -1;
    char rresolved[256];
    if (resolve_remote_relative(path, rresolved, sizeof(rresolved)))
        path = rresolved;
    if (hostfs_is_remote_path(path))
        return -1;     /* /host is read-only in v1 */

    begin_op();
    char name[DIRSIZ] = {0};
    struct inode *dp = nameiparent(path, name);
    if (!dp) { end_op(); return -1; }
    ilock(dp);
    struct inode *ip = ialloc(dp->dev, T_DEVICE);
    if (!ip) { iunlockput(dp); end_op(); return -1; }
    ilock(ip);
    ip->major = major;
    ip->minor = minor;
    ip->mode  = 0666;
    ip->nlink = 1;
    iupdate(ip);
    dirlink(dp, name, ip->inum);
    iunlockput(dp);
    iunlockput(ip);
    end_op();
    return 0;
}

static int sys_mkdir(const char *path)
{
    if (!useraddr_ok((uint32)path)) return -1;
    char rresolved[256];
    if (resolve_remote_relative(path, rresolved, sizeof(rresolved)))
        path = rresolved;
    if (hostfs_is_remote_path(path))
        return -1;     /* /host is read-only in v1 */

    begin_op();
    char name[DIRSIZ] = {0};
    struct inode *dp = nameiparent(path, name);
    if (!dp) { end_op(); return -1; }
    ilock(dp);
    struct inode *ip = ialloc(dp->dev, T_DIR);
    if (!ip) { iunlockput(dp); end_op(); return -1; }
    ilock(ip);
    ip->mode  = 0755;
    ip->nlink = 1;
    iupdate(ip);
    dirlink(ip, ".",  ip->inum);
    dirlink(ip, "..", dp->inum);
    dirlink(dp, name, ip->inum);
    iunlockput(dp);
    iunlockput(ip);
    end_op();
    return 0;
}

static int sys_chdir(const char *path)
{
    if (!useraddr_ok((uint32)path)) return -1;

    /* Build the absolute target. Three cases:
     *   - absolute path  → just normalise
     *   - relative path while already inside /host → prepend cwd_remote
     *   - relative path on the disk fs → leave it as-is so the
     *     existing inode-based namei walks from curproc->cwd
     */
    char abs_path[256];
    int have_abs = 0;
    if (path[0] == '/') {
        normalize_abs(abs_path, sizeof(abs_path), path);
        have_abs = 1;
    } else if (curproc->cwd_remote[0]) {
        char tmp[400];
        int op = 0;
        for (int i = 0; curproc->cwd_remote[i] && op < (int)sizeof(tmp) - 1; i++)
            tmp[op++] = curproc->cwd_remote[i];
        if (op < (int)sizeof(tmp) - 1) tmp[op++] = '/';
        for (int i = 0; path[i] && op < (int)sizeof(tmp) - 1; i++)
            tmp[op++] = path[i];
        tmp[op] = 0;
        normalize_abs(abs_path, sizeof(abs_path), tmp);
        have_abs = 1;
    }

    /* Did we land on the remote tree? */
    if (have_abs && hostfs_is_remote_path(abs_path)) {
        struct stat st;
        if (hostfs_stat_path(abs_path, &st) < 0) return -1;
        if (st.type != T_DIR) return -1;

        int n = 0;
        while (abs_path[n] && n < (int)sizeof(curproc->cwd_remote) - 1) {
            curproc->cwd_remote[n] = abs_path[n];
            n++;
        }
        curproc->cwd_remote[n] = 0;

        /* Park the inode-cwd at the disk root for safety, in case
           any path-using syscall I forgot to teach about
           cwd_remote falls through to namei(). */
        begin_op();
        iput(curproc->cwd);
        curproc->cwd = iget(0, ROOTINO);
        ilock(curproc->cwd);
        iunlock(curproc->cwd);
        end_op();
        return 0;
    }

    /* Disk-fs chdir. */
    const char *use_path = have_abs ? abs_path : path;
    begin_op();
    struct inode *ip = namei(use_path);
    if (!ip) { end_op(); return -1; }
    ilock(ip);
    if (ip->type != T_DIR) {
        iunlockput(ip);
        end_op();
        return -1;
    }
    iunlock(ip);
    iput(curproc->cwd);
    curproc->cwd = ip;
    end_op();
    /* Leaving any previous remote cwd. */
    curproc->cwd_remote[0] = 0;
    return 0;
}

static int sys_unlink(const char *path)
{
    if (!useraddr_ok((uint32)path)) return -1;
    char rresolved[256];
    if (resolve_remote_relative(path, rresolved, sizeof(rresolved)))
        path = rresolved;
    if (hostfs_is_remote_path(path))
        return -1;     /* /host is read-only in v1 */

    begin_op();
    char name[DIRSIZ] = {0};
    struct inode *dp = nameiparent(path, name);
    if (!dp) { end_op(); return -1; }
    ilock(dp);
    if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) {
        iunlockput(dp);
        end_op();
        return -1;
    }
    uint32 off;
    struct inode *ip = dirlookup(dp, name, &off);
    if (!ip) { iunlockput(dp); end_op(); return -1; }
    ilock(ip);
    if (ip->nlink < 1)
        panic("unlink: nlink");
    if (ip->type == T_DIR) {
        struct dirent de;
        int empty = 1;
        for (uint32 doff = 0; doff < ip->size; doff += sizeof(de)) {
            readi(ip, (char *)&de, doff, sizeof(de));
            if (de.inum != 0) {
                if (!(de.name[0] == '.' && (de.name[1] == 0 ||
                      (de.name[1] == '.' && de.name[2] == 0)))) {
                    empty = 0;
                    break;
                }
            }
        }
        if (!empty) {
            iunlockput(ip);
            iunlockput(dp);
            end_op();
            return -1;
        }
    }
    struct dirent de;
    memset(&de, 0, sizeof(de));
    writei(dp, (char *)&de, off, sizeof(de));
    if (ip->type == T_DIR) {
        dp->nlink--;
        iupdate(dp);
    }
    iunlockput(dp);
    ip->nlink--;
    iupdate(ip);
    iunlockput(ip);
    end_op();
    return 0;
}

static int sys_link(const char *oldpath, const char *newpath)
{
    if (!useraddr_ok((uint32)oldpath) || !useraddr_ok((uint32)newpath))
        return -1;
    char roldbuf[256], rnewbuf[256];
    if (resolve_remote_relative(oldpath, roldbuf, sizeof(roldbuf)))
        oldpath = roldbuf;
    if (resolve_remote_relative(newpath, rnewbuf, sizeof(rnewbuf)))
        newpath = rnewbuf;
    if (hostfs_is_remote_path(oldpath) || hostfs_is_remote_path(newpath))
        return -1;     /* /host is read-only in v1 */

    begin_op();
    struct inode *ip = namei(oldpath);
    if (!ip) { end_op(); return -1; }
    ilock(ip);
    if (ip->type == T_DIR) {
        iunlockput(ip);
        end_op();
        return -1;
    }
    ip->nlink++;
    iupdate(ip);
    iunlock(ip);

    char name[DIRSIZ] = {0};
    struct inode *dp = nameiparent(newpath, name);
    if (!dp) goto bad;
    ilock(dp);
    dirlink(dp, name, ip->inum);
    iunlockput(dp);
    iput(ip);
    end_op();
    return 0;
bad:
    ilock(ip);
    ip->nlink--;
    iupdate(ip);
    iunlockput(ip);
    end_op();
    return -1;
}

static int sys_pipe(int *fdarray)
{
    struct file *rf, *wf;
    if (pipealloc(&rf, &wf) < 0)
        return -1;
    int fd0 = fdalloc(rf);
    if (fd0 < 0) { fileclose(rf); fileclose(wf); return -1; }
    int fd1 = fdalloc(wf);
    if (fd1 < 0) {
        curproc->ofile[fd0] = 0;
        fileclose(rf);
        fileclose(wf);
        return -1;
    }
    fdarray[0] = fd0;
    fdarray[1] = fd1;
    return 0;
}

#define MAXARG 16

/* Source-of-bytes abstraction for sys_exec(). The body of exec doesn't
 * care whether the binary lives on the disk fs or under /host -- both
 * cases just need: how big is it, and read N bytes at offset O. */
struct exec_src {
    int           kind;     /* 0 = disk inode, 1 = hostfs rfd */
    struct inode *ip;
    int           rfd;
};

static int exec_read(struct exec_src *src, void *buf, uint32 off, int n)
{
    if (src->kind == 0)
        return readi(src->ip, (char *)buf, off, (uint32)n);
    uint32 o = off;
    return hostfs_read(src->rfd, (char *)buf, &o, n);
}

static uint32 exec_size(struct exec_src *src)
{
    if (src->kind == 0)
        return src->ip->size;
    int sz = hostfs_filesize(src->rfd);
    return sz < 0 ? 0 : (uint32)sz;
}

static int loadseg(pde_t *pgdir, uint32 vaddr, struct exec_src *src,
                   uint32 offset, uint32 filesz, uint32 memsz, uint32 perm)
{
    for (uint32 off = 0; off < memsz; off += PAGE_SIZE) {
        char *page = (char *)kalloc();
        if (!page) return -1;
        memset(page, 0, PAGE_SIZE);
        if (off < filesz) {
            uint32 n = PAGE_SIZE;
            if (filesz - off < n) n = filesz - off;
            if (exec_read(src, page, offset + off, (int)n) != (int)n) {
                kfree(page);
                return -1;
            }
        }
        if (mappages(pgdir, vaddr + off, PAGE_SIZE, V2P(page), perm) < 0) {
            kfree(page);
            return -1;
        }
    }
    return 0;
}


/* Cheap check that a user VA is at least within the user's allocated
   range. Doesn't catch unmapped pages within range, but rejects obvious
   garbage. KERNBASE is the highest user-reachable address + 1. */
static int useraddr_ok(uint32 va)
{
    return va != 0 && va < KERNBASE && va < USER_BASE + curproc->sz;
}

/* Normalise an absolute path: collapse "//" runs, drop "." segments,
 * pop one parent on "..", strip a trailing slash. The result is
 * always absolute and starts with "/". Out buffer must be at least
 * 2 bytes; truncates silently on overflow. */
static void normalize_abs(char *out, int outsz, const char *in)
{
    if (outsz < 2) return;
    int op = 0;
    out[op++] = '/';

    int i = 0;
    while (in[i]) {
        while (in[i] == '/') i++;
        if (!in[i]) break;

        char comp[64];
        int ci = 0;
        while (in[i] && in[i] != '/') {
            if (ci < (int)sizeof(comp) - 1)
                comp[ci++] = in[i];
            i++;
        }
        comp[ci] = 0;
        if (ci == 0) continue;

        if (comp[0] == '.' && comp[1] == 0) continue;
        if (comp[0] == '.' && comp[1] == '.' && comp[2] == 0) {
            /* Pop one trailing component, leaving the leading '/'. */
            if (op > 1) {
                op--;                              /* drop trailing '/' */
                while (op > 0 && out[op - 1] != '/')
                    op--;
            }
            continue;
        }

        if (op + ci + 1 >= outsz) return;          /* overflow */
        memmove(out + op, comp, ci);
        op += ci;
        if (op + 1 < outsz) out[op++] = '/';
    }

    if (op > 1 && out[op - 1] == '/')              /* strip trailing / */
        op--;
    out[op] = 0;
}

/* If the calling process is currently cd'd inside /host (i.e.
 * curproc->cwd_remote is set) and `path` is relative, build the
 * absolute remote path "<cwd_remote>/<path>" into `out`, normalise
 * it, and return 1 (caller should use `out` from now on). Returns
 * 0 if no remote-relative resolution is required, in which case
 * the caller should keep using the original `path` as-is. */
static int resolve_remote_relative(const char *path, char *out, int outsz)
{
    if (!curproc || curproc->cwd_remote[0] == 0)
        return 0;
    if (path[0] == '/')
        return 0;

    char tmp[400];
    int op = 0;
    for (int i = 0; curproc->cwd_remote[i] && op < (int)sizeof(tmp) - 1; i++)
        tmp[op++] = curproc->cwd_remote[i];
    if (op < (int)sizeof(tmp) - 1) tmp[op++] = '/';
    for (int i = 0; path[i] && op < (int)sizeof(tmp) - 1; i++)
        tmp[op++] = path[i];
    tmp[op] = 0;

    normalize_abs(out, outsz, tmp);
    return 1;
}

/* Copy a NUL-terminated string from user space into a kernel buffer,
 * stopping at the first NUL, the destination capacity, or the user's
 * allocation boundary -- whichever comes first. Always NUL-terminates.
 * Returns 0 on success, -1 if `uva` is not a valid user address. */
static int copy_str_from_user(char *dst, int dstmax, uint32 uva)
{
    if (dstmax <= 0 || !useraddr_ok(uva))
        return -1;
    uint32 user_top = USER_BASE + curproc->sz;
    /* Reject addresses below USER_BASE: they pass useraddr_ok's
       loose range check (which can't enforce the lower bound
       because initcode runs at VA 0) but aren't mapped for any
       real exec'd process.  Without this, avail would become
       very large and the loop below would read from unmapped VAs,
       causing a kernel page fault. */
    if (uva < USER_BASE || uva >= user_top)
        return -1;
    int avail = (int)(user_top - uva);
    if (avail > dstmax)
        avail = dstmax;
    int i;
    for (i = 0; i < avail - 1; i++) {
        char c = ((const char *)uva)[i];
        dst[i] = c;
        if (c == 0)
            return 0;
    }
    dst[i] = 0;
    return 0;
}

static int sys_exec(const char *path, char **argv)
{
    char  kargv[MAXARG][64];
    int   argc = 0;

    if (!useraddr_ok((uint32)path))
        return -1;

    /* Resolve relative paths against the remote cwd if applicable.
       The actual loader (exec_read / loadseg / exec_size) handles
       both disk inodes and hostfs rfds via the exec_src abstraction. */
    char rresolved[256];
    if (resolve_remote_relative(path, rresolved, sizeof(rresolved)))
        path = rresolved;

    if (argv) {
        if (!useraddr_ok((uint32)argv))
            return -1;
        for (; argc < MAXARG; argc++) {
            /* The argv[] array itself must be readable. */
            if (!useraddr_ok((uint32)&argv[argc]))
                return -1;
            char *s = argv[argc];
            if (s == 0)
                break;
            if (!useraddr_ok((uint32)s))
                return -1;
            int len = strlen(s);
            if (len >= 64) len = 63;
            memmove(kargv[argc], s, len);
            kargv[argc][len] = 0;
        }
    }

    /* Open the source. Two backends:
     *   - hostfs (/host/...): hostfs_open returns an rfd; no log txn.
     *   - disk fs:           namei + ilock the inode, inside begin_op.
     * From here on out, exec_read / exec_size hide which one we have. */
    struct exec_src src = { 0, 0, -1 };
    int log_active = 0;
    pde_t *newpg = 0;

    if (hostfs_is_remote_path(path)) {
        int rfd = hostfs_open(path, O_RDONLY);
        if (rfd < 0) return -1;
        src.kind = 1;
        src.rfd  = rfd;
    } else {
        begin_op();
        log_active = 1;
        struct inode *ip = namei(path);
        if (!ip) { end_op(); return -1; }
        ilock(ip);
        src.kind = 0;
        src.ip   = ip;
    }

    uint32 filesz = exec_size(&src);
    if (filesz == 0)
        goto bad;

    newpg = uvmcreate();
    if (!newpg) goto bad;

    uint32 perm = PTE_W | PTE_U;
    uint32 entry_addr = 0;
    uint32 end_addr   = 0;

    struct elfhdr elf;
    if (filesz >= sizeof(elf) &&
        exec_read(&src, &elf, 0, sizeof(elf)) == (int)sizeof(elf) &&
        elf.magic == ELF_MAGIC) {

        entry_addr = elf.entry;
        struct proghdr ph;
        for (uint32 i = 0; i < elf.phnum; i++) {
            uint32 phoff = elf.phoff + i * sizeof(ph);
            if (phoff + sizeof(ph) > filesz) goto bad;
            if (exec_read(&src, &ph, phoff, sizeof(ph)) != (int)sizeof(ph))
                goto bad;
            if (ph.type != PT_LOAD || ph.memsz == 0) continue;

            uint32 va_start = PGROUNDDOWN(ph.vaddr);
            uint32 va_end   = PGROUNDUP(ph.vaddr + ph.memsz);
            uint32 file_off = ph.off - (ph.vaddr - va_start);
            uint32 file_sz  = ph.filesz + (ph.vaddr - va_start);
            uint32 mem_sz   = va_end - va_start;

            if (loadseg(newpg, va_start, &src, file_off, file_sz, mem_sz, perm) < 0)
                goto bad;
            if (va_end > end_addr)
                end_addr = va_end;
        }
    } else {
        entry_addr = USER_BASE;
        end_addr   = USER_BASE + PGROUNDUP(filesz);
        if (loadseg(newpg, USER_BASE, &src, 0, filesz, filesz, perm) < 0)
            goto bad;
    }

    /* All bytes loaded into newpg -- release the source. */
    if (src.kind == 0) {
        iunlockput(src.ip);
        src.ip = 0;
    } else {
        hostfs_close(src.rfd);
        src.rfd = -1;
    }
    if (log_active) { end_op(); log_active = 0; }

    /* Map the shared library at 0x300000 into this process. */
    extern int shlib_map(pde_t *pgdir);
    if (shlib_map(newpg) < 0)
        goto bad;

    /* Stack pages above the loaded image. */
    #define EXEC_STACK_PAGES 4
    uint32 stackbase = PGROUNDUP(end_addr);
    void *stack_pa[EXEC_STACK_PAGES];
    for (int i = 0; i < EXEC_STACK_PAGES; i++) {
        stack_pa[i] = kalloc();
        if (!stack_pa[i]) {
            for (int j = 0; j < i; j++) kfree(stack_pa[j]);
            goto bad;
        }
        memset(stack_pa[i], 0, PAGE_SIZE);
        if (mappages(newpg, stackbase + i * PAGE_SIZE, PAGE_SIZE,
                     V2P(stack_pa[i]), perm) < 0) {
            for (int j = 0; j <= i; j++) kfree(stack_pa[j]);
            goto bad;
        }
    }

    uint32 sp     = stackbase + EXEC_STACK_PAGES * PAGE_SIZE;
    uint32 newsz  = end_addr - USER_BASE + EXEC_STACK_PAGES * PAGE_SIZE;

    /* Translate a user VA within the stack to a kernel pointer into
       the appropriate kalloc'd backing page. */
    #define STACK_PTR(va) \
        ((char *)stack_pa[((va) - stackbase) >> 12] + (((va) - stackbase) & 0xFFF))

    /* Lay out arg strings + argv pointers on the user stack.
       Build them in the kalloc'd backing pages, then translate to user
       VAs when storing pointers. */
    uint32 vsp = sp;
    uint32 uargv[MAXARG + 1];
    for (int i = argc - 1; i >= 0; i--) {
        int len = strlen(kargv[i]) + 1;
        vsp -= len;
        memmove(STACK_PTR(vsp), kargv[i], len);
        uargv[i] = vsp;
    }
    vsp &= ~3u;       /* word align */

    /* argv[argc] = 0 */
    vsp -= 4;
    *(uint32 *)STACK_PTR(vsp) = 0;
    for (int i = argc - 1; i >= 0; i--) {
        vsp -= 4;
        *(uint32 *)STACK_PTR(vsp) = uargv[i];
    }
    uint32 argv_addr = vsp;

    /*
     * cdecl entry: stack must look like
     *   [esp+0] = return address (we use 0xFFFFFFFF as sentinel -- _start
     *             never returns)
     *   [esp+4] = argc
     *   [esp+8] = argv
     */
    vsp -= 4;
    *(uint32 *)STACK_PTR(vsp) = argv_addr;
    vsp -= 4;
    *(uint32 *)STACK_PTR(vsp) = (uint32)argc;
    vsp -= 4;
    *(uint32 *)STACK_PTR(vsp) = 0xFFFFFFFFu;   /* fake return address */
    #undef STACK_PTR

    /* Switch address space, free the old. The Mode X user mapping
       (if any) lived in the old pgdir and is now gone, so release
       it -- the new program will need to call sys_fbmap again to
       acquire the framebuffer if it wants graphics. */
    pde_t *oldpg = curproc->pgdir;
    curproc->pgdir = newpg;
    curproc->sz    = newsz;
    proc_release_fb(curproc);

    /* Stash the basename of the exec'd image as the process name,
       for ps and kernel debug output. */
    {
        const char *base = path;
        for (const char *q = path; *q; q++)
            if (*q == '/') base = q + 1;
        int n = 0;
        while (base[n] && n < (int)sizeof(curproc->name) - 1) {
            curproc->name[n] = base[n];
            n++;
        }
        curproc->name[n] = 0;
    }

    curproc->tf->eip     = entry_addr;
    curproc->tf->useresp = vsp;
    curproc->tf->cs      = (UCODE_SEL) | 3;
    curproc->tf->ds      = (UDATA_SEL) | 3;
    curproc->tf->es      = curproc->tf->ds;
    curproc->tf->fs      = curproc->tf->ds;
    curproc->tf->gs      = curproc->tf->ds;
    curproc->tf->ss      = curproc->tf->ds;
    curproc->tf->eflags  = FL_IF;

    switchuvm(curproc);

    if (oldpg)
        uvmfree(oldpg, 0);

    return argc;

bad:
    if (newpg) uvmfree(newpg, 0);
    if (src.kind == 0 && src.ip) {
        iunlockput(src.ip);
        src.ip = 0;
    }
    if (src.kind == 1 && src.rfd >= 0) {
        hostfs_close(src.rfd);
        src.rfd = -1;
    }
    if (log_active) end_op();
    return -1;
}

void syscall(struct trapframe *tf)
{
    uint32 num = tf->eax;

    switch (num) {
    case SYS_exit:
        exit((int)A0(tf));
        panic("exit returned");
        break;
    case SYS_fork:
        tf->eax = (uint32)fork();
        break;
    case SYS_wait:
        tf->eax = (uint32)wait();
        break;
    case SYS_wait2:
        tf->eax = (uint32)wait2((int *)A0(tf));
        break;
    case SYS_waitnh:
        tf->eax = (uint32)wait_nohang((int *)A0(tf));
        break;
    case SYS_write:
        tf->eax = (uint32)sys_write((int)A0(tf), (char *)A1(tf), (int)A2(tf));
        break;
    case SYS_read:
        tf->eax = (uint32)sys_read((int)A0(tf), (char *)A1(tf), (int)A2(tf));
        break;
    case SYS_kill:
        tf->eax = (uint32)sendsig((int)A0(tf), (int)A1(tf));
        break;
    case SYS_exec:
        tf->eax = (uint32)sys_exec((const char *)A0(tf), (char **)A1(tf));
        break;
    case SYS_getpid:
        tf->eax = (uint32)curproc->pid;
        break;
    case SYS_sbrk: {
        uint32 addr = USER_BASE + curproc->sz;
        if (growproc((int)A0(tf)) < 0)
            tf->eax = (uint32)-1;
        else
            tf->eax = addr;
        break;
    }
    case SYS_open:
        tf->eax = (uint32)sys_open((const char *)A0(tf), (int)A1(tf));
        break;
    case SYS_close:
        tf->eax = (uint32)sys_close((int)A0(tf));
        break;
    case SYS_dup:
        tf->eax = (uint32)sys_dup((int)A0(tf));
        break;
    case SYS_pipe:
        tf->eax = (uint32)sys_pipe((int *)A0(tf));
        break;
    case SYS_fstat:
        tf->eax = (uint32)sys_fstat((int)A0(tf), (struct stat *)A1(tf));
        break;
    case SYS_mknod:
        tf->eax = (uint32)sys_mknod((const char *)A0(tf), (int)A1(tf), (int)A2(tf));
        break;
    case SYS_mkdir:
        tf->eax = (uint32)sys_mkdir((const char *)A0(tf));
        break;
    case SYS_chdir:
        tf->eax = (uint32)sys_chdir((const char *)A0(tf));
        break;
    case SYS_unlink:
        tf->eax = (uint32)sys_unlink((const char *)A0(tf));
        break;
    case SYS_link:
        tf->eax = (uint32)sys_link((const char *)A0(tf), (const char *)A1(tf));
        break;
    case SYS_lseek: {
        int fd     = (int)A0(tf);
        int offset = (int)A1(tf);
        int whence = (int)A2(tf);
        if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0) {
            tf->eax = (uint32)-1; break;
        }
        struct file *f = curproc->ofile[fd];
        if (f->type != FD_INODE && f->type != FD_REMOTE) {
            tf->eax = (uint32)-1; break;
        }
        int newoff;
        if      (whence == 0) newoff = offset;
        else if (whence == 1) newoff = f->off + offset;
        else if (whence == 2) {
            if (f->type == FD_INODE) {
                ilock(f->ip);
                newoff = f->ip->size + offset;
                iunlock(f->ip);
            } else {
                int sz = hostfs_filesize(f->major);
                if (sz < 0) { tf->eax = (uint32)-1; break; }
                newoff = sz + offset;
            }
        } else { tf->eax = (uint32)-1; break; }
        if (newoff < 0) { tf->eax = (uint32)-1; break; }
        f->off  = newoff;
        tf->eax = (uint32)newoff;
        break;
    }
    case SYS_stat: {
        const char  *path = (const char *)A0(tf);
        struct stat *st   = (struct stat *)A1(tf);
        if (!useraddr_ok((uint32)path) || !useraddr_ok((uint32)st)) {
            tf->eax = (uint32)-1; break;
        }
        char rresolved[256];
        if (resolve_remote_relative(path, rresolved, sizeof(rresolved)))
            path = rresolved;
        if (hostfs_is_remote_path(path)) {
            tf->eax = (uint32)hostfs_stat_path(path, st);
            break;
        }
        begin_op();
        struct inode *ip = namei(path);
        if (!ip) { end_op(); tf->eax = (uint32)-1; break; }
        ilock(ip);
        stati(ip, st);
        iunlockput(ip);
        end_op();
        tf->eax = 0;
        break;
    }
    case SYS_uptime:
        /* Centiseconds since boot. The internal `ticks` counter
         * runs at TICK_HZ Hz (1 ms tick); user space has long
         * assumed 100 Hz, so divide here to keep the ABI stable. */
        tf->eax = ticks / 10;
        break;
    case SYS_uptime_us:
        tf->eax = uptime_us();
        break;
    case SYS_fbvsync: {
        /* Hybrid sleep+spin vsync.
         *
         * Mode 13h's CRTC drives a ~70 Hz vretrace (≈14286 us). The
         * naive approach -- busy-poll port 0x3DA bit 3 -- burns up to
         * a full frame of CPU on every call. Instead we predict the
         * next vretrace edge from the last one we observed and yield
         * the CPU until ~500 us before that, then briefly busy-poll
         * the retrace bit to lock to the actual edge.
         *
         * The prediction self-corrects: if the prediction is wrong
         * (CRTC drift, scheduler jitter, sleep overshoot) the spin
         * waits at most one full frame, and we resync `last_vblank`
         * to the observed edge. If the retrace bit never asserts
         * (e.g. an emulator that doesn't drive it), the bounded spin
         * exits at the deadline rather than hanging.
         */
        static uint32 last_vblank;          /* uptime_us at last edge */
        const uint32 period_us = 14286;     /* 1/70 s, Mode 13h */

        sti();

        uint32 now = uptime_us();
        uint32 next = last_vblank + period_us;
        if ((int32)(next - now) > 1000) {
            uint32 target = next - 500;
            while ((int32)(uptime_us() - target) < 0) {
                if (curproc->killed || curproc->pending_sig) break;
                /* sti before yield -- yield's cli persists across the
                   context switch; without this the timer IRQ stays
                   masked, ticks freezes, uptime_us is clamped to
                   last_us, and the loop never exits. */
                sti();
                yield();
            }
        }

        /* Drain any in-progress retrace, then wait for the next
           rising edge. Both spins capped at one full frame. */
        uint32 deadline = uptime_us() + period_us + 1000;
        while ((inb(0x3DA) & 0x08) != 0) {
            if ((int32)(uptime_us() - deadline) >= 0) break;
        }
        deadline = uptime_us() + period_us + 1000;
        while ((inb(0x3DA) & 0x08) == 0) {
            if ((int32)(uptime_us() - deadline) >= 0) break;
        }
        last_vblank = uptime_us();

        cli();
        tf->eax = 0;
        break;
    }
    case SYS_shutdown: {
        /*
         * ACPI S5 (soft-off). On QEMU, the PM1a control register lives
         * at one of a couple of well-known I/O ports depending on the
         * machine type and version. The shutdown sequence is to write
         * SLP_EN | (SLP_TYP_S5 << 10) -- for QEMU's emulated PIIX4 and
         * Q35 chipsets, SLP_TYP_S5 = 0, so the value is just SLP_EN
         * (= 0x2000). We try the common ports in order; the first one
         * that's wired up powers the box off and we never return.
         */
        printf("shutdown: ACPI S5\n");
        outw(0x604,  0x2000);   /* QEMU PIIX (modern, PMBA = 0x600)   */
        outw(0xB004, 0x2000);   /* QEMU PIIX/Bochs (PMBA = 0xB000)     */
        outw(0x4004, 0x3400);   /* very old QEMU                        */
        /* If we got here, shutdown failed -- halt forever. */
        printf("shutdown: ACPI ports unresponsive, halting\n");
        cli();
        for (;;) hlt();
    }
    case SYS_getcwd: {
        char *ubuf = (char *)A0(tf);
        int size   = (int)A1(tf);
        if (size < 2) { tf->eax = (uint32)-1; break; }

        /* Inside /host? Just return the saved remote path string. */
        if (curproc->cwd_remote[0]) {
            int n = 0;
            while (curproc->cwd_remote[n] && n < size - 1) {
                ubuf[n] = curproc->cwd_remote[n];
                n++;
            }
            ubuf[n] = 0;
            tf->eax = (uint32)ubuf;
            break;
        }

        char path[256];
        int pos = 255;
        path[pos] = 0;

        begin_op();
        struct inode *cur = idup(curproc->cwd);
        while (cur->inum != ROOTINO) {
            ilock(cur);
            struct inode *parent = dirlookup(cur, "..", 0);
            if (!parent) { iunlock(cur); break; }
            ilock(parent);
            struct dirent de;
            char name[DIRSIZ + 1] = {0};
            for (uint32 off = 0; off < parent->size; off += sizeof(de)) {
                readi(parent, (char *)&de, off, sizeof(de));
                if (de.inum == cur->inum && de.name[0] != '.') {
                    for (int j = 0; j < DIRSIZ && de.name[j]; j++)
                        name[j] = de.name[j];
                    break;
                }
            }
            iunlock(parent);
            iunlockput(cur);
            cur = parent;
            int nlen = strlen(name);
            pos -= nlen;
            if (pos < 1) { iput(cur); end_op(); tf->eax = (uint32)-1; break; }
            memmove(path + pos, name, nlen);
            path[--pos] = '/';
        }
        iput(cur);
        end_op();
        if (pos == 255)
            path[--pos] = '/';
        int plen = 256 - pos;
        if (plen > size) plen = size - 1;
        memmove(ubuf, path + pos, plen);
        ubuf[plen] = 0;
        tf->eax = (uint32)ubuf;
        break;
    }
    case SYS_signal:
        tf->eax = (uint32)proc_signal((int)A0(tf), (sighandler_t)A1(tf));
        break;
    case SYS_sigret:
        sigreturn();
        break;
    case SYS_setclock:
        setclock(A0(tf));
        tf->eax = 0;
        break;
    case SYS_gettime:
        tf->eax = gettime();
        break;
    case SYS_dup2: {
        int oldfd = (int)A0(tf);
        int newfd = (int)A1(tf);
        if (oldfd < 0 || oldfd >= NOFILE || curproc->ofile[oldfd] == 0 ||
            newfd < 0 || newfd >= NOFILE) {
            tf->eax = (uint32)-1; break;
        }
        if (oldfd == newfd) { tf->eax = (uint32)newfd; break; }
        if (curproc->ofile[newfd])
            fileclose(curproc->ofile[newfd]);
        curproc->ofile[newfd] = filedup(curproc->ofile[oldfd]);
        tf->eax = (uint32)newfd;
        break;
    }
    case SYS_readraw:
        if (!proc_has_console()) { tf->eax = (uint32)-1; break; }
        tf->eax = (uint32)console_readraw();
        break;
    case SYS_readraw_nb:
        if (!proc_has_console()) { tf->eax = (uint32)-1; break; }
        tf->eax = (uint32)console_readraw_nb();
        break;
    case SYS_kbd_releases: {
        if (!proc_has_console()) { tf->eax = (uint32)-1; break; }
        extern void console_want_releases(int on);
        console_want_releases((int)A0(tf));
        tf->eax = 0;
        break;
    }
    case SYS_setfgpid:
        if (!proc_has_console()) { tf->eax = (uint32)-1; break; }
        console_set_fg((int)A0(tf));
        tf->eax = 0;
        break;
    case SYS_audioflush:
        tf->eax = (uint32)audioflush();
        break;
    case SYS_socket: {
        /* socket() -- allocate a TCB-backed file descriptor. We
         * ignore the BSD AF/type/proto args for now since the only
         * supported socket type is TCP/IPv4. */
        struct tcb *t = tcp_socket_open();
        if (!t) { tf->eax = (uint32)-1; break; }
        struct file *f = filealloc();
        if (!f) { tcp_socket_close(t); tf->eax = (uint32)-1; break; }
        f->type     = FD_SOCKET;
        f->readable = 1;
        f->writable = 1;
        f->ip       = (struct inode *)t;     /* reuse the slot */
        int fd = fdalloc(f);
        if (fd < 0) { fileclose(f); tf->eax = (uint32)-1; break; }
        tf->eax = (uint32)fd;
        break;
    }
    case SYS_bind: {
        int fd = (int)A0(tf);
        int port = (int)A1(tf);
        if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0 ||
            curproc->ofile[fd]->type != FD_SOCKET) {
            tf->eax = (uint32)-1; break;
        }
        tf->eax = (uint32)tcp_socket_bind(
            (struct tcb *)curproc->ofile[fd]->ip, (uint16)port);
        break;
    }
    case SYS_listen: {
        int fd = (int)A0(tf);
        if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0 ||
            curproc->ofile[fd]->type != FD_SOCKET) {
            tf->eax = (uint32)-1; break;
        }
        tf->eax = (uint32)tcp_socket_listen(
            (struct tcb *)curproc->ofile[fd]->ip);
        break;
    }
    case SYS_accept: {
        int fd = (int)A0(tf);
        if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0 ||
            curproc->ofile[fd]->type != FD_SOCKET) {
            tf->eax = (uint32)-1; break;
        }
        struct tcb *c = tcp_socket_accept(
            (struct tcb *)curproc->ofile[fd]->ip);
        if (!c) { tf->eax = (uint32)-1; break; }
        struct file *nf = filealloc();
        if (!nf) { tcp_socket_close(c); tf->eax = (uint32)-1; break; }
        nf->type     = FD_SOCKET;
        nf->readable = 1;
        nf->writable = 1;
        nf->ip       = (struct inode *)c;
        int newfd = fdalloc(nf);
        if (newfd < 0) { fileclose(nf); tf->eax = (uint32)-1; break; }
        tf->eax = (uint32)newfd;
        break;
    }
    case SYS_connect: {
        int fd = (int)A0(tf);
        uint32 ip = A1(tf);
        int port = (int)A2(tf);
        if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == 0 ||
            curproc->ofile[fd]->type != FD_SOCKET) {
            tf->eax = (uint32)-1; break;
        }
        tf->eax = (uint32)tcp_socket_connect(
            (struct tcb *)curproc->ofile[fd]->ip, ip, (uint16)port);
        break;
    }
    case SYS_ping: {
        uint32 ip = A0(tf);
        int seq = (int)A1(tf);
        tf->eax = (uint32)kping(ip, seq);
        break;
    }
    case SYS_rlog: {
        char ktag[KLOG_TAG_MAX];
        char kmsg[KLOG_MSG_MAX];
        if (copy_str_from_user(ktag, sizeof(ktag), A0(tf)) < 0 ||
            copy_str_from_user(kmsg, sizeof(kmsg), A1(tf)) < 0) {
            tf->eax = (uint32)-1; break;
        }
        /* %s avoids re-formatting any % chars in the user message. */
        klog(ktag, "%s", kmsg);
        tf->eax = 0;
        break;
    }
    case SYS_klog_dump: {
        /* The user can pass any max -- klog_dump internally caps at
           KLOG_NENTRIES. Clamp max for the address-range check so
           the multiply can't overflow. */
        struct klog_entry *out = (struct klog_entry *)A0(tf);
        int max = (int)A1(tf);
        if (max <= 0) { tf->eax = (uint32)-1; break; }
        int check = max > KLOG_NENTRIES ? KLOG_NENTRIES : max;
        if (!useraddr_ok((uint32)out) ||
            !useraddr_ok((uint32)out + check * sizeof(*out) - 1)) {
            tf->eax = (uint32)-1; break;
        }
        tf->eax = (uint32)klog_dump(out, max);
        break;
    }
    case SYS_ps: {
        /* The user can pass any max they like -- proc_ps internally
           caps at NPROC. We just need the bounds check not to
           overflow, so clamp max to NPROC for the address test. */
        struct ps_entry *out = (struct ps_entry *)A0(tf);
        int max = (int)A1(tf);
        if (max <= 0) { tf->eax = (uint32)-1; break; }
        int check = max > NPROC ? NPROC : max;
        if (!useraddr_ok((uint32)out) ||
            !useraddr_ok((uint32)out + check * sizeof(*out) - 1)) {
            tf->eax = (uint32)-1; break;
        }
        tf->eax = (uint32)proc_ps(out, max);
        break;
    }
    case SYS_meminfo: {
        /* struct meminfo has 14 uint32 fields. */
        uint32 *out = (uint32 *)A0(tf);
        if (!useraddr_ok((uint32)out) ||
            !useraddr_ok((uint32)out + 14 * sizeof(uint32) - 1)) {
            tf->eax = (uint32)-1; break;
        }
        extern char __end[];
        extern uint32 tcp_pool_bytes(void);
        extern uint32 hostfs_pool_bytes(void);
        extern int    file_count_pipes(void);
        extern uint32 ramdisk_size;
        extern uint32 ramdisk_pa;

        /* Kernel image copy: 320 KiB if floppy-booted and not yet reclaimed */
        extern int kmem_kimg_present(void);
        uint32 imgcopy = kmem_kimg_present() ? 256 * 512 : 0;

        uint32 user_total, nkstacks;
        proc_mem_usage(&user_total, &nkstacks);

        uint32 total = kmem_total_phys() + ramdisk_size + imgcopy;
        uint32 free  = kmem_free_pages() * PAGE_SIZE;

        /* Reserved: page 0 (null guard) + VGA/ROM hole. Not kernel,
           not free, not allocatable -- just address space the PC
           architecture takes away. */
        uint32 reserved = 0x1000 + (0x100000u - 0xA0000u);  /* 388 KiB */

        /* Kernel image: physical 0x100000..PGROUNDUP(__end). The BSS
           inside it holds the large static pools; break those out. */
        uint32 kern_end_phys = (V2P((uint32)__end) + PAGE_SIZE - 1)
                               & ~(PAGE_SIZE - 1);
        uint32 kern_image    = kern_end_phys - 0x100000u;
        uint32 kern_bufcache = NBUF * (uint32)sizeof(struct buf);
        uint32 kern_tcp      = tcp_pool_bytes();
        uint32 kern_hostfs   = hostfs_pool_bytes();
        uint32 kern_pools    = kern_bufcache + kern_tcp + kern_hostfs;
        uint32 kern_code     = kern_image > kern_pools
                                 ? kern_image - kern_pools : 0;

        /* Dynamic: pages consumed from the free pool since boot. */
        uint32 dyn_total = (kmem_initial_free() - kmem_free_pages())
                           * PAGE_SIZE;
        uint32 kstacks   = nkstacks * KSTACKSIZE;
        uint32 pipes     = (uint32)file_count_pipes() * PAGE_SIZE;
        uint32 dyn_other = dyn_total;
        if (dyn_other >= user_total + kstacks + pipes)
            dyn_other -= user_total + kstacks + pipes;
        else
            dyn_other = 0;

        out[0]  = total;
        out[1]  = free;
        out[2]  = reserved;
        out[3]  = kern_code;
        out[4]  = kern_bufcache;
        out[5]  = kern_tcp;
        out[6]  = kern_hostfs;
        out[7]  = 0;       /* kern_other -- computed user-side */
        out[8]  = user_total;
        out[9]  = kstacks;
        out[10] = pipes;
        out[11] = dyn_other;
        out[12] = ramdisk_size;
        out[13] = imgcopy;
        tf->eax = 0;
        break;
    }
    case SYS_statfs: {
        /* User-space struct statfs is five uint32 fields, in this
           order: bsize, blocks, bfree, inodes, ifree. We populate
           via separate stores so we don't depend on the user header
           layout. */
        uint32 *out = (uint32 *)A0(tf);
        if (!useraddr_ok((uint32)out) ||
            !useraddr_ok((uint32)out + 5 * sizeof(uint32) - 1)) {
            tf->eax = (uint32)-1; break;
        }
        out[0] = BSIZE;
        out[1] = sb.size;
        out[2] = fs_free_blocks();
        out[3] = sb.ninodes;
        out[4] = fs_free_inodes();
        tf->eax = 0;
        break;
    }
    case SYS_chmod: {
        const char *path = (const char *)A0(tf);
        uint16      mode = (uint16)A1(tf);
        if (!useraddr_ok((uint32)path)) { tf->eax = (uint32)-1; break; }
        char rresolved[256];
        if (resolve_remote_relative(path, rresolved, sizeof(rresolved)))
            path = rresolved;
        if (hostfs_is_remote_path(path)) {
            tf->eax = (uint32)-1; break;        /* /host is read-only */
        }
        begin_op();
        struct inode *ip = namei(path);
        if (!ip) { end_op(); tf->eax = (uint32)-1; break; }
        ilock(ip);
        ip->mode = mode & MODE_RWXALL;
        iupdate(ip);
        iunlockput(ip);
        end_op();
        tf->eax = 0;
        break;
    }
    case SYS_fbmap: {
        /* Enter VGA Mode 13h (320x200x256 linear) and map the VGA
         * memory window (0xA0000..0xAFFFF, 64 KiB) into the user's
         * address space. Chain-4 addressing makes this look like a
         * flat 64,000-byte buffer to the CPU: the user can do
         *   ((unsigned char *)fb)[y * 320 + x] = colour;
         * for per-pixel writes, or memset for solid fills. */
        if (!proc_has_console()) { tf->eax = (uint32)-1; break; }
        if (curproc->fb_mapped) {
            tf->eax = 0xA0000000u;
            break;
        }

        uint32 fb_va = 0xA0000000u;
        for (uint32 off = 0; off < VGA_MEMORY_SIZE; off += PAGE_SIZE) {
            if (mappages(curproc->pgdir, fb_va + off, PAGE_SIZE,
                         VGA_MEMORY_PHYS + off,
                         PTE_W | PTE_U | PTE_PCD) < 0) {
                tf->eax = (uint32)-1;
                goto fbmap_done;
            }
        }

        vga_enter_mode13();
        vga_palette_setup_332();

        curproc->fb_mapped = 1;
        tf->eax = fb_va;
fbmap_done:
        break;
    }
    case SYS_fbinfo: {
        struct fbinfo *uinfo = (struct fbinfo *)A0(tf);
        if (!uinfo || !useraddr_ok((uint32)uinfo)) {
            tf->eax = (uint32)-1;
            break;
        }
        uinfo->width  = VGA_MODE13_WIDTH;
        uinfo->height = VGA_MODE13_HEIGHT;
        uinfo->pitch  = VGA_MODE13_PITCH;
        uinfo->bpp    = 8;
        uinfo->size   = VGA_MODE13_BYTES;
        tf->eax = 0;
        break;
    }
    case SYS_fbflip:
        /* Mode 13h has no hardware page flipping (one screen fits
         * in the 64 KiB CPU window, no second buffer in VRAM).
         * Userland that wants double buffering allocates its own
         * back buffer in regular RAM and memcpys it to the LFB on
         * each frame, optionally vsync-locked via fbvsync. */
        tf->eax = 0;
        break;
    case SYS_opl3: {
        /* Single OPL3 register write. reg is 9-bit (bit 8 selects
         * the second register bank, OPL3-only). val is 8-bit. The
         * chip is initialised lazily on first call so the user
         * doesn't need a separate init syscall. */
        if (!opl3_is_initted())
            opl3_init();
        opl3_write((int)A0(tf), (int)A1(tf));
        tf->eax = 0;
        break;
    }
    case SYS_fbpresent: {
        /* Atomic vsync + dirty-rect blit.
         *
         * Sleeps until ~500us before predicted vblank (interrupts on,
         * can be preempted normally), then cli's and busy-locks to the
         * actual retrace edge, then blits the rect to the LFB without
         * preemption. With cli held the timer IRQ can't yank us mid-
         * blit, so the raster can't catch up to our writes -- that's
         * what was causing the residual tearing in bounce when the
         * 1 ms tick fell between fbvsync and the blit.
         *
         * The blit holds cli for ~50-300us at typical Mode 13h dirty
         * rect sizes, well below any IRQ deadline we care about.
         */
        if (!curproc->fb_mapped) {
            tf->eax = (uint32)-1;
            break;
        }
        uint32 src_va = A0(tf);
        int x = (int)A1(tf);
        int y = (int)A2(tf);
        int w = (int)A3(tf);
        int h = (int)A4(tf);

        if (x < 0)                       { w += x; x = 0; }
        if (y < 0)                       { h += y; y = 0; }
        if (x + w > VGA_MODE13_WIDTH)    w = VGA_MODE13_WIDTH  - x;
        if (y + h > VGA_MODE13_HEIGHT)   h = VGA_MODE13_HEIGHT - y;
        if (w <= 0 || h <= 0) { tf->eax = 0; break; }

        /* The blit reads src[row * 320 + col] for row in [y, y+h),
           col in [x, x+w). Bound the entire region against the user's
           allocation so a malicious caller can't trick the kernel into
           DMAing kernel memory into the framebuffer (which is itself
           user-readable via the fbmap). */
        uint32 first = src_va + (uint32)(y * VGA_MODE13_WIDTH + x);
        uint32 last  = src_va + (uint32)((y + h - 1) * VGA_MODE13_WIDTH
                                         + x + w - 1);
        if (last < first || !useraddr_ok(first) || !useraddr_ok(last)) {
            tf->eax = (uint32)-1;
            break;
        }

        /* Skip the vsync wait. The pre-sleep + vretrace busy-wait
           cost several ms per frame on slower CPUs / under emulators
           that don't drive port 0x3DA bit 3 the way real silicon
           does, and the speed hit is more painful than the tearing
           it avoids -- DOS Doom didn't vsync either. Apps that need
           tear-free output (e.g. the bounce demo) can call fbvsync
           explicitly before fbpresent. */
        cli();

        /* Blit src[y..y+h, x..x+w] → fb[y..y+h, x..x+w] row by row.
           Both src and the LFB are user mappings of curproc, so
           CR3 already points the right pgdir for these accesses. */
        unsigned char *src = (unsigned char *)src_va;
        unsigned char *fb  = (unsigned char *)0xA0000000u;
        for (int row = y; row < y + h; row++) {
            memmove(fb  + row * VGA_MODE13_WIDTH + x,
                    src + row * VGA_MODE13_WIDTH + x,
                    w);
        }

        sti();
        tf->eax = 0;
        break;
    }
    case SYS_usleep: {
        /* Sleep for N microseconds. For intervals >= 2ms, use the
         * timer-based sleep (process is SLEEPING, no CPU burn). For
         * very short intervals, yield-loop for sub-tick precision. */
        extern volatile uint32 ticks;
        uint32 us = A0(tf);
        uint32 ms = us / 1000;

        if (ms >= 2) {
            /* Timer-based sleep: set deadline and sleep. The timer
             * IRQ handler (timer_wake_sleepers) wakes us. */
            curproc->sleep_until = ticks + ms;
            sleep(&curproc->sleep_until);
        } else {
            /* Short delay: yield loop for sub-ms precision. */
            uint32 target = uptime_us() + us;
            while ((int32)(uptime_us() - target) < 0) {
                if (curproc->killed || curproc->pending_sig)
                    break;
                sti();
                yield();
            }
        }
        tf->eax = 0;
        break;
    }
    case SYS_settty: {
        /* settty(pid) -- set the tty_pid on fd 0's socket (if it is one).
           The shell calls this so Ctrl-C over telnet delivers SIGINT
           to the foreground child. Pass 0 to clear. */
        int tpid = (int)A0(tf);
        extern void tcp_set_tty_pid(struct tcb *t, int pid);
        struct file *f0 = curproc->ofile[0];
        if (f0 && f0->type == FD_SOCKET)
            tcp_set_tty_pid((struct tcb *)f0->ip, tpid);
        tf->eax = 0;
        break;
    }
    case SYS_fbpalette: {
        /* fbpalette(rgb) -- upload a 256-entry RGB palette to the VGA
           DAC. `rgb` points to 768 user-space bytes (R0,G0,B0,...,R255,
           G255,B255), each channel 0..255 (8-bit; the DAC scales to 6).
           Required for apps that ship their own palette.
           Process must already have the FB mapped. */
        if (!curproc->fb_mapped) { tf->eax = (uint32)-1; break; }
        const uint8 *urgb = (const uint8 *)A0(tf);
        if (!useraddr_ok((uint32)urgb) ||
            !useraddr_ok((uint32)urgb + 768 - 1)) {
            tf->eax = (uint32)-1;
            break;
        }
        extern void vga_palette_load_rgb(const uint8 *rgb);
        vga_palette_load_rgb(urgb);
        tf->eax = 0;
        break;
    }
    case SYS_resolve: {
        const char *name = (const char *)A0(tf);
        if (!useraddr_ok((uint32)name)) { tf->eax = 0; break; }
        extern uint32 dns_resolve(const char *name);
        tf->eax = dns_resolve(name);
        break;
    }
    case SYS_read_nb: {
        /* Non-blocking single-byte read from fd. Returns byte or -1. */
        int rfd = (int)A0(tf);
        if (rfd < 0 || rfd >= NOFILE || !curproc->ofile[rfd]) {
            tf->eax = (uint32)-1; break;
        }
        struct file *f = curproc->ofile[rfd];
        if (f->type == FD_DEVICE && f->major == CONSOLE) {
            tf->eax = (uint32)console_readraw_nb();
        } else if (f->type == FD_SOCKET) {
            extern int tcp_socket_read_nb(struct tcb *t);
            tf->eax = (uint32)tcp_socket_read_nb((struct tcb *)f->ip);
        } else {
            tf->eax = (uint32)-1;
        }
        break;
    }
    case SYS_diskrw: {
        /* Raw 512-byte sector I/O on the IDE hard disk.
           Only permitted when booted from floppy (ramdisk active)
           to prevent overwriting the running filesystem. */
        extern uint32 ramdisk_pa;
        extern int ide_raw_rw(uint32 lba, uint8 *buf, int write);
        if (!ramdisk_pa) { tf->eax = (uint32)-1; break; }

        uint32 lba     = A0(tf);
        uint8 *ubuf    = (uint8 *)A1(tf);
        uint32 nsect   = A2(tf);
        int    wr      = (int)A3(tf);
        if (nsect == 0 || nsect > 8) { tf->eax = (uint32)-1; break; }
        uint32 nbytes = nsect * 512;
        if (!useraddr_ok((uint32)ubuf) ||
            !useraddr_ok((uint32)ubuf + nbytes - 1)) {
            tf->eax = (uint32)-1; break;
        }
        static uint8 dkbuf[4096];
        for (uint32 i = 0; i < nsect; i++) {
            if (wr) {
                memmove(dkbuf, ubuf + i * 512, 512);
                if (ide_raw_rw(lba + i, dkbuf, 1) < 0) {
                    tf->eax = (uint32)-1; break;
                }
            } else {
                if (ide_raw_rw(lba + i, dkbuf, 0) < 0) {
                    tf->eax = (uint32)-1; break;
                }
                memmove(ubuf + i * 512, dkbuf, 512);
            }
        }
        tf->eax = 0;
        break;
    }
    case SYS_reclaimkimg: {
        /* Free the preserved kernel ELF pages and return them to the
           allocator. After this, readkimg() and sysinstall stop working. */
        extern int kmem_reclaim_kimg(void);
        int n = kmem_reclaim_kimg();
        tf->eax = (uint32)n;
        break;
    }
    case SYS_readkimg: {
        /* Read from the raw kernel ELF preserved at physical 0x10000.
           Only available when floppy-booted (ramdisk active). */
        extern uint32 ramdisk_pa;
        if (!ramdisk_pa) { tf->eax = (uint32)-1; break; }

        uint8 *ubuf  = (uint8 *)A0(tf);
        uint32 off   = A1(tf);
        uint32 len   = A2(tf);
        uint32 kimg_size = 256 * 512;  /* boot2.S loads 640 sectors */
        if (off >= kimg_size || len > kimg_size - off) {
            tf->eax = (uint32)-1; break;
        }
        if (!useraddr_ok((uint32)ubuf) ||
            !useraddr_ok((uint32)ubuf + len - 1)) {
            tf->eax = (uint32)-1; break;
        }
        uint8 *src = (uint8 *)P2V(0x10000 + off);
        memmove(ubuf, src, len);
        tf->eax = 0;
        break;
    }
    default:
        printf("pid %d: unknown syscall %u\n", curproc->pid, num);
        tf->eax = (uint32)-1;
        break;
    }

    if (curproc->killed)
        exit(-1);

    check_signals();
}
