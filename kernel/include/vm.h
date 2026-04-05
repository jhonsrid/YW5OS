#pragma once

#include "types.h"
#include "kalloc.h"

/*
 * ARMv6 MMU definitions
 *
 * L1 table: 4096 entries, each covering 1MB (sections or L2 pointers)
 * L2 table: 256 entries, each covering 4KB (small pages)
 */

/* L1 descriptor types (bits [1:0]) */
#define L1_FAULT        0x0
#define L1_COARSE       0x1     /* Points to L2 page table */
#define L1_SECTION      0x2     /* 1MB section mapping */

/* L1 section descriptor fields */
#define L1_SECT_AP(ap)  ((ap) << 10)    /* AP[1:0] */
#define L1_SECT_APX     (1 << 15)       /* AP[2] */
#define L1_SECT_TEX(t)  ((t) << 12)     /* TEX[2:0] */
#define L1_SECT_DOM(d)  ((d) << 5)      /* Domain */
#define L1_SECT_C       (1 << 3)        /* Cacheable */
#define L1_SECT_B       (1 << 2)        /* Bufferable */
#define L1_SECT_XN      (1 << 4)        /* Execute Never */

/* L1 coarse page table descriptor fields */
#define L1_COARSE_DOM(d) ((d) << 5)

/* L2 small page descriptor fields (bits [1:0] = 1x) */
#define L2_SMALL_PAGE   0x2             /* Small page identifier */
#define L2_PAGE_AP(ap)  ((ap) << 4)     /* AP[1:0] */
#define L2_PAGE_APX     (1 << 9)        /* AP[2] */
#define L2_PAGE_TEX(t)  ((t) << 6)      /* TEX[2:0] */
#define L2_PAGE_C       (1 << 3)        /* Cacheable */
#define L2_PAGE_B       (1 << 2)        /* Bufferable */
#define L2_PAGE_XN      (1 << 0)        /* Execute Never */

/* Access permissions (AP[1:0] with APX=0) */
#define AP_NONE         0x0     /* No access */
#define AP_SVC_RW       0x1     /* SVC read/write, user no access */
#define AP_USR_RO       0x2     /* SVC read/write, user read-only */
#define AP_FULL         0x3     /* Full access all modes */

/* Memory region base addresses */
#define PHYS_TOP        0x20000000      /* 512MB, peripheral base */
#define PERIPH_BASE     0x20000000
#define PERIPH_END      0x21000000      /* 16MB peripheral region */

/* Kernel section flags: normal memory, non-cacheable, SVC-only */
#define SECT_KERNEL     (L1_SECTION | L1_SECT_AP(AP_SVC_RW) | L1_SECT_TEX(1))

/* Device section flags: device memory (TEX=0, B=1), SVC-only, no execute */
#define SECT_DEVICE     (L1_SECTION | L1_SECT_AP(AP_SVC_RW) | L1_SECT_B | L1_SECT_XN)

void vm_init(void);

/* Page table switching */
void    switchuvm(uint32 *l1);
void    switchkvm(void);

/* L2 page table operations (used for user address spaces) */
uint32 *walk(uint32 *l1, uintptr va, int alloc);
int     mappages(uint32 *l1, uintptr va, uint32 size, uintptr pa, uint32 perm);
uint32 *uvmcreate(void);
void    uvmfree(uint32 *l1, uint32 sz);
uint32 *copyuvm(uint32 *parent_l1, uint32 sz);
uint32  uvmalloc(uint32 *l1, uint32 oldsz, uint32 newsz);
uint32  uvmdealloc(uint32 *l1, uint32 oldsz, uint32 newsz);
