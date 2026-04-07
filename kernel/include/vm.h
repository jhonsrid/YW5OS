#pragma once

#include "types.h"

/* Memory map */
#define KERNBASE   0xC0000000u                /* high-half kernel base */
#define PHYSTOP    0x02000000u                /* 32 MiB physical RAM   */

/* Address translation between physical and kernel virtual */
#define V2P(va)    ((uint32)(va) - KERNBASE)
#define P2V(pa)    ((void *)((uint32)(pa) + KERNBASE))

/* User virtual address layout */
#define USERTOP    KERNBASE                   /* user VAs end below kernel */
#define USTACK_TOP USERTOP                    /* user stack starts here    */

/* Page table flags (PDE/PTE) */
#define PTE_P   0x001
#define PTE_W   0x002
#define PTE_U   0x004
#define PTE_PWT 0x008     /* Page write-through                  */
#define PTE_PCD 0x010     /* Page cache-disable                  */
#define PTE_PS  0x080     /* Page size (4 MiB) when set in a PDE */

/* Page directory / table indexing */
#define PDX(va)  (((uint32)(va) >> 22) & 0x3FF)
#define PTX(va)  (((uint32)(va) >> 12) & 0x3FF)
#define PTE_ADDR(pte) ((uint32)(pte) & ~0xFFFu)

typedef uint32 pde_t;
typedef uint32 pte_t;

struct proc;

void   vm_init(void);                          /* build + load kernel pgdir */
pde_t *setupkvm(void);                         /* fresh pgdir w/ kernel map */
int    inituvm(pde_t *pgdir, char *init, uint32 sz);
void   switchuvm(struct proc *p);
void   freevm(pde_t *pgdir);

/* Higher-level user VM operations (used by exec, fork, growproc) */
pde_t *uvmcreate(void);
void   uvmfree(pde_t *pgdir, uint32 sz);
uint32 uvmalloc(pde_t *pgdir, uint32 oldsz, uint32 newsz);
uint32 uvmdealloc(pde_t *pgdir, uint32 oldsz, uint32 newsz);
pde_t *copyuvm(pde_t *parent, uint32 sz);
int    mappages(pde_t *pgdir, uint32 va, uint32 size, uint32 pa, uint32 perm);
