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
 * For floppy boot (DL < 0x80), before entering protected mode we
 * also load the kernel to low memory via int 13h and copy the
 * filesystem image to extended memory at 0x500000 by briefly
 * switching to 16-bit protected mode for each sector.
 *
 * The video card is left in BIOS-default text mode 3 (80x25 colour
 * text, character buffer at physical 0xB8000). The kernel uses that
 * as its console -- see kernel/vga_text.c. Graphics applications
 * switch the card into VGA Mode X via direct register programming
 * from kernel/vga_modex.c at runtime; we don't touch video here.
 */

/* Default floppy geometry if not provided (only used for floppy boot). */
#ifndef DISK_SPT
#define DISK_SPT 18
#endif
#ifndef DISK_HEAD
#define DISK_HEAD 2
#endif
#ifndef FLOPPY_FS_LBA
#define FLOPPY_FS_LBA 768
#endif
#ifndef FLOPPY_FS_SECTORS
#define FLOPPY_FS_SECTORS 2112
#endif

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

    /* Enable A20 early -- needed before the floppy filesystem copy
       writes to extended memory (0x500000 has bit 20 set). */
    inb     $0x92, %al
    testb   $0x02, %al
    jnz     a20_done
    orb     $0x02, %al
    andb    $0xFE, %al
    outb    %al, $0x92
a20_done:

    /* If booting from floppy (DL < 0x80), load the kernel into memory
       at 0x10000 using BIOS int 13h before switching to protected mode.
       The ATA PIO code in bootmain only works for IDE hard disks.
       We read 256 sectors (128KB) starting at LBA 64. */
    cmpb    $0x80, (boot_drive)
    jae     skip_floppy_load

    /* Load kernel (sectors 64..319, 256 sectors, 128KB) to 0x10000.
       The filesystem stays on the floppy image but bootmain will
       copy it to extended memory after entering protected mode. */
    movw    $64, (fl_lba)
    movw    $256, (fl_count)
    movw    $0x1000, %ax
    movw    %ax, %es
    xorw    %bx, %bx

fl_loop:
    cmpw    $0, (fl_count)
    je      fl_done
    /* LBA to CHS */
    movw    (fl_lba), %ax
    xorw    %dx, %dx
    movw    $DISK_SPT, %cx
    divw    %cx
    movb    %dl, %cl
    incb    %cl
    xorw    %dx, %dx
    movw    $DISK_HEAD, %di
    divw    %di
    movb    %dl, %dh
    movb    %al, %ch
    movb    (boot_drive), %dl
    movb    $0x02, %ah
    movb    $1, %al
    sti
    int     $0x13
    cli
    jc      fl_err
    addw    $512, %bx
    jnc     1f
    movw    %es, %ax
    addw    $0x1000, %ax
    movw    %ax, %es
    xorw    %bx, %bx
1:  incw    (fl_lba)
    decw    (fl_count)
    /* Print a dot every 18 sectors (one track) as progress */
    decb    (fl_dot_ctr)
    jnz     fl_loop
    movb    $36, (fl_dot_ctr)
    pushw   %es
    pushw   %bx
    movb    $0x0E, %ah
    movb    $'.', %al
    movw    $0x0007, %bx
    int     $0x10
    popw    %bx
    popw    %es
    jmp     fl_loop

fl_puts:
    lodsb
    testb   %al, %al
    jz      fl_puts_done
    movb    $0x0E, %ah
    movw    $0x0007, %bx
    int     $0x10
    jmp     fl_puts
fl_puts_done:
    ret

fl_err:
    movw    $0xB800, %ax
    movw    %ax, %es
    movw    $0x4F52, %es:(0)
1:  hlt
    jmp     1b

