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
void vm_init(void)
{
    /* Zero the page directory. */
    for (int i = 0; i < 1024; i++)
        kpgdir[i] = 0;

    /* Map the high half: VA [KERNBASE..) -> PA [0..PHYSTOP) using 4 MiB pages. */
    uint32 pa;
    for (pa = 0; pa < PHYSTOP; pa += 0x400000) {
        int idx = PDX(KERNBASE + pa);
        kpgdir[idx] = pa | PTE_P | PTE_W | PTE_PS;
    }

    /* Temporary identity map for the first 4 MiB so the CR3 reload
       doesn't fault on the next instruction. We zero PDE 0 right after. */
    kpgdir[0] = 0x00000000 | PTE_P | PTE_W | PTE_PS;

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
         * ran last — that proc might be a zombie whose pgdir page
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
void freevm(pde_t *pgdir)
{
    if (pgdir == 0)
        return;
    /* Linker symbol — value is fixed at link time, so cache the
       physical-address conversion across freevm calls. */
    static uint32 heap_start_pa;
    if (heap_start_pa == 0)
        heap_start_pa = PGROUNDUP((uint32)__end) - KERNBASE;
    for (uint32 i = 0; i < PDX(KERNBASE); i++) {
        if (pgdir[i] & PTE_P) {
            pte_t *pgtab = (pte_t *)P2V(PTE_ADDR(pgdir[i]));
            for (int j = 0; j < 1024; j++) {
                if (pgtab[j] & PTE_P) {
                    uint32 pa = PTE_ADDR(pgtab[j]);
                    if (pa >= heap_start_pa && pa < PHYSTOP)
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
pde_t *copyuvm(pde_t *parent, uint32 sz)
{
    pde_t *child = setupkvm();
    if (!child)
        return 0;

    for (uint32 a = 0; a < sz; a += 4096) {
        pte_t *pte = walk(parent, USER_BASE + a, 0);
        if (!pte || !(*pte & PTE_P))
            continue;
        uint32 pa   = PTE_ADDR(*pte);
        uint32 perm = *pte & 0xFFF;
        char *mem = (char *)kalloc();
        if (!mem)
            goto bad;
        memmove(mem, P2V(pa), 4096);
        if (mappages(child, USER_BASE + a, 4096, V2P(mem), perm & ~PTE_P) < 0) {
            kfree(mem);
            goto bad;
        }
    }
    return child;

bad:
    freevm(child);
    return 0;
}
