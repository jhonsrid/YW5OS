/* yw5os linker script for i386 - higher-half kernel */
/* Loaded at physical 0x00100000, executes at virtual 0xC0100000. */

ENTRY(_start)
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)

KERNBASE = 0xC0000000;

SECTIONS
{
    . = KERNBASE + 0x00100000;

    .text : AT(ADDR(.text) - KERNBASE) {
        KEEP(*(.multiboot))
        KEEP(*(.text.boot))
        *(.text .text.*)
    }

    .rodata : AT(ADDR(.rodata) - KERNBASE) {
        *(.rodata .rodata.*)
    }

    . = ALIGN(4096);
    .data : AT(ADDR(.data) - KERNBASE) {
        *(.data .data.*)
    }

    . = ALIGN(4096);
    __bss_start = .;
    .bss : AT(ADDR(.bss) - KERNBASE) {
        *(.bss .bss.*)
        *(COMMON)
    }
    __bss_end = .;

    . = ALIGN(4096);
    __end = .;
}

/* The multiboot loader jumps to e_entry in protected mode with paging
 * off, so the entry symbol must be a *physical* address. */
_start = entry - KERNBASE;
