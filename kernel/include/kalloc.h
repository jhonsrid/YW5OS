#pragma once

#include "types.h"

#define PAGE_SIZE 4096

/* Round address up to next page boundary */
#define PGROUNDUP(a)  (((a) + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1))
/* Round address down to page boundary */
#define PGROUNDDOWN(a) ((a) & ~(PAGE_SIZE - 1))

/* kinit seeds the page allocator's free list with pages from the
 * first page after the kernel image up to `phys_top` (exclusive).
 * `phys_top` may be less than PHYSTOP on a small machine -- on the
 * disk-image / 86Box path we don't yet call int 15h E820h so
 * kernel_main passes in a conservative cap derived from the user's
 * machine config. Pass PHYSTOP for "use all of the 32 MiB window". */
void kinit(uint32 phys_top);
void *kalloc(void);
void kfree(void *pa);

/* For diagnostics */
uint32 kmem_free_pages(void);
uint32 kmem_total_phys(void);
uint32 kmem_initial_free(void);
