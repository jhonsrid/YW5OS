/*
 * boot2.S - YW5OS stage 2 bootloader, real-mode prelude.
 *
 * Loaded by boot1 (the MBR) at physical 0000:7E00, in 16-bit real
 * mode, with DL = BIOS drive number. boot1 reads 32 sectors of stage 2
 * starting at LBA 1, so this and the rest of bootmain.bin live in the
 * 16 KiB region 0x7E00..0xBE00.
 *
 * Job, in order:
 *   1. Save the BIOS drive number to a known location so the
 *      32-bit C in bootmain.c can pick it up.
 *   2. (Step 4 of the migration plan: VBE int 10h to set the video
 *      mode and stash the LFB pointer in the boot_info struct. For
 *      step 2 this is a no-op; the kernel falls back to the BGA path,
 *      which still works on QEMU.)
 *   3. Enable the A20 line via the fast-A20 port (0x92).
 *   4. Load a flat 32-bit GDT.
 *   5. Set CR0.PE, far-jump into a 32-bit code segment.
 *   6. In 32-bit code: set up data segments + stack and call
 *      bootmain() (defined in bootmain.c).
 *
 * On entry to bootmain we are in 32-bit protected mode with paging
 * still off, segments flat, ESP at 0x7000 (well clear of both the
 * boot1/boot2 region and the loaded kernel area at 0x100000+).
 */

.code16
.section .text
.globl _start
_start:
    cli

    /* Save BIOS drive number for bootmain.c to read later. We stash
       it in our own .data section (see boot_drive below) — NOT at
       some random low-memory address, because the real-mode stack
       lives at SS:0x7C00 and the int-10h VBE calls below will push
       return-flags into the ~0x7BF0..0x7C00 region. */
    movzbl  %dl, %eax
    movl    %eax, (boot_drive)

    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    $0x7C00, %sp

    /* ---------- VBE 2.0 mode-set ----------
     *
     * Call int 10h AX=4F00h to get the VBE controller info, walk the
     * mode list, find one matching 640x480x32 with an LFB, and set it
     * via AX=4F02h. On success leave vbe_found=1 and the raw
     * vbe_mode_info block populated so bootmain() (32-bit C, below)
     * can copy PhysBasePtr/pitch/etc. into boot_info. On any failure
     * set vbe_found=0; the kernel will fall back to its BGA probe
     * (which still works on QEMU as a safety net) or run UART-only.
     *
     * All buffers live in boot2's own .bss which is linked below
     * 0x10000, so they're reachable with real-mode DS=0, ES=0.
     */

    /* Skip the VBE graphics mode-set for now and leave the card in
       BIOS text mode (80x25, buffer at 0xB8000). The kernel uses
       kernel/vga_text.c as its console output on the disk-image /
       86Box path. Re-enabling VBE requires also fixing whatever the
       S3 Trio64V+ mode-set was doing that left the video window
       blank — likely a pitch / LFB-caching issue. */
    jmp     vbe_fail

    /* Tag the info buffer with "VBE2" so the BIOS returns VBE 2.0
       extended fields (in particular PhysBasePtr at offset 0x28 of
       vbe_mode_info). */
    movl    $0x32454256, (vbe_info_block)   /* "VBE2" */

    /* AX=4F00h: get controller info, ES:DI = vbe_info_block. */
    movw    $vbe_info_block, %di
    movw    $0x4F00, %ax
    int     $0x10
    cmpw    $0x004F, %ax
    jne     vbe_fail
    cmpl    $0x41534556, (vbe_info_block)   /* "VESA" */
    jne     vbe_fail

    /* FS:SI = mode list far pointer (offset 0x0E, dword).
       Low word = offset, high word = segment. */
    movw    (vbe_info_block + 0x0E), %si
    movw    (vbe_info_block + 0x10), %ax
    movw    %ax, %fs

