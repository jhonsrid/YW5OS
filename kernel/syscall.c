/*
 * syscall.c - System call dispatcher and implementations
 */

#include "types.h"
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
#include "fb.h"
#include "timer.h"
#include "elf.h"

/* Allocate a file descriptor for the given file */
static int fdalloc(struct file *f)
{
    for (int fd = 0; fd < NOFILE; fd++) {
        if (curproc->ofile[fd] == NULL) {
            curproc->ofile[fd] = f;
            return fd;
        }
    }
    return -1;
}

/* ---- Syscall implementations ---- */

static int sys_read(int fd, char *buf, int n)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == NULL)
        return -1;
    return fileread(curproc->ofile[fd], buf, n);
}

static int sys_write(int fd, char *buf, int n)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == NULL)
        return -1;
    return filewrite(curproc->ofile[fd], buf, n);
}

static int sys_close(int fd)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == NULL)
        return -1;
    fileclose(curproc->ofile[fd]);
    curproc->ofile[fd] = NULL;
    return 0;
}

static int sys_dup(int fd)
{
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == NULL)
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
    if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == NULL)
        return -1;
    return filestat(curproc->ofile[fd], st);
}

static int sys_open(const char *path, int omode)
{
    begin_op();

    struct inode *ip;
    char name[DIRSIZ] = {0};

    if (omode & O_CREATE) {
        struct inode *dp = nameiparent(path, name);
        if (dp == NULL) {
            end_op();
            return -1;
        }

        ilock(dp);

        /* Check if already exists */
        ip = dirlookup(dp, name, NULL);
        if (ip != NULL) {
            iunlockput(dp);
            ilock(ip);
            if (ip->type == T_DIR && (omode & (O_WRONLY | O_RDWR))) {
                iunlockput(ip);
                end_op();
                return -1;
            }
        } else {
            /* Create new file */
            ip = ialloc(dp->dev, T_FILE);
            if (ip == NULL) {
                iunlockput(dp);
                end_op();
                return -1;
            }
            ilock(ip);
            ip->mode = 0644;  /* rw-r--r-- default for files */
            ip->nlink = 1;
            iupdate(ip);
            dirlink(dp, name, ip->inum);
            iunlockput(dp);
        }
    } else {
        ip = namei(path);
        if (ip == NULL) {
            end_op();
            return -1;
        }
        ilock(ip);
        if (ip->type == T_DIR && (omode & (O_WRONLY | O_RDWR))) {
            iunlockput(ip);
            end_op();
            return -1;
        }
    }

    /* Check permissions (owner bits: mode >> 6 gives rwx for owner) */
    if (ip->type != T_DEVICE) {
        uint16 m = ip->mode >> 6;  /* Owner permission bits */
        int want_read = !(omode & O_WRONLY);  /* O_RDONLY(0) or O_RDWR needs read */
        int want_write = (omode & O_WRONLY) || (omode & O_RDWR);
        if (want_read && !(m & PERM_R)) {
            iunlockput(ip);
            end_op();
            return -1;
        }
        if (want_write && !(m & PERM_W)) {
            iunlockput(ip);
            end_op();
            return -1;
        }
    }

    if (ip->type == T_DEVICE && ip->major >= NDEV) {
        iunlockput(ip);
        end_op();
        return -1;
    }

    struct file *f = filealloc();
    if (f == NULL) {
        iunlockput(ip);
        end_op();
        return -1;
    }

    int fd = fdalloc(f);
    if (fd < 0) {
        fileclose(f);
        iunlockput(ip);
        end_op();
        return -1;
    }

    if (ip->type == T_DEVICE) {
        f->type = FD_DEVICE;
        f->major = ip->major;
    } else {
        f->type = FD_INODE;
        f->off = 0;
    }
    f->ip = ip;
    f->readable = !(omode & O_WRONLY);
    f->writable = (omode & O_WRONLY) || (omode & O_RDWR);

    if ((omode & O_TRUNC) && ip->type == T_FILE) {
        itrunc(ip);
    }

    iunlock(ip);
    end_op();
    return fd;
}

