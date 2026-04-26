/*
 * boot.S - i386 multiboot1 entry, paging bringup, jump to higher half
 *
 * The multiboot loader enters at the physical address of `entry`
 * (= _start = entry - KERNBASE), in 32-bit protected mode with paging
 * off, eax = 0x2BADB002, ebx = pointer to the multiboot info struct.
 *
 * Steps:
 *   1. Stash eax/ebx in registers that survive everything below
 *      (ebp = magic, esi = info -- both untouched by `rep stosb`).
 *   2. Build a bootstrap page directory using two 4 MiB PSE entries:
 *        PDE[0]   -> PA 0  (identity, so the next instructions still run)
 *        PDE[768] -> PA 0  (KERNBASE virtual mapping)
 *   3. Set CR3, CR0.PG.
 *   4. Indirect jump to a high-half address.
 *   5. Zero BSS, set up stack_top, push mb_magic/mb_info, call kernel_main.
 */

.set KERNBASE,    0xC0000000
.set MB_MAGIC,    0x1BADB002
.set MB_FLAGS,    0x00000007          /* PAGE_ALIGN | MEMINFO | VIDEO */
.set MB_CHECKSUM, -(MB_MAGIC + MB_FLAGS)

/* ---------- Multiboot1 header (must be in first 8 KiB of file) ----------
 *
 * With FLAGS bit 2 set, the loader switches to the requested video mode
 * and reports the framebuffer back through the multiboot info struct.
 *
 * Layout (offsets from header start):
 *   0:  magic            }
 *   4:  flags            } basic
 *   8:  checksum         }
 *  12:  header_addr      }
 *  16:  load_addr        } only consulted if bit 16 set -- we leave them 0
 *  20:  load_end_addr    }
 *  24:  bss_end_addr     }
 *  28:  entry_addr       }
 *  32:  mode_type        (0 = linear graphics, 1 = text)
 *  36:  width            (640)
 *  40:  height           (480)
 *  44:  depth            (32 bpp)
 */
.section .multiboot, "a"
.align 4
.long MB_MAGIC
.long MB_FLAGS
.long MB_CHECKSUM
.long 0                /* header_addr   */
.long 0                /* load_addr     */
.long 0                /* load_end_addr */
.long 0                /* bss_end_addr  */
.long 0                /* entry_addr    */
.long 0                /* mode_type = linear graphics */
.long 640              /* width  */
.long 480              /* height */
.long 32               /* depth  */

/* ---------- Bootstrap page table + directory ----------
 *
 * Maps the first 4 MiB using 4 KiB pages (no PSE) so we boot on
 * any CPU from the 386 onward -- the 486 doesn't have CR4 and
 * would #UD on the movl %cr4 that PSE requires. Both the identity
 * map (PDE[0]) and the higher-half map (PDE[768]) point to the
 * same page table.
 */
.section .data
.align 4096
entry_pgtab:
    .set i, 0
    .rept 1024
    .long (i * 0x1000) | 0x003       /* PA i*4K, P|RW */
    .set i, i+1
    .endr

.align 4096
.globl entry_pgdir
entry_pgdir:
    .long (entry_pgtab - KERNBASE) + 0x003    /* PDE[0]   → entry_pgtab */
    .rept 767
    .long 0
    .endr
    .long (entry_pgtab - KERNBASE) + 0x003    /* PDE[768] → entry_pgtab */
    .rept 255
    .long 0
    .endr

/* ---------- Boot stack (BSS, in high half after paging) ---------- */
.section .bss
.align 16
.globl stack_bottom
stack_bottom:
    .skip 16384
.globl stack_top
stack_top:

/* ---------- Entry point ---------- */
.section .text.boot, "ax"
.globl entry
.type entry, @function
entry:
    /* Save multiboot args in regs that survive `rep stosb` (which uses
       edi, ecx, eax). ebp and esi are untouched by the BSS zero loop. */
    movl    %eax, %ebp                /* ebp = mb magic */
    movl    %ebx, %esi                /* esi = mb info  */

    /* CR3 = physical address of entry_pgdir.
       No CR4.PSE -- we use 4 KiB page tables so this works on 486. */
    movl    $(entry_pgdir - KERNBASE), %eax
    movl    %eax, %cr3

    /* CR0: enable paging + write-protect, plus configure x87 FPU.
       Bit 31 (PG) | bit 16 (WP) | bit 5 (NE: native FP error reporting,
       raises #MF instead of legacy IRQ13) | bit 1 (MP: monitor coproc,
       so fwait honors TS). Bit 2 (EM: emulate FP, traps every FP op)
       must be cleared so the 387 actually runs. We assume a 486DX or
       above -- step (1) of the FPU-always-present plan. */
    movl    %cr0, %eax
    andl    $0xfffffffb, %eax              /* clear EM (bit 2) */
    orl     $0x80010022, %eax              /* set PG | WP | NE | MP */
    movl    %eax, %cr0
    fninit                                 /* reset 387 to known state */

    /* Jump to a high-half address. Symbols resolve to their high VA. */
    movl    $relocated, %eax
    jmp     *%eax

relocated:
    /* Running from the high half now. */

    /* Zero BSS. Multiboot does not do this for us. */
    cli
    movl    $__bss_start, %edi
    movl    $__bss_end,   %ecx
    subl    %edi, %ecx
    xorl    %eax, %eax
    cld
    rep stosb

    /* Set up the kernel stack and call kernel_main(magic, info). */
    movl    $stack_top, %esp
    pushl   %esi                      /* arg2: mb_info  */
    pushl   %ebp                      /* arg1: mb_magic */
    xorl    %ebp, %ebp                /* terminate frame chain */
    call    kernel_main

.Lhang:
    cli
    hlt
    jmp     .Lhang

.size entry, . - entry
