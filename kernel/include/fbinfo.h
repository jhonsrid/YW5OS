#pragma once

/*
 * fbinfo.h - framebuffer info struct returned by sys_fbinfo.
 *
 * Populated with the active VGA Mode X dimensions (320x240x256)
 * once a process has called sys_fbmap. Returns -1 with the struct
 * zeroed if no graphics mode is active.
 *
 * Mirrored in user/ulib.h for user-space access (kept in sync by
 * convention since user programs don't include kernel headers).
 */

#include "types.h"

struct fbinfo {
    uint32 width;
    uint32 height;
    uint32 pitch;       /* Bytes per row */
    uint32 bpp;         /* Bits per pixel */
    uint32 size;        /* Total framebuffer size in bytes */
};
