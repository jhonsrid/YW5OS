#pragma once

/*
 * Bochs Graphics Adapter (BGA) linear framebuffer interface.
 *
 * This is the kernel-side header for the BGA driver in bga.c. The
 * function names retain the generic "fb_" prefix because the syscall
 * layer (fbmap/fbinfo/fbflip) is implementation-agnostic and could be
 * backed by something other than BGA in the future.
 */

#include "types.h"

#define FB_WIDTH    640
#define FB_HEIGHT   480
#define FB_DEPTH    32      /* bits per pixel */

#define FONT_W      8
#define FONT_H      16

#define FB_COLS     (FB_WIDTH / FONT_W)     /* 80 */
#define FB_ROWS     (FB_HEIGHT / FONT_H)    /* 30 */

/* Framebuffer info — shared with user space */
struct fbinfo {
    uint32 width;
    uint32 height;
    uint32 pitch;       /* Bytes per row */
    uint32 bpp;         /* Bits per pixel */
    uint32 size;        /* Total framebuffer size in bytes */
};

int  fb_init(void);
int  fb_init_from_mbi(uint32 mb_info_pa);
void fb_console_init(void);    /* map LFB into kernel and clear screen */
void fb_putc(int c);
void fb_flip(void);     /* Swap front/back buffers (double buffering) */

/* For syscall layer */
uint32 fb_get_phys_addr(void);
uint32 fb_get_size(void);      /* Size of ONE buffer */
void   fb_get_info(struct fbinfo *info);
