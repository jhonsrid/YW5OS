#pragma once

/* Segment selectors (index << 3 | RPL). */
#define SEG_KCODE 1   /* kernel code */
#define SEG_KDATA 2   /* kernel data */
#define SEG_UCODE 3   /* user code   */
#define SEG_UDATA 4   /* user data   */
#define SEG_TSS   5   /* task state segment */

#define KCODE_SEL (SEG_KCODE << 3)
#define KDATA_SEL (SEG_KDATA << 3)
#define UCODE_SEL ((SEG_UCODE << 3) | 3)
#define UDATA_SEL ((SEG_UDATA << 3) | 3)

void gdt_init(void);