vbe_mode_loop:
    movw    %fs:(%si), %cx              /* next mode number */
    cmpw    $0xFFFF, %cx
    je      vbe_fail                    /* exhausted list */

    /* AX=4F01h: get mode info, ES:DI = vbe_mode_info, CX = mode. */
    pushw   %si
    pushw   %fs
    movw    $vbe_mode_info, %di
    movw    $0x4F01, %ax
    int     $0x10
    popw    %fs
    popw    %si
    cmpw    $0x004F, %ax
    jne     vbe_next_mode

    /* Mode must have: attributes bit 7 (LFB available),
       XRes=640, YRes=480, BitsPerPixel=32. */
    testb   $0x80, (vbe_mode_info + 0x00)
    jz      vbe_next_mode
    cmpw    $640,  (vbe_mode_info + 0x12)
    jne     vbe_next_mode
    cmpw    $480,  (vbe_mode_info + 0x14)
    jne     vbe_next_mode
    cmpb    $32,   (vbe_mode_info + 0x19)
    jne     vbe_next_mode

    /* Found a matching mode. Set it: BX = mode | 0x4000 (LFB bit). */
    movw    %cx, %bx
    orw     $0x4000, %bx
    movw    $0x4F02, %ax
    int     $0x10
    cmpw    $0x004F, %ax
    jne     vbe_fail

    movw    $1, (vbe_found)
    jmp     vbe_done

vbe_next_mode:
    addw    $2, %si
    jmp     vbe_mode_loop

vbe_fail:
    movw    $0, (vbe_found)

vbe_done:

    /* Enable A20 via the fast-A20 port. Modern hardware (and 86Box's
       PIIX) implements port 0x92 bit 1 as the A20 gate. */
    inb     $0x92, %al
    testb   $0x02, %al
    jnz     1f
    orb     $0x02, %al
    andb    $0xFE, %al              /* don't accidentally trigger reset */
    outb    %al, $0x92
1:
    /* Load the flat GDT and switch to protected mode. */
    lgdt    gdtdesc
    movl    %cr0, %eax
    orl     $0x1, %eax              /* CR0.PE = 1 */
    movl    %eax, %cr0

    /* Far-jump to flush the prefetch queue and enter 32-bit mode. */
    ljmp    $(SEG_KCODE<<3), $start32

.code32
start32:
    /* Reload all segment registers with the 32-bit data selector. */
    movw    $(SEG_KDATA<<3), %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    $0, %ax
    movw    %ax, %fs
    movw    %ax, %gs

    /* Stack just below boot1/boot2 — well clear of the kernel ELF
       loaded at 0x100000+, of the boot_info struct at 0x9000, and
       of bootmain's own scratch buffer at 0x10000. */
    movl    $0x7000, %esp

    call    bootmain

    /* Should never return. If it does, halt loudly. */
1:  hlt
    jmp     1b

/* ---------- Flat GDT ---------- *
 * Three entries: null, 32-bit code (ring 0, base 0, limit 4 GiB),
 * 32-bit data (same). Selector 0x08 = code, 0x10 = data.
 */
.set SEG_KCODE, 1
.set SEG_KDATA, 2

.p2align 3
gdt:
    .quad   0x0000000000000000      /* 0x00: null            */
    .quad   0x00CF9A000000FFFF      /* 0x08: 32-bit code, 4G */
    .quad   0x00CF92000000FFFF      /* 0x10: 32-bit data, 4G */
gdt_end:

gdtdesc:
    .word   gdt_end - gdt - 1       /* limit                 */
    .long   gdt                     /* base (linear)         */

/* ---------- VBE scratch buffers ---------- *
 *
 * Placed in the boot2 .data section (zero-initialised, but we let
 * objcopy carry the zero bytes in the image since boot2.bin is
 * loaded whole by boot1 — there's no runtime BSS clearing step). The
 * boot2.ld linker script places .data immediately after .rodata, so
 * these end up somewhere in the 0x7E00..0xBE00 range, well within
 * real-mode addressability (offset only, DS = 0).
 *
 * bootmain.c declares matching `extern` symbols and copies the
 * fields it cares about into the boot_info struct.
 */
.data
.globl vbe_found, vbe_info_block, vbe_mode_info, boot_drive

.p2align 2
boot_drive:
    .long   0                       /* BIOS drive number from DL   */

.p2align 2
vbe_found:
    .long   0                       /* 1 on success, 0 on failure */

.p2align 2
vbe_info_block:
    .fill   512, 1, 0               /* 512-byte VBE controller info */

.p2align 2
vbe_mode_info:
    .fill   256, 1, 0               /* 256-byte VBE mode info      */