static int sys_mknod(const char *path, int major, int minor)
{
    begin_op();

    char name[DIRSIZ] = {0};
    struct inode *dp = nameiparent(path, name);
    if (dp == NULL) {
        end_op();
        return -1;
    }

    ilock(dp);

    struct inode *ip = ialloc(dp->dev, T_DEVICE);
    if (ip == NULL) {
        iunlockput(dp);
        end_op();
        return -1;
    }
    ilock(ip);
    ip->major = major;
    ip->minor = minor;
    ip->mode = 0666;  /* rw-rw-rw- for devices */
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
    begin_op();

    char name[DIRSIZ] = {0};
    struct inode *dp = nameiparent(path, name);
    if (dp == NULL) {
        end_op();
        return -1;
    }
    ilock(dp);

    struct inode *ip = ialloc(dp->dev, T_DIR);
    if (ip == NULL) {
        iunlockput(dp);
        end_op();
        return -1;
    }
    ilock(ip);
    ip->mode = 0755;  /* rwxr-xr-x for directories */
    ip->nlink = 1;
    iupdate(ip);

    /* "." and ".." entries */
    dirlink(ip, ".", ip->inum);
    dirlink(ip, "..", dp->inum);

    dirlink(dp, name, ip->inum);
    iunlockput(dp);
    iunlockput(ip);
    end_op();
    return 0;
}

static int sys_chdir(const char *path)
{
    begin_op();
    struct inode *ip = namei(path);
    if (ip == NULL) {
        end_op();
        return -1;
    }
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
    return 0;
}

static int sys_unlink(const char *path)
{
    begin_op();
    char name[DIRSIZ] = {0};
    struct inode *dp = nameiparent(path, name);
    if (dp == NULL) {
        end_op();
        return -1;
    }
    ilock(dp);

    /* Cannot unlink "." or ".." */
    if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) {
        iunlockput(dp);
        end_op();
        return -1;
    }

    uint32 off;
    struct inode *ip = dirlookup(dp, name, &off);
    if (ip == NULL) {
        iunlockput(dp);
        end_op();
        return -1;
    }
    ilock(ip);

    if (ip->nlink < 1)
        panic("unlink: nlink");

    /* Don't allow unlinking non-empty directories */
    if (ip->type == T_DIR) {
        /* Check if directory is empty (only . and ..) */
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

    /* Zero the directory entry */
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
    begin_op();

    struct inode *ip = namei(oldpath);
    if (ip == NULL) {
        end_op();
        return -1;
    }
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
    if (dp == NULL)
        goto bad;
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
    if (fd0 < 0) {
        fileclose(rf);
        fileclose(wf);
        return -1;
    }
    int fd1 = fdalloc(wf);
    if (fd1 < 0) {
        curproc->ofile[fd0] = NULL;
        fileclose(rf);
        fileclose(wf);
        return -1;
    }

    fdarray[0] = fd0;
    fdarray[1] = fd1;
    return 0;
}

#define MAXARG 16

/*
 * loadseg - Load a program segment into page table at vaddr.
 *           Allocates pages as needed, reads data from inode.
 */
static int loadseg(uint32 *pagetable, uint32 vaddr, struct inode *ip,
                   uint32 offset, uint32 filesz, uint32 memsz, uint32 perm)
{
    for (uint32 off = 0; off < memsz; off += PAGE_SIZE) {
        void *page = kalloc();
        if (page == NULL) return -1;
        memset(page, 0, PAGE_SIZE);

        /* Read file data into this page (if within filesz) */
        if (off < filesz) {
            uint32 n = PAGE_SIZE;
            if (filesz - off < n) n = filesz - off;
            if (readi(ip, (char *)page, offset + off, n) != (int)n) {
                kfree(page);
                return -1;
            }
        }
        /* memsz > filesz portion stays zeroed (BSS) */

        if (mappages(pagetable, vaddr + off, PAGE_SIZE, (uintptr)page, perm) < 0) {
            kfree(page);
            return -1;
        }
    }
    return 0;
}

