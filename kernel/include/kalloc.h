#pragma once

#include "types.h"

#define PAGE_SIZE 4096

/* Round address up to next page boundary */
#define PGROUNDUP(a)  (((a) + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1))
/* Round address down to page boundary */
#define PGROUNDDOWN(a) ((a) & ~(PAGE_SIZE - 1))

void kinit(void);
void *kalloc(void);
void kfree(void *pa);

/* For diagnostics */
uint32 kmem_free_pages(void);
