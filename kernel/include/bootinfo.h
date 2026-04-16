#pragma once

/*
 * bootinfo.h - Loader-agnostic boot information passed to kernel_main.
 *
 * The kernel can be loaded by either:
 *   (a) a multiboot1 loader (QEMU `-kernel kernel.elf`), in which case
 *       boot.S receives the multiboot info struct from the loader and
 *       kernel_main translates it into a struct boot_info; or
 *   (b) a stage2 bootloader off a disk image (the 86Box path), which
 *       builds the struct boot_info itself in real mode (after running
 *       VBE int 10h to set the video mode and int 15h to size memory)
 *       and passes a pointer to it through to the kernel.
 *
 * Everything past kernel_main consumes only struct boot_info, so the
 * rest of the kernel doesn't need to know which loader brought it up.
 */

#include "types.h"

#define BOOTINFO_MAGIC 0x59573500u   /* 'YW5\0' */

struct boot_info {
    uint32 magic;          /* BOOTINFO_MAGIC                                */
    uint32 mem_lower_kb;   /* conventional memory in KiB (0 if unknown)     */
    uint32 mem_upper_kb;   /* memory above 1 MiB in KiB    (0 if unknown)   */
    uint32 boot_drive;     /* BIOS drive number (disk-image path); 0 else   */
    uint32 fs_lba_offset;  /* sector offset of filesystem on disk           */
    uint32 ramdisk_pa;     /* phys addr of RAM disk (floppy), 0 if IDE     */
    uint32 ramdisk_size;   /* size of RAM disk in bytes                    */
};