static int sys_exec(const char *path, char **argv)
{
    /* Copy args into kernel memory first (old address space will be freed) */
    char kargv[MAXARG][64];
    int argc = 0;
    if (argv) {
        for (; argv[argc] && argc < MAXARG; argc++) {
            int len = strlen(argv[argc]);
            if (len >= 64) len = 63;
            memmove(kargv[argc], argv[argc], len);
            kargv[argc][len] = 0;
        }
    }

    begin_op();
    struct inode *ip = namei(path);
    if (ip == NULL) {
        end_op();
        return -1;
    }
    ilock(ip);

    uint32 filesz = ip->size;
    if (filesz == 0) {
        iunlockput(ip);
        end_op();
        return -1;
    }

    /* Create new page table */
    uint32 *newpg = uvmcreate();
    if (newpg == NULL) {
        iunlockput(ip);
        end_op();
        return -1;
    }

    uint32 perm = L2_PAGE_AP(AP_FULL) | L2_PAGE_TEX(1);
    uint32 entry_addr;
    uint32 end_addr = 0;  /* Highest mapped address (for stack placement) */

    /* Check for ELF magic */
    struct elfhdr elf;
    if (filesz >= sizeof(elf) &&
        readi(ip, (char *)&elf, 0, sizeof(elf)) == sizeof(elf) &&
        elf.magic == ELF_MAGIC) {

        /* ---- ELF binary ---- */
        entry_addr = elf.entry;

        struct proghdr ph;
        for (uint32 i = 0; i < elf.phnum; i++) {
            uint32 phoff = elf.phoff + i * sizeof(ph);
            if (phoff + sizeof(ph) > filesz)
                goto bad;
            if (readi(ip, (char *)&ph, phoff, sizeof(ph)) != sizeof(ph))
                goto bad;
            if (ph.type != PT_LOAD)
                continue;
            if (ph.memsz == 0)
                continue;

            /* Align vaddr down to page boundary */
            uint32 va_start = PGROUNDDOWN(ph.vaddr);
            uint32 va_end = PGROUNDUP(ph.vaddr + ph.memsz);
            uint32 file_off = ph.off - (ph.vaddr - va_start);
            uint32 file_sz = ph.filesz + (ph.vaddr - va_start);
            uint32 mem_sz = va_end - va_start;

            if (loadseg(newpg, va_start, ip, file_off, file_sz, mem_sz, perm) < 0)
                goto bad;

            if (va_end > end_addr)
                end_addr = va_end;
        }
    } else {
        /* ---- Flat binary (legacy) ---- */
        entry_addr = USER_BASE;
        end_addr = USER_BASE + PGROUNDUP(filesz);

        if (loadseg(newpg, USER_BASE, ip, 0, filesz, filesz, perm) < 0)
            goto bad;
    }

    iunlockput(ip);
    end_op();
    ip = NULL;

    /* Allocate 2 stack pages above loaded segments */
    uint32 stackbase = PGROUNDUP(end_addr);
    void *sp1 = kalloc();
    void *sp2 = kalloc();
    if (!sp1 || !sp2) {
        if (sp1) kfree(sp1);
        if (sp2) kfree(sp2);
        goto bad;
    }
    memset(sp1, 0, PAGE_SIZE);
    memset(sp2, 0, PAGE_SIZE);
    if (mappages(newpg, stackbase, PAGE_SIZE, (uintptr)sp1, perm) < 0)
        goto bad;
    if (mappages(newpg, stackbase + PAGE_SIZE, PAGE_SIZE, (uintptr)sp2, perm) < 0)
        goto bad;

    uint32 sp = stackbase + 2 * PAGE_SIZE;
    uint32 newsz = end_addr - USER_BASE + 2 * PAGE_SIZE;

    /*
     * Set up argv on the stack.
     */
    uint32 vsp = sp;
    uint32 uargv[MAXARG + 1];
    for (int i = argc - 1; i >= 0; i--) {
        int len = strlen(kargv[i]) + 1;
        vsp -= len;
        uint32 phys_off = vsp - stackbase;
        char *dst = (phys_off >= PAGE_SIZE) ?
            (char *)sp2 + (phys_off - PAGE_SIZE) :
            (char *)sp1 + phys_off;
        memmove(dst, kargv[i], len);
        uargv[i] = vsp;
    }

    vsp &= ~7;  /* 8-byte align for ARM ABI */

    /* Push argv[argc] = 0 */
    vsp -= 4;
    {
        uint32 phys_off = vsp - stackbase;
        char *dst = (phys_off >= PAGE_SIZE) ?
            (char *)sp2 + (phys_off - PAGE_SIZE) :
            (char *)sp1 + phys_off;
        *(uint32 *)dst = 0;
    }

    for (int i = argc - 1; i >= 0; i--) {
        vsp -= 4;
        uint32 phys_off = vsp - stackbase;
        char *dst = (phys_off >= PAGE_SIZE) ?
            (char *)sp2 + (phys_off - PAGE_SIZE) :
            (char *)sp1 + phys_off;
        *(uint32 *)dst = uargv[i];
    }
    uint32 argv_addr = vsp;

    /* Switch to new address space, free old */
    uint32 *oldpg = curproc->pagetable;
    uint32 oldsz = curproc->sz;
    curproc->pagetable = newpg;
    curproc->sz = newsz;

    curproc->tf->pc = entry_addr;
    curproc->tf->sp_usr = vsp;
    curproc->tf->r0 = argc;
    curproc->tf->r1 = argv_addr;
    curproc->tf->spsr = PSR_MODE_USR;

    switchuvm(newpg);

    if (oldpg)
        uvmfree(oldpg, oldsz);

    return argc;

bad:
    if (ip) {
        iunlockput(ip);
        end_op();
    }
    return -1;
}

