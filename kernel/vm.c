/*
 * vm.c - i386 paging
 *
 * Layout: page directory (1024 PDEs) + leaf page tables (1024 PTEs each).
 *
 * The kernel page directory uses 4 MiB PSE entries to map all of physical
 * RAM into the high half [KERNBASE, KERNBASE+PHYSTOP). User address spaces
 * inherit those high-half PDEs and add 4 KiB leaf mappings below KERNBASE.
 */

#include "types.h"
#include "x86.h"
#include "vm.h"
#include "kalloc.h"
#include "string.h"
#include "printf.h"
#include "gdt.h"
#include "proc.h"

extern char __end[];

/* The kernel page directory. 4 KiB-aligned via section attribute. */
static pde_t kpgdir[1024] __attribute__((aligned(4096)));

pde_t *get_kpgdir(void) { return kpgdir; }

static inline void lcr3(uint32 v)
{
    __asm__ volatile("movl %0, %%cr3" : : "r"(v) : "memory");
}

/*
 * vm_init - Build the kernel page directory and switch CR3 to it.
 *
 * Maps PA [0, PHYSTOP) at VA [KERNBASE, KERNBASE+PHYSTOP) using 4 MiB
 * PSE pages. Also identity-maps the first 4 MiB temporarily so the
 * instruction following the CR3 reload still executes (we drop the
 * identity map immediately afterwards by zeroing PDE 0).
 */
/* Static page tables for the kernel higher-half mapping. Each table
 * covers 4 MiB; PHYSTOP / 4 MiB = 8 tables for 32 MiB. Using 4 KiB
 * pages (not PSE 4 MiB pages) so we work on any CPU from the 386
 * onward -- the 486 doesn't have CR4 and can't do PSE at all. */
#define KPGTAB_COUNT (PHYSTOP / 0x400000)       /* 8 for 32 MiB */
static pte_t __attribute__((aligned(4096)))
    kpgtabs[KPGTAB_COUNT][1024];

void vm_init(void)
{
    /* Zero the page directory. */
    for (int i = 0; i < 1024; i++)
        kpgdir[i] = 0;

    /* Fill page tables for the kernel high half:
       VA [KERNBASE .. KERNBASE+PHYSTOP) → PA [0 .. PHYSTOP). */
    for (uint32 t = 0; t < KPGTAB_COUNT; t++) {
        for (int i = 0; i < 1024; i++) {
            uint32 pa = (uint32)t * 0x400000u + (uint32)i * 0x1000u;
            kpgtabs[t][i] = pa | PTE_P | PTE_W;
        }
        int idx = PDX(KERNBASE) + t;
        kpgdir[idx] = V2P((uint32)&kpgtabs[t]) | PTE_P | PTE_W;
    }

    /* Temporary identity map for the first 4 MiB so the CR3 reload
       doesn't fault on the next instruction. Reuse kpgtabs[0] which
       already maps PA 0..4 MiB. */
    kpgdir[0] = V2P((uint32)&kpgtabs[0]) | PTE_P | PTE_W;

    lcr3(V2P(kpgdir));

    /* Drop the identity map and flush. */
    kpgdir[0] = 0;
    lcr3(V2P(kpgdir));
}

/*
 * setupkvm - Allocate a new page directory containing the kernel mappings.
 */
pde_t *setupkvm(void)
{
    pde_t *pgdir = (pde_t *)kalloc();
    if (pgdir == 0)
        return 0;
    memset(pgdir, 0, 4096);
    /* Copy the kernel half (entries 768..1023). */
    for (int i = 768; i < 1024; i++)
        pgdir[i] = kpgdir[i];
    return pgdir;
}

/*
 * walk - Find or create a leaf PTE for the given user virtual address.
 *
 * Walks the page directory to the leaf page table containing `va`. If
 * `alloc` is set and the table doesn't exist, allocates one.
 */
