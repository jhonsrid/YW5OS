/* boot2.ld - Link script for YW5OS stage 2 bootloader.
 *
 * boot1 loads stage 2 to physical 0000:7E00, so all code and data
 * must be linked to start at 0x7E00. The 16-bit prelude in boot2.S
 * (entry symbol _start) MUST be the very first thing in .text -- boot1
 * far-jumps to 0x0000:0x7E00 unconditionally, with no ELF parsing.
 *
 * boot1 reads 32 sectors of stage 2 from disk, so the total binary
 * size after objcopy must be ≤ 32 * 512 = 16 KiB. The build will
 * fail loudly in the Makefile if it grows past that.
 */

ENTRY(_start)
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)

SECTIONS
{
    . = 0x7E00;

    .text : {
        /* boot2.S must come first so its _start lands at 0x7E00. */
        boot/boot2.o(.text)
        boot/boot2.o(.text.*)
        *(.text)
        *(.text.*)
    }

    .rodata : {
        *(.rodata)
        *(.rodata.*)
    }

    .data : {
        *(.data)
        *(.data.*)
    }

    .bss : {
        *(.bss)
        *(.bss.*)
        *(COMMON)
    }

    /DISCARD/ : {
        *(.eh_frame)
        *(.note*)
        *(.comment)
        *(.rel.*)
    }
}