fl_done:
    /* Print filesystem loading message */
    movw    $fl_fs_msg, %si
    call    fl_puts

    /* Load filesystem (sectors 768..2879, 1056 KiB) into extended
       memory at physical 0x500000.  For each sector we read it to
       a low-memory buffer via BIOS int 13h, then briefly enter
       16-bit protected mode (proper ljmp to a 16-bit code segment)
       to copy the 512 bytes using 32-bit data segments. */
    lgdt    gdtdesc

    movw    $FLOPPY_FS_LBA, (fl_lba)
    movw    $FLOPPY_FS_SECTORS, (fl_count)
    movb    $36, (fl_dot_ctr)

    /* Place ramdisk at top of physical RAM, page-aligned.
       Cap at PHYSTOP (32 MiB) so it falls within the kernel's
       mapped region. */
    movl    (bios_mem_upper), %eax
    addl    $1024, %eax             /* total KiB incl. first 1 MiB */
    shll    $10, %eax               /* bytes */
    cmpl    $0x2000000, %eax
    jbe     1f
    movl    $0x2000000, %eax
    /* Ramdisk reserves (2880 - FLOPPY_FS_LBA) * 512 bytes at the top
       of physical RAM; bootmain.c will later LZ4-decompress the
       payload in place inside that window. Must exactly match the
       bootmain.c calculation. */
1:  subl    $((2880 - FLOPPY_FS_LBA) * 512), %eax
    andl    $0xFFFFF000, %eax       /* page-align down */
    movl    %eax, (fl_ext_dst)

fl_fs_loop:
    cmpw    $0, (fl_count)
    je      fl_fs_done

    /* Read one sector to 0x9800 via BIOS int 13h. */
    movw    $0x0980, %ax
    movw    %ax, %es
    xorw    %bx, %bx
    movw    (fl_lba), %ax
    xorw    %dx, %dx
    movw    $DISK_SPT, %cx
    divw    %cx
    movb    %dl, %cl
    incb    %cl
    xorw    %dx, %dx
    movw    $DISK_HEAD, %di
    divw    %di
    movb    %dl, %dh
    movb    %al, %ch
    movb    (boot_drive), %dl
    movb    $0x02, %ah
    movb    $1, %al
    sti
    int     $0x13
    cli
    jc      fl_fs_err

    /* Enter 16-bit protected mode to copy 512 bytes above 1 MiB.
       The ljmp flushes the prefetch queue and loads CS with the
       16-bit code descriptor (SEG_KCODE16). */
    movl    %cr0, %eax
    orl     $1, %eax
    movl    %eax, %cr0
    ljmp    $(SEG_KCODE16<<3), $fl_pm_copy

fl_pm_copy:
    movw    $(SEG_KDATA<<3), %ax
    movw    %ax, %ds
    movw    %ax, %es

    movl    $0x9800, %esi
    movl    (fl_ext_dst), %edi
    movl    $128, %ecx
    cld
    .byte   0x67                    /* use 32-bit ESI/EDI/ECX */
    rep movsl                       /* GAS adds 0x66 for dword */

    /* Back to real mode.  Clear PE, then ljmp to reload CS with
       real-mode attributes (base=0, limit=64K). */
    movl    %cr0, %eax
    andb    $0xFE, %al
    movl    %eax, %cr0
    ljmp    $0, $fl_pm_back

fl_pm_back:
    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es

    addl    $512, (fl_ext_dst)
    incw    (fl_lba)
    decw    (fl_count)
    /* Print a dot every 18 sectors */
    decb    (fl_dot_ctr)
    jnz     fl_fs_loop
    movb    $36, (fl_dot_ctr)
    movb    $0x0E, %ah
    movb    $'.', %al
    movw    $0x0007, %bx
    int     $0x10
    jmp     fl_fs_loop

fl_fs_err:
    movw    $0xB800, %ax
    movw    %ax, %es
    movw    $0x4F46, %es:(2)
1:  hlt
    jmp     1b

fl_fs_done:
    xorw    %ax, %ax
    movw    %ax, %es
    /* Turn off the floppy drive motor. */
    movw    $0x3F2, %dx             /* FDC Digital Output Register */
    movb    $0x0C, %al              /* no motors, DMA on, no reset */
    outb    %al, %dx

skip_floppy_load:
    cli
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
.set SEG_KCODE16, 3

.p2align 3
gdt:
    .quad   0x0000000000000000      /* 0x00: null            */
    .quad   0x00CF9A000000FFFF      /* 0x08: 32-bit code, 4G */
    .quad   0x00CF92000000FFFF      /* 0x10: 32-bit data, 4G */
    .quad   0x000F9A000000FFFF      /* 0x18: 16-bit code, 1M */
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
fl_lba:
    .word   0
fl_count:
    .word   0
fl_ext_dst:
    .long   0
fl_dot_ctr:
    .byte   36
fl_fs_msg:
    .asciz  "\r\nLoading yw5os filesystem...\r\n"