/* ---- Dispatcher ---- */

void syscall(struct trapframe *tf)
{
    int num = tf->r7;

    switch (num) {
    case SYS_exit:
        exit(tf->r0);
        panic("exit returned");
        break;
    case SYS_fork:
        tf->r0 = fork();
        break;
    case SYS_wait:
        tf->r0 = wait();
        break;
    case SYS_wait2:
        tf->r0 = wait2((int *)tf->r0);
        break;
    case SYS_write:
        tf->r0 = sys_write(tf->r0, (char *)tf->r1, tf->r2);
        break;
    case SYS_read:
        tf->r0 = sys_read(tf->r0, (char *)tf->r1, tf->r2);
        break;
    case SYS_kill:
        tf->r0 = sendsig(tf->r0, tf->r1);
        break;
    case SYS_exec:
        tf->r0 = sys_exec((const char *)tf->r0, (char **)tf->r1);
        break;
    case SYS_getpid:
        tf->r0 = curproc->pid;
        break;
    case SYS_sbrk: {
        uint32 addr = USER_BASE + curproc->sz;
        if (growproc((int)tf->r0) < 0)
            tf->r0 = (uint32)-1;
        else
            tf->r0 = addr;  /* Return old break */
        break;
    }
    case SYS_open:
        tf->r0 = sys_open((const char *)tf->r0, tf->r1);
        break;
    case SYS_close:
        tf->r0 = sys_close(tf->r0);
        break;
    case SYS_dup:
        tf->r0 = sys_dup(tf->r0);
        break;
    case SYS_pipe:
        tf->r0 = sys_pipe((int *)tf->r0);
        break;
    case SYS_fstat:
        tf->r0 = sys_fstat(tf->r0, (struct stat *)tf->r1);
        break;
    case SYS_mknod:
        tf->r0 = sys_mknod((const char *)tf->r0, tf->r1, tf->r2);
        break;
    case SYS_mkdir:
        tf->r0 = sys_mkdir((const char *)tf->r0);
        break;
    case SYS_chdir:
        tf->r0 = sys_chdir((const char *)tf->r0);
        break;
    case SYS_unlink:
        tf->r0 = sys_unlink((const char *)tf->r0);
        break;
    case SYS_link:
        tf->r0 = sys_link((const char *)tf->r0, (const char *)tf->r1);
        break;
    case SYS_fbmap: {
        /*
         * Map the framebuffer into user space.
         * Pick a VA above the current break, map physical FB pages there.
         * Returns the user virtual address, or -1 on failure.
         */
        uint32 fb_pa = fb_get_phys_addr();
        uint32 fb_sz = fb_get_size();
        if (fb_pa == 0 || fb_sz == 0) {
            tf->r0 = (uint32)-1;
            break;
        }
        /* Place FB mapping at a fixed high address to avoid colliding with sbrk */
        uint32 fb_va = 0xA0000000;
        uint32 perm = L2_PAGE_AP(AP_FULL) | L2_PAGE_TEX(0) | L2_PAGE_B;
        uint32 off;
        for (off = 0; off < fb_sz; off += PAGE_SIZE) {
            if (mappages(curproc->pagetable, fb_va + off, PAGE_SIZE,
                         fb_pa + off, perm) < 0) {
                tf->r0 = (uint32)-1;
                break;
            }
        }
        if (off >= fb_sz)
            tf->r0 = fb_va;
        break;
    }
    case SYS_fbinfo: {
        struct fbinfo *uinfo = (struct fbinfo *)tf->r0;
        if (uinfo == NULL) {
            tf->r0 = (uint32)-1;
            break;
        }
        fb_get_info(uinfo);
        tf->r0 = 0;
        break;
    }
    case SYS_fbflip:
        fb_flip();
        tf->r0 = 0;
        break;
    case SYS_lseek: {
        int fd = tf->r0;
        int offset = (int)tf->r1;
        int whence = tf->r2;
        if (fd < 0 || fd >= NOFILE || curproc->ofile[fd] == NULL) {
            tf->r0 = (uint32)-1;
            break;
        }
        struct file *f = curproc->ofile[fd];
        if (f->type != FD_INODE) {
            tf->r0 = (uint32)-1;
            break;
        }
        int newoff;
        if (whence == 0)       newoff = offset;           /* SEEK_SET */
        else if (whence == 1)  newoff = f->off + offset;  /* SEEK_CUR */
        else if (whence == 2) {                            /* SEEK_END */
            ilock(f->ip);
            newoff = f->ip->size + offset;
            iunlock(f->ip);
        } else {
            tf->r0 = (uint32)-1;
            break;
        }
        if (newoff < 0) {
            tf->r0 = (uint32)-1;
            break;
        }
        f->off = newoff;
        tf->r0 = newoff;
        break;
    }
    case SYS_stat: {
        const char *path = (const char *)tf->r0;
        struct stat *st = (struct stat *)tf->r1;
        begin_op();
        struct inode *ip = namei(path);
        if (ip == NULL) {
            end_op();
            tf->r0 = (uint32)-1;
            break;
        }
        ilock(ip);
        stati(ip, st);
        iunlockput(ip);
        end_op();
        tf->r0 = 0;
        break;
    }
    case SYS_uptime:
        tf->r0 = ticks;
        break;
    case SYS_getcwd: {
        /*
         * Walk ".." from cwd to root, building the path in reverse.
         * This is done entirely in the kernel using inode operations.
         */
        char *ubuf = (char *)tf->r0;
        int size = (int)tf->r1;
        if (size < 2) { tf->r0 = (uint32)-1; break; }

        char path[256];
        int pos = 255;
        path[pos] = 0;

        begin_op();
        struct inode *cur = idup(curproc->cwd);

        /* Walk up until we reach root (inum == ROOTINO) */
        while (cur->inum != ROOTINO) {
            ilock(cur);
            struct inode *parent = dirlookup(cur, "..", NULL);
            if (parent == NULL) { iunlock(cur); break; }

            /* Find cur's name in parent */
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

            /* Prepend "/name" */
            int nlen = strlen(name);
            pos -= nlen;
            if (pos < 1) { iput(cur); end_op(); tf->r0 = (uint32)-1; break; }
            memmove(path + pos, name, nlen);
            path[--pos] = '/';
        }

        iput(cur);
        end_op();

        if (pos == 255)
            path[--pos] = '/';  /* Root directory */

        int plen = 256 - pos;
        if (plen > size) plen = size - 1;
        memmove(ubuf, path + pos, plen);
        ubuf[plen] = 0;
        tf->r0 = (uint32)ubuf;
        break;
    }
    case SYS_signal:
        tf->r0 = (uint32)proc_signal(tf->r0, (sighandler_t)tf->r1);
        break;
    case SYS_sigret:
        sigreturn();
        break;
    case SYS_setclock:
        setclock(tf->r0);
        tf->r0 = 0;
        break;
    case SYS_gettime:
        tf->r0 = gettime();
        break;
    case SYS_dup2: {
        int oldfd = tf->r0;
        int newfd = tf->r1;
        if (oldfd < 0 || oldfd >= NOFILE || curproc->ofile[oldfd] == NULL ||
            newfd < 0 || newfd >= NOFILE) {
            tf->r0 = (uint32)-1;
            break;
        }
        if (oldfd == newfd) { tf->r0 = newfd; break; }
        if (curproc->ofile[newfd])
            fileclose(curproc->ofile[newfd]);
        curproc->ofile[newfd] = filedup(curproc->ofile[oldfd]);
        tf->r0 = newfd;
        break;
    }
    case SYS_readraw: {
        extern int console_readraw(void);
        tf->r0 = console_readraw();
        break;
    }
    case SYS_chmod: {
        const char *path = (const char *)tf->r0;
        uint16 mode = (uint16)tf->r1;
        begin_op();
        struct inode *ip = namei(path);
        if (ip == NULL) {
            end_op();
            tf->r0 = (uint32)-1;
            break;
        }
        ilock(ip);
        ip->mode = mode & MODE_RWXALL;
        iupdate(ip);
        iunlockput(ip);
        end_op();
        tf->r0 = 0;
        break;
    }
    default:
        printf("pid %d: unknown syscall %d\n", curproc->pid, num);
        tf->r0 = -1;
        break;
    }

    if (curproc->killed)
        exit(-1);

    /* Check for pending signals before returning to user mode */
    check_signals();
}
