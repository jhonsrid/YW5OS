/*
 * ramdisk_data.S - Embed the filesystem image into the kernel.
 *
 * Note: .data section so it's writable (RAM disk needs read+write).
 */

.section .data
.globl ramdisk_start
.globl ramdisk_end

ramdisk_start:
    .incbin "fs.img"
ramdisk_end:
