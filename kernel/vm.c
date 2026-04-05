/*
 * vm.c - ARMv6 virtual memory management
 *
 * Phase 3: Kernel identity map using 1MB section descriptors.
 *          L2 page table infrastructure for future user mappings.
 *
 * ARMv6 MMU (ARM1176JZF-S):
 *   - L1 table: 4096 entries x 4 bytes = 16KB, 16KB-aligned
 *   - L1 section: maps 1MB directly
 *   - L1 coarse: points to L2 table (256 entries x 4 bytes = 1KB)
 *   - L2 small page: maps 4KB
 *
 * CP15 registers used:
 *   c1 (SCTLR)  - System Control: bit 0 = MMU enable
 *   c2 (TTBR0)  - Translation Table Base Register 0
 *   c2 (TTBCR)  - Translation Table Base Control
 *   c3 (DACR)   - Domain Access Control Register
 *   c7          - Cache/TLB operations
 *   c8          - TLB invalidate
 */

#include "types.h"
#include "vm.h"
#include "kalloc.h"
#include "printf.h"
#include "string.h"
#include "proc.h"

/* Kernel L1 page table — static, 16KB-aligned */
static uint32 kernel_l1[4096] __attribute__((aligned(16384)));

/* Pool of L1 page tables for user processes (16KB each, 16KB-aligned) */
#define L1_POOL_SIZE 8
static uint32 l1_pool[L1_POOL_SIZE][4096] __attribute__((aligned(16384)));
static int l1_pool_used[L1_POOL_SIZE];

/* DSB + ISB barrier */
static inline void dsb(void)
{
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
}

static inline void isb(void)
{
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 4" : : "r"(0) : "memory");
}

/* Invalidate entire TLB */
static inline void tlb_invalidate(void)
{
    __asm__ volatile("mcr p15, 0, %0, c8, c7, 0" : : "r"(0) : "memory");
}

/*
 * vm_init - Set up kernel page table and enable MMU
 */
void vm_init(void)
{
    uint32 i;

    /* Clear L1 table */
    for (i = 0; i < 4096; i++)
        kernel_l1[i] = L1_FAULT;

    /*
     * Identity map RAM: 0x00000000 - 0x1FFFFFFF (512 sections)
     * Normal memory, non-cacheable, SVC read/write
     */
    for (i = 0; i < (PHYS_TOP >> 20); i++)
        kernel_l1[i] = (i << 20) | SECT_KERNEL;

    /*
     * Identity map peripherals: 0x20000000 - 0x20FFFFFF (16 sections)
     * Device memory, SVC read/write, no execute
     */
    for (i = (PERIPH_BASE >> 20); i < (PERIPH_END >> 20); i++)
        kernel_l1[i] = (i << 20) | SECT_DEVICE;

    /*
     * Set TTBCR.N = 0: TTBR0 covers the full 4GB address space.
     */
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 2" : : "r"(0));

    /*
     * Set TTBR0 to kernel_l1.
     * Bits [31:14] = table base address (16KB aligned)
     * Bits [13:0]  = 0 (no caching of page table walks for now)
     */
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 0" : : "r"(kernel_l1));

    /*
     * Set DACR: Domain 0 = Manager (0b11) — no permission checks.
     * We'll tighten this when user mode is added.
     */
    __asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0x3));

    /* Invalidate TLB before enabling MMU */
    tlb_invalidate();
    dsb();
    isb();

    /*
     * Enable MMU: set bit 0 of SCTLR (c1).
     * Leave caches disabled for now (bits 2, 12 = 0).
     * Keep AFE (bit 29) = 0 (use AP bits as permissions).
     * Keep TRE (bit 28) = 0 (TEX remap disabled).
     */
    uint32 sctlr;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
    sctlr |= 1;  /* MMU enable */
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 0" : : "r"(sctlr));

    dsb();
    isb();

    printf("vm_init: MMU enabled, %u MB RAM + %u MB peripherals mapped\n",
           PHYS_TOP >> 20, (PERIPH_END - PERIPH_BASE) >> 20);
}

/*
 * switchuvm - Load a process's L1 page table into TTBR0.
 */
void switchuvm(uint32 *l1)
{
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 0" : : "r"(l1));
    tlb_invalidate();
    dsb();
    isb();
}

/*
 * switchkvm - Load the kernel's L1 page table into TTBR0.
 */
void switchkvm(void)
{
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 0" : : "r"(kernel_l1));
    tlb_invalidate();
    dsb();
    isb();
}

/*
 * walk - Walk the L1/L2 page tables, return pointer to the L2 PTE for va.
 *        If alloc is set, allocate L2 table if missing.
 *
 * Used for user address spaces with 4KB page granularity.
 */
uint32 *walk(uint32 *l1, uintptr va, int alloc)
{
    uint32 l1_idx = va >> 20;
    uint32 *l1e = &l1[l1_idx];

    uint32 *l2;

    if ((*l1e & 0x3) == L1_COARSE) {
        /* L2 table already exists */
        l2 = (uint32 *)(*l1e & 0xFFFFFC00);
    } else {
        if (!alloc)
            return NULL;

        /* Allocate a page for L2 table (only 1KB needed, wastes 3KB) */
        l2 = (uint32 *)kalloc();
        if (l2 == NULL)
            return NULL;

        /* Zero the L2 table */
        for (int j = 0; j < 256; j++)
            l2[j] = 0;

        /* Install L2 table pointer in L1 */
        *l1e = ((uint32)l2 & 0xFFFFFC00) | L1_COARSE_DOM(0) | L1_COARSE;
    }

    /* L2 index: bits [19:12] of the virtual address */
    uint32 l2_idx = (va >> 12) & 0xFF;
    return &l2[l2_idx];
}