static pte_t *walk(pde_t *pgdir, uint32 va, int alloc)
{
    pde_t *pde = &pgdir[PDX(va)];
    pte_t *pgtab;

    if (*pde & PTE_P) {
        pgtab = (pte_t *)P2V(PTE_ADDR(*pde));
    } else {
        if (!alloc)
            return 0;
        pgtab = (pte_t *)kalloc();
        if (pgtab == 0)
            return 0;
        memset(pgtab, 0, 4096);
        *pde = V2P(pgtab) | PTE_P | PTE_W | PTE_U;
    }
    return &pgtab[PTX(va)];
}

/*
 * mappages - Map [va, va+size) to [pa, pa+size) with the given perm.
 */
int mappages(pde_t *pgdir, uint32 va, uint32 size, uint32 pa, uint32 perm)
{
    uint32 a = va & ~0xFFFu;
    uint32 last = (va + size - 1) & ~0xFFFu;
    for (;;) {
        pte_t *pte = walk(pgdir, a, 1);
        if (pte == 0)
            return -1;
        if (*pte & PTE_P)
            return -1;                       /* remap */
        *pte = pa | perm | PTE_P;
        if (a == last)
            break;
        a  += 4096;
        pa += 4096;
    }
    return 0;
}

/*
 * inituvm - Load `init` (sz bytes, sz <= 4 KiB) into the first user page
 * of `pgdir` mapped at virtual address 0.
 */
int inituvm(pde_t *pgdir, char *init, uint32 sz)
{
    if (sz >= 4096)
        return -1;
    char *mem = (char *)kalloc();
    if (mem == 0)
        return -1;
    memset(mem, 0, 4096);
    if (mappages(pgdir, 0, 4096, V2P(mem), PTE_W | PTE_U) < 0)
        return -1;
    memmove(mem, init, sz);
    return 0;
}

/*
 * switchuvm - Switch to process p's address space and update tss.esp0.
 */
extern void tss_set_kstack(uint32 esp0);

void switchuvm(struct proc *p)
{
    if (p == 0) {
        /* Scheduler is between processes. Drop CR3 to the kernel
         * master pgdir so we don't keep pointing at whatever proc
         * ran last -- that proc might be a zombie whose pgdir page
         * gets freed by the next wait() and reused by kalloc, at
         * which point any kernel access from this CPU faults. The
         * master pgdir is static .bss and can never be freed. */
        lcr3(V2P(kpgdir));
        return;
    }
    if (p->pgdir == 0 || p->kstack == 0)
        return;
    tss_set_kstack((uint32)p->kstack + 4096);    /* top of kstack */
    lcr3(V2P(p->pgdir));
}

/*
 * freevm - Free a user page directory and all the user pages it maps.
 *
 * Some user mappings point at memory the kernel didn't kalloc:
 *   - High MMIO (e.g. the old BGA LFB at 0xFD000000): pa >= PHYSTOP.
 *   - Low device memory (VGA window at 0xA0000, etc.): pa is below
 *     PHYSTOP but also below the start of the kalloc heap.
 * Both classes have to be skipped when tearing down the page dir,
 * otherwise kfree's range check trips a panic. The leaf page tables
 * themselves are always kalloc'd, so they're always freed.
 */
/* True if a physical address was handed out by kalloc and should
 * be returned via kfree. Must match the two ranges that kinit
 * feeds into the free pool:
 *   1. Reclaimed conventional memory: 0x1000..0x9FFFF
 *   2. Kernel heap: PGROUNDUP(V2P(__end))..PHYSTOP */
extern int shlib_is_shared_pa(uint32 pa);

static int is_kalloc_pa(uint32 pa)
{
    static uint32 heap_start_pa;
    if (heap_start_pa == 0)
        heap_start_pa = PGROUNDUP((uint32)__end) - KERNBASE;
    if (shlib_is_shared_pa(pa))
        return 0;   /* shared library text -- never free */
    return (pa >= 0x1000 && pa < 0xA0000) ||
           (pa >= heap_start_pa && pa < PHYSTOP);
}

void freevm(pde_t *pgdir)
{
    if (pgdir == 0)
        return;
    for (uint32 i = 0; i < PDX(KERNBASE); i++) {
        if (pgdir[i] & PTE_P) {
            pte_t *pgtab = (pte_t *)P2V(PTE_ADDR(pgdir[i]));
            for (int j = 0; j < 1024; j++) {
                if (pgtab[j] & PTE_P) {
                    uint32 pa = PTE_ADDR(pgtab[j]);
                    if (is_kalloc_pa(pa))
                        kfree(P2V(pa));
                }
            }
            kfree(pgtab);
        }
    }
    kfree(pgdir);
}

