/*
 * shlib.c - Shared user library loader.
 *
 * Loads /lib/libc.so (an ELF at VA 0x00300000) on first exec.
 * Non-writable pages (text + rodata) are shared read-only across
 * all processes. Writable pages (data + BSS) are allocated fresh
 * per-process from a saved template.
 */

#include "types.h"
#include "x86.h"
#include "fs.h"
#include "file.h"
#include "log.h"
#include "vm.h"
#include "kalloc.h"
#include "string.h"
#include "printf.h"
#include "elf.h"
#include "proc.h"

#define SHLIB_PATH      "/lib/libc.so"
#define SHLIB_MAX_PAGES 16

/* Each page in the library is either shared (text/rodata) or a
 * per-process template (data/BSS). */
struct shlib_page {
    uint32 va;          /* virtual address */
    uint32 pa;          /* physical address of the cached page */
    int    writable;    /* 1 = data/BSS (copy per process), 0 = text (shared) */
};

static struct shlib_page pages[SHLIB_MAX_PAGES];
static int npages;
static int shlib_loaded;

/* Find or create a page slot for the given VA. */
static struct shlib_page *page_for(uint32 va)
{
    va &= ~0xFFFu;
    for (int i = 0; i < npages; i++)
        if (pages[i].va == va)
            return &pages[i];
    if (npages >= SHLIB_MAX_PAGES)
        return 0;
    struct shlib_page *p = &pages[npages++];
    p->va = va;
    void *mem = kalloc();
    if (!mem) return 0;
    memset(mem, 0, 4096);
    p->pa = V2P((uint32)mem);
    p->writable = 0;
    return p;
}

static int shlib_load(void)
{
    begin_op();
    struct inode *ip = namei(SHLIB_PATH);
    if (!ip) { end_op(); return -1; }
    ilock(ip);

    struct elfhdr elf;
    if (readi(ip, (char *)&elf, 0, sizeof(elf)) != sizeof(elf) ||
        elf.magic != ELF_MAGIC) {
        iunlockput(ip); end_op(); return -1;
    }

    npages = 0;

    struct proghdr ph;
    for (uint32 i = 0; i < elf.phnum; i++) {
        uint32 phoff = elf.phoff + i * sizeof(ph);
        if (readi(ip, (char *)&ph, phoff, sizeof(ph)) != sizeof(ph))
            continue;
        if (ph.type != PT_LOAD || ph.memsz == 0)
            continue;

        int writable = (ph.flags & 2);  /* PF_W */

        uint32 va_start = ph.vaddr & ~0xFFFu;
        uint32 va_end   = (ph.vaddr + ph.memsz + 0xFFF) & ~0xFFFu;

        for (uint32 va = va_start; va < va_end; va += 4096) {
            struct shlib_page *pg = page_for(va);
            if (!pg) goto fail;

            if (writable)
                pg->writable = 1;

            /* Copy file bytes that fall within this page. The
             * segment's file data covers [ph.vaddr, ph.vaddr+ph.filesz).
             * The page covers [va, va+4096). Compute the overlap. */
            uint32 seg_start = ph.vaddr;
            uint32 seg_end   = ph.vaddr + ph.filesz;
            uint32 pg_start  = va;
            uint32 pg_end    = va + 4096;

            uint32 copy_start = seg_start > pg_start ? seg_start : pg_start;
            uint32 copy_end   = seg_end < pg_end ? seg_end : pg_end;

            if (copy_start < copy_end) {
                uint32 dst_off  = copy_start - pg_start;
                uint32 file_off = ph.off + (copy_start - ph.vaddr);
                uint32 nbytes   = copy_end - copy_start;
                readi(ip, (char *)P2V(pg->pa) + dst_off,
                      file_off, nbytes);
            }
        }
    }

    iunlockput(ip); end_op();

    if (npages == 0) return -1;
    shlib_loaded = 1;
    return 0;

fail:
    iunlockput(ip); end_op();
    return -1;
}

int shlib_map(pde_t *pgdir)
{
    if (!shlib_loaded)
        if (shlib_load() < 0)
            return -1;

    for (int i = 0; i < npages; i++) {
        struct shlib_page *pg = &pages[i];

        if (pg->writable) {
            /* Data/BSS: allocate a fresh page, copy from template. */
            void *fresh = kalloc();
            if (!fresh) return -1;
            memmove(fresh, P2V(pg->pa), 4096);
            if (mappages(pgdir, pg->va, 4096, V2P((uint32)fresh),
                         PTE_W | PTE_U) < 0) {
                kfree(fresh);
                return -1;
            }
        } else {
            /* Text/rodata: map the shared physical page, read-only. */
            if (mappages(pgdir, pg->va, 4096, pg->pa, PTE_U) < 0)
                return -1;
        }
    }
    return 0;
}

int shlib_is_shared_pa(uint32 pa)
{
    if (!shlib_loaded) return 0;
    for (int i = 0; i < npages; i++)
        if (!pages[i].writable && pages[i].pa == pa)
            return 1;
    return 0;
}
