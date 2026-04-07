/*
 * boot1.S - YW5OS stage 1 bootloader (MBR, sector 0).
 *
 * Loaded by the BIOS at physical 0000:7C00 in 16-bit real mode with
 * DL = BIOS drive number. Must end with the 0x55 0xAA signature at
 * offset 510, total size <= 512 bytes.
 *
 * Job: load stage 2 (boot2.bin) from sectors 1..N of the boot disk
 * to physical 0x7E00 (immediately after this MBR), then far-jump to
 * it, preserving DL so stage 2 can keep using the BIOS drive number.
 *
 * Disk reads use BIOS int 13h AH=42h (extended LBA), which is required
 * for any disk that may be larger than the legacy CHS geometry can
 * address. We probe AH=41h for LBA-extensions support and refuse to
 * boot if missing — every PC from the late 90s onwards (and certainly
 * QEMU and 86Box) supports it.
 *
 * Memory layout at the moment of the far-jump:
 *   0x0000:7C00  this MBR (just-executed code)
 *   0x0000:7E00  boot2.bin loaded here
 *   0x0000:7C00  initial SP (stack grows down past the MBR)
 *
 * Stage 2 expects DL = boot drive number on entry.
 */

.code16
.section .text
.globl _start
_start:
    cli
    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    $0x7C00, %sp
    cld
    sti

    /* Save BIOS drive number for the int-13h calls below and for
       handing off to stage 2. */
    movb    %dl, drive

    /* Probe int 13h LBA extensions: AH=41h, BX=55AAh, DL=drive.
       On success: CF=0, BX=AA55h, CX bit 0 = packet-access support. */
    movb    $0x41, %ah
    movw    $0x55AA, %bx
    int     $0x13
    jc      no_lba
    cmpw    $0xAA55, %bx
    jne     no_lba
    testb   $0x01, %cl
    jz      no_lba

    /* Read 32 sectors starting at LBA 1 to physical 0:7E00. */
    movw    $dap, %si
    movb    drive, %dl
    movb    $0x42, %ah
    int     $0x13
    jc      read_fail

    /* Hand off to stage 2 with DL = drive number. */
    movb    drive, %dl
    ljmp    $0x0000, $0x7E00

no_lba:
    movb    $'L', %al
    jmp     panic
read_fail:
    movb    $'R', %al
panic:
    /* BIOS teletype: AH=0Eh, AL=char, BH=page, BL=color */
    movb    $0x0E, %ah
    movw    $0x0007, %bx
    int     $0x10
hang:
    hlt
    jmp     hang

/* Disk Address Packet for int 13h AH=42h. */
.align 4
dap:
    .byte   0x10            /* size of packet                   */
    .byte   0x00            /* reserved                         */
    .word   32              /* number of sectors to transfer    */
    .word   0x7E00          /* destination offset               */
    .word   0x0000          /* destination segment              */
    .long   1               /* starting LBA (low  32 bits)      */
    .long   0               /* starting LBA (high 32 bits)      */

drive:
    .byte   0
