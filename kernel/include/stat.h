#pragma once

#include "types.h"

struct stat {
    uint16 type;    /* T_DIR, T_FILE, T_DEVICE */
    uint16 mode;    /* Permission bits */
    uint32 dev;     /* Device number */
    uint32 ino;     /* Inode number */
    uint16 nlink;   /* Number of links */
    uint32 size;    /* File size in bytes */
};
