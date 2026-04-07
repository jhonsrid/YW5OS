/* boot1.ld - Link script for the YW5OS MBR (stage 1).
 *
 * The BIOS loads us at physical 0000:7C00. We're pure real-mode code
 * with no data section to speak of, so the whole thing collapses into
 * a single .text that must fit in the first 510 bytes of sector 0,
 * followed by the 0xAA55 signature at bytes 510..511.
 *
 * The signature is emitted by the Makefile via objcopy padding after
 * the raw binary is produced, NOT by this linker script, because lld
 * doesn't have a clean way to enforce a tail magic without also
 * inflating the file beyond 512 bytes.
 */

ENTRY(_start)
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)

SECTIONS
{
    . = 0x7C00;

    .text : {
        *(.text)
        *(.text.*)
    }

    /DISCARD/ : {
        *(.eh_frame)
        *(.note*)
        *(.comment)
        *(.rel.*)
    }
}
