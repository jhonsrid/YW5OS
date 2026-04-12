/* libc.ld - Linker script for the shared user library.
 *
 * Mapped at VA 0x00300000 in every process. Text segment is shared
 * (same physical pages, read-only) across all processes. Data+BSS
 * is per-process (allocated and initialized fresh on each exec).
 */

ENTRY(_libc_dummy)
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)

SECTIONS
{
    . = 0x00300000;

    .text : {
        *(.text .text.*)
    }

    .rodata : {
        *(.rodata .rodata.*)
    }

    /* Page-align the data so the kernel can map text pages as
       read-only/shared and data+BSS pages as read-write/private. */
    . = ALIGN(4096);
    _libc_data_start = .;

    .data : {
        *(.data .data.*)
    }

    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    }

    . = ALIGN(4096);
    _libc_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame) *(.rel.*) }
}