/*
 * mappages - Map [va, va+size) to [pa, pa+size) with given permissions.
 */
int mappages(uint32 *l1, uintptr va, uint32 size, uintptr pa, uint32 perm)
{
    uintptr a = PGROUNDDOWN(va);
    uintptr end = PGROUNDDOWN(va + size - 1);

    for (;;) {
        uint32 *pte = walk(l1, a, 1);
        if (pte == NULL)
            return -1;

        if (*pte & L2_SMALL_PAGE)
            panic("mappages: remap at %p", (void *)a);

        *pte = (pa & 0xFFFFF000) | perm | L2_SMALL_PAGE;

        if (a == end)
            break;
        a += PAGE_SIZE;
        pa += PAGE_SIZE;
    }

    return 0;
}

/*
 * uvmcreate - Create a new user page table (L1 table) from the static pool.
 *             Pre-maps kernel sections so kernel is accessible in all spaces.
 *
 *             TTBR0 requires 16KB alignment, so we use a pre-allocated pool
 *             rather than kalloc (which doesn't guarantee alignment).
 */
uint32 *uvmcreate(void)
{
    /* Find a free L1 table in the pool */
    int slot = -1;
    for (int i = 0; i < L1_POOL_SIZE; i++) {
        if (!l1_pool_used[i]) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return NULL;

    l1_pool_used[slot] = 1;
    uint32 *l1 = l1_pool[slot];

    /* Copy kernel mappings (sections for RAM + peripherals) */
    for (int i = 0; i < 4096; i++)
        l1[i] = kernel_l1[i];

    return l1;
}

/*
 * uvmfree - Free a user page table and all its L2 tables and user pages.
 *           User pages live at [USER_BASE, USER_BASE + sz).
 */
void uvmfree(uint32 *l1, uint32 sz)
{
    /* Free user pages */
    for (uintptr va = USER_BASE; va < USER_BASE + sz; va += PAGE_SIZE) {
        uint32 *pte = walk(l1, va, 0);
        if (pte && (*pte & L2_SMALL_PAGE)) {
            uintptr pa = *pte & 0xFFFFF000;
            kfree((void *)pa);
        }
    }

    /* Free L2 tables in the user region */
    uint32 l1_start = USER_BASE >> 20;
    uint32 l1_end = (USER_BASE + sz + (1 << 20) - 1) >> 20;

    for (uint32 i = l1_start; i < l1_end; i++) {
        if ((l1[i] & 0x3) == L1_COARSE) {
            uint32 *l2 = (uint32 *)(l1[i] & 0xFFFFFC00);
            kfree(l2);
        }
    }

    /* Return the L1 table to the pool */
    for (int i = 0; i < L1_POOL_SIZE; i++) {
        if (l1_pool[i] == l1) {
            l1_pool_used[i] = 0;
            break;
        }
    }
}

/*
 * copyuvm - Copy a user address space for fork().
 *           Copies all user pages at [USER_BASE, USER_BASE + sz).
 */
uint32 *copyuvm(uint32 *parent_l1, uint32 sz)
{
    uint32 *child_l1 = uvmcreate();
    if (child_l1 == NULL)
        return NULL;

    for (uintptr va = USER_BASE; va < USER_BASE + sz; va += PAGE_SIZE) {
        uint32 *pte = walk(parent_l1, va, 0);
        if (pte == NULL || !(*pte & L2_SMALL_PAGE))
            continue;

        uintptr pa = *pte & 0xFFFFF000;
        uint32 flags = *pte & 0xFFF & ~L2_SMALL_PAGE;

        void *newpage = kalloc();
        if (newpage == NULL)
            goto bad;

        memcpy(newpage, (void *)pa, PAGE_SIZE);

        if (mappages(child_l1, va, PAGE_SIZE, (uintptr)newpage, flags) < 0) {
            kfree(newpage);
            goto bad;
        }
    }

    return child_l1;

bad:
    uvmfree(child_l1, sz);
    return NULL;
}

/*
 * uvmalloc - Grow user memory from oldsz to newsz by allocating pages.
 *            Returns newsz on success, 0 on failure.
 */
uint32 uvmalloc(uint32 *l1, uint32 oldsz, uint32 newsz)
{
    if (newsz < oldsz)
        return oldsz;

    uint32 perm = L2_PAGE_AP(AP_FULL) | L2_PAGE_TEX(1);
    uintptr a = PGROUNDUP(USER_BASE + oldsz);
    uintptr end = USER_BASE + newsz;

    for (; a < end; a += PAGE_SIZE) {
        void *page = kalloc();
        if (page == NULL) {
            uvmdealloc(l1, newsz, oldsz);
            return 0;
        }
        memset(page, 0, PAGE_SIZE);
        if (mappages(l1, a, PAGE_SIZE, (uintptr)page, perm) < 0) {
            kfree(page);
            uvmdealloc(l1, newsz, oldsz);
            return 0;
        }
    }
    return newsz;
}

/*
 * uvmdealloc - Shrink user memory from oldsz to newsz by freeing pages.
 *              Returns newsz.
 */
uint32 uvmdealloc(uint32 *l1, uint32 oldsz, uint32 newsz)
{
    if (newsz >= oldsz)
        return oldsz;

    uintptr a = PGROUNDUP(USER_BASE + newsz);
    uintptr end = PGROUNDUP(USER_BASE + oldsz);

    for (; a < end; a += PAGE_SIZE) {
        uint32 *pte = walk(l1, a, 0);
        if (pte && (*pte & L2_SMALL_PAGE)) {
            uintptr pa = *pte & 0xFFFFF000;
            kfree((void *)pa);
            *pte = 0;
        }
    }
    return newsz;
}