/*
 * uvmcreate - Allocate a new user page directory pre-populated with
 * the kernel half. Equivalent to setupkvm() but kept under a separate
 * name for parity with the existing exec/fork code.
 */
pde_t *uvmcreate(void)
{
    return setupkvm();
}

void uvmfree(pde_t *pgdir, uint32 sz)
{
    (void)sz;   /* freevm walks the whole user half */
    freevm(pgdir);
}

/*
 * uvmalloc - Grow user memory from oldsz to newsz, allocating pages
 * and mapping them. Returns new size, or 0 on failure.
 */
uint32 uvmalloc(pde_t *pgdir, uint32 oldsz, uint32 newsz)
{
    if (newsz < oldsz)
        return oldsz;

    uint32 a;
    for (a = (oldsz + 4095) & ~4095u; a < newsz; a += 4096) {
        char *mem = (char *)kalloc();
        if (mem == 0) {
            uvmdealloc(pgdir, a, oldsz);
            return 0;
        }
        memset(mem, 0, 4096);
        if (mappages(pgdir, USER_BASE + a, 4096, V2P(mem), PTE_W | PTE_U) < 0) {
            kfree(mem);
            uvmdealloc(pgdir, a, oldsz);
            return 0;
        }
    }
    return newsz;
}

/*
 * uvmdealloc - Shrink user memory from oldsz to newsz, freeing pages.
 */
uint32 uvmdealloc(pde_t *pgdir, uint32 oldsz, uint32 newsz)
{
    if (newsz >= oldsz)
        return oldsz;

    uint32 a;
    for (a = (newsz + 4095) & ~4095u; a < oldsz; a += 4096) {
        pte_t *pte = walk(pgdir, USER_BASE + a, 0);
        if (pte && (*pte & PTE_P)) {
            uint32 pa = PTE_ADDR(*pte);
            if (pa < PHYSTOP)
                kfree(P2V(pa));
            *pte = 0;
        }
    }
    /* Flush TLB if this is the active pgdir. */
    extern struct proc *curproc;
    if (curproc && curproc->pgdir == pgdir)
        lcr3(V2P(pgdir));
    return newsz;
}

/*
 * copyuvm - Duplicate a user address space (used by fork()).
 */
pde_t *copyuvm(pde_t *parent)
{
    pde_t *child = setupkvm();
    if (!child)
        return 0;

    /* Walk every mapped user page (PDE 0..767) rather than just
       [USER_BASE, USER_BASE+sz).  This picks up the shared library
       at 0x300000 which lives below USER_BASE.  Shared library text
       pages are mapped to the SAME physical page (no copy), since
       they're read-only and already reference-tracked by shlib.c.
       Everything else (library data, user code/data/stack) gets a
       private copy. */
    for (uint32 i = 0; i < PDX(KERNBASE); i++) {
        if (!(parent[i] & PTE_P))
            continue;
        pte_t *pgtab = (pte_t *)P2V(PTE_ADDR(parent[i]));
        for (int j = 0; j < 1024; j++) {
            if (!(pgtab[j] & PTE_P))
                continue;
            uint32 va   = (i << 22) | ((uint32)j << 12);
            uint32 pa   = PTE_ADDR(pgtab[j]);
            uint32 perm = pgtab[j] & 0xFFF;

            if (shlib_is_shared_pa(pa)) {
                /* Shared library text: map the same physical page. */
                if (mappages(child, va, 4096, pa, perm & ~PTE_P) < 0)
                    goto bad;
            } else {
                /* Private page: allocate a copy. */
                char *mem = (char *)kalloc();
                if (!mem)
                    goto bad;
                memmove(mem, P2V(pa), 4096);
                if (mappages(child, va, 4096, V2P((uint32)mem),
                             perm & ~PTE_P) < 0) {
                    kfree(mem);
                    goto bad;
                }
            }
        }
    }
    return child;

bad:
    freevm(child);
    return 0;
}
