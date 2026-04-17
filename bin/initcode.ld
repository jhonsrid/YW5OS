/* Linker script for initcode: linked at user VA 0. */

ENTRY(_start)
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)

SECTIONS
{
    . = 0;
    .text : {
        *(.text .text.*)
        *(.rodata .rodata.*)
        *(.data .data.*)
    }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame) }
}
