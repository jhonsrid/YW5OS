/*
 * boot1.S - YW5OS stage 1 bootloader (MBR, sector 0).
 *
 * Loaded by the BIOS at 0000:7C00, DL = drive number. Must fit in
 * 510 bytes + 0x55AA signature = 512 bytes.
 *
 * Job: load boot2 (32 sectors starting at LBA 1) to 0x7E00, then
 * far-jump to it. Two read paths:
 *
 *   1. LBA (int 13h AH=42h) -- probed first, fast, used by modern
 *      BIOSes, QEMU, and most 86Box Pentium-era machines.
 *
 *   2. CHS fallback (int 13h AH=02h) -- one sector at a time with
 *      LBA→CHS conversion using geometry from AH=08h. Works on
 *      486-era BIOSes that lack EDD (Extended Disk Drive) support.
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

    /* Save BIOS drive number. */
    movb    %dl, drive

    /* ---- Try LBA extensions first -------------------------------- */
    movb    $0x41, %ah
    movw    $0x55AA, %bx
    int     $0x13
    jc      chs_fallback
    cmpw    $0xAA55, %bx
    jne     chs_fallback
    testb   $0x01, %cl
    jz      chs_fallback

    /* LBA read: 32 sectors at LBA 1 → 0:7E00. */
    movw    $dap, %si
    movb    drive, %dl
    movb    $0x42, %ah
    int     $0x13
    jc      read_fail

    movw    $msg, %si
    call    puts
    movb    drive, %dl
    ljmp    $0x0000, $0x7E00

    /* ---- CHS fallback -------------------------------------------- *
     *
     * Read 32 sectors one at a time with LBA→CHS conversion. The
     * geometry (SPT and heads) is compiled in from the Makefile's
     * DISK_SPT / DISK_HEAD so we don't need AH=08h, which some
     * 486-era BIOSes don't implement reliably for hard disks.
     */
chs_fallback:
    /* Reset the disk system -- some 486-era BIOSes need this after
       a failed AH=41h LBA probe, or simply before the first CHS
       read, to put the controller in a known state. */
    xorw    %ax, %ax            /* AH=00h: Reset Disk System */
    movb    drive, %dl
    int     $0x13

    /* Ensure segment registers are clean for AH=02h reads. The
       failed LBA probe or the reset may have clobbered ES. */
    xorw    %ax, %ax
    movw    %ax, %es
    movw    %ax, %ds

    movw    $DISK_SPT, spt
    movw    $DISK_HEAD, nheads

    movw    $0x7E00, buf_ptr      /* destination pointer */
    movw    $1, cur_lba           /* start at LBA 1 */
    movw    $32, remaining        /* 32 sectors to load */

chs_loop:
    /* LBA → CHS conversion:
       temp = LBA / SPT            cylinder×heads + head offset
       sector = (LBA % SPT) + 1    (CHS sectors are 1-based)
       head = temp % heads
       cylinder = temp / heads */
    movw    cur_lba, %ax
    xorw    %dx, %dx
    divw    spt                 /* AX = temp, DX = LBA % SPT */
    movb    %dl, %cl            /* CL = sector (will +1 below) */
    incb    %cl                 /* sectors are 1-based */
    xorw    %dx, %dx
    divw    nheads              /* AX = cylinder, DX = head */
    movb    %al, %ch            /* CH = cylinder low 8 bits */
    movb    %dl, %dh            /* DH = head */
    /* CL bits 7:6 = cylinder bits 9:8 -- zero for our <1024 disk */

    movb    $3, retries           /* 3 attempts per sector */
retry:
    movw    buf_ptr, %bx         /* reload BX every iteration --
                                    some BIOSes clobber it */
    movb    $0x02, %ah          /* AH=02h: Read Sectors */
    movb    $1, %al             /* 1 sector */
    movb    drive, %dl
    int     $0x13
    jnc     read_ok
    /* Reset + retry on error (standard bootloader practice). */
    decb    retries
    jz      read_fail
    xorw    %ax, %ax            /* AH=00h: Reset */
    movb    drive, %dl
    int     $0x13
    jmp     retry
read_ok:
    addw    $512, buf_ptr
    incw    cur_lba
    decw    remaining
    jnz     chs_loop

    /* Done -- hand off to boot2. */
    movw    $msg, %si
    call    puts
    movb    drive, %dl
    ljmp    $0x0000, $0x7E00

    /* ---- Print NUL-terminated string at SI via BIOS teletype ------- */
puts:
    lodsb
    testb   %al, %al
    jz      puts_done
    movb    $0x0E, %ah
    movw    $0x0007, %bx
    int     $0x10
    jmp     puts
puts_done:
    ret

    /* ---- Error handlers ------------------------------------------ */
read_fail:
    movb    $'R', %al
    jmp     panic
panic:
    movb    $0x0E, %ah
    movw    $0x0007, %bx
    int     $0x10
hang:
    hlt
    jmp     hang

    /* ---- Data ---------------------------------------------------- */
.align 4
dap:
    .byte   0x10            /* size of packet               */
    .byte   0x00            /* reserved                     */
    .word   32              /* sectors to transfer           */
    .word   0x7E00          /* destination offset            */
    .word   0x0000          /* destination segment           */
    .long   1               /* starting LBA (low 32 bits)    */
    .long   0               /* starting LBA (high 32 bits)   */

drive:      .byte   0

/* These are stored as words (high byte zero) so `divw` can use
   them directly.  We write the low byte via `movb ..., spt` etc.
   and the high byte stays 0 from the .word 0 initialiser. */
.align 2
spt:        .word   0       /* sectors per track */
nheads:     .word   0       /* number of heads */
cur_lba:    .word   0
remaining:  .word   0
buf_ptr:    .word   0
retries:    .byte   0
msg:        .asciz  "Loading yw5os kernel...\r\n"
