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
 *   2. Enable the A20 line via the fast-A20 port (0x92).
 *   3. Load a flat 32-bit GDT.
 *   4. Set CR0.PE, far-jump into a 32-bit code segment.
 *   5. In 32-bit code: set up data segments + stack and call
 *      bootmain() (defined in bootmain.c).
 *
 * On entry to bootmain we are in 32-bit protected mode with paging
 * still off, segments flat, ESP at 0x7000 (well clear of both the
 * boot1/boot2 region and the loaded kernel area at 0x100000+).
 *
 * The video card is left in BIOS-default text mode 3 (80x25 colour
 * text, character buffer at physical 0xB8000). The kernel uses that
 * as its console -- see kernel/vga_text.c. Graphics applications
 * switch the card into VGA Mode X via direct register programming
 * from kernel/vga_modex.c at runtime; we don't touch video here.
 */

.code16
.section .text
.globl _start
_start:
    cli

    /* Save BIOS drive number for bootmain.c to read later. We stash
       it in our own .data section (boot_drive below). */
    movzbl  %dl, %eax
    movl    %eax, (boot_drive)

    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    $0x7C00, %sp

    /* Query the BIOS for memory size while we still have real mode.
     *
     *   int 0x12        → AX = conventional memory size in KiB
     *                     (the 0..640 KiB low region)
     *   int 0x15 AX=E801→ AX = extended memory in 1 KiB units up to
     *                          16 MiB
     *                     BX = extended memory in 64 KiB units above
     *                          16 MiB
     *                     (some old BIOSes return in CX/DX instead;
     *                      prefer AX/BX if non-zero else fall back)
     *
     * Total extended KiB = AX + BX*64. We stash both numbers in
     * boot2 .data so bootmain.c can copy them into the boot_info
     * struct after we've switched to protected mode. */
    sti                              /* int instructions need IF */
    int     $0x12
    movzwl  %ax, %eax
    movl    %eax, (bios_mem_lower)

    movw    $0xE801, %ax
    xorw    %bx, %bx
    xorw    %cx, %cx
    xorw    %dx, %dx
    int     $0x15
    jc      no_e801
    /* If AX/BX are zero, fall back to CX/DX (BIOS quirk). */
    testw   %ax, %ax
    jnz     have_e801
    testw   %bx, %bx
    jnz     have_e801
    movw    %cx, %ax
    movw    %dx, %bx
have_e801:
    movzwl  %ax, %eax                /* KiB below 16 MiB */
    movzwl  %bx, %ebx                /* 64 KiB units above 16 MiB */
    shll    $6, %ebx                 /* * 64 → KiB */
    addl    %ebx, %eax
    movl    %eax, (bios_mem_upper)
    jmp     mem_done
no_e801:
    movl    $0, (bios_mem_upper)
mem_done:
    cli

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

    /* Stack just below boot1/boot2 -- well clear of the kernel ELF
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

/* ---------- boot2 .data ---------- */
.data
.globl boot_drive
.globl bios_mem_lower
.globl bios_mem_upper

.p2align 2
boot_drive:
    .long   0                       /* BIOS drive number from DL */
bios_mem_lower:
    .long   0                       /* int 0x12: KiB of conv mem  */
bios_mem_upper:
    .long   0                       /* int 0x15: KiB above 1 MiB  */
