/*
 * bootmain.c - YW5OS stage 2, 32-bit C: ELF loader.
 *
 * Entered from boot2.S in 32-bit protected mode (paging off, segments
 * flat, ESP at 0x7000). Reads the kernel ELF off the boot disk via
 * polled PIO ATA, parses program headers, copies each PT_LOAD segment
 * to its physical address, builds a struct boot_info at low memory,
 * and jumps to the kernel ELF entry point with:
 *
 *      eax = BOOTINFO_MAGIC          (acts like multiboot magic)
 *      ebx = phys addr of boot_info  (acts like multiboot info ptr)
 *
 * The kernel's existing boot.S happily picks up these two registers
 * and passes them to kernel_main(mb_magic, mb_info), which detects
 * BOOTINFO_MAGIC and copies the struct.
 *
 * Disk layout assumed:
 *   sector 0       : boot1.bin (this MBR)
 *   sectors 1..63  : boot2.bin (this stage)
 *   sector 64...   : kernel.elf (raw ELF file)
 *   sector 2048... : fs.img content
 *
 * Memory layout we use:
 *   0x07000        : stack top (set by boot2.S)
 *   0x07BFC        : boot drive number (uint32, set by boot2.S)
 *   0x07C00..      : the now-finished boot1 / boot2 region
 *   0x09000        : struct boot_info we hand to the kernel
 *   0x10000        : 4 KiB scratch buffer for ELF header / per-sector reads
 *   0x100000+      : where kernel ELF segments get loaded
 */

#include "types.h"
#include "elf.h"
#include "bootinfo.h"

#define KERNEL_LBA      64u
#define KERNEL_MEM_BASE 0x10000u  /* where boot2.S loads kernel for floppy */

/* ---------- Tiny inline helpers (no libc) ---------- */

static inline void outb(uint16 port, uint8 v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline uint8 inb(uint16 port)
{
    uint8 v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void insl(uint16 port, void *addr, uint32 cnt)
{
    __asm__ volatile("cld; rep insl"
                     : "=D"(addr), "=c"(cnt)
                     : "d"(port), "0"(addr), "1"(cnt)
                     : "memory", "cc");
}

static void *bm_memcpy(void *dst, const void *src, uint32 n)
{
    uint8 *d = (uint8 *)dst;
    const uint8 *s = (const uint8 *)src;
    while (n--) *d++ = *s++;
    return dst;
}

/* LZ4 raw block decompressor. Decompresses `comp_sz` bytes from
   `src` into `dst`. Returns number of bytes written. */
#define LZ4_MAGIC 0x4C5A3421u

static uint32 lz4_decompress(const uint8 *src, uint8 *dst,
                              uint32 comp_sz)
{
    const uint8 *send = src + comp_sz;
    uint8 *dstart = dst;

    while (src < send) {
        uint8 token = *src++;

        /* Literal length */
        uint32 lit = token >> 4;
        if (lit == 15) {
            uint8 b;
            do { b = *src++; lit += b; } while (b == 255);
        }
        /* Copy literals */
        const uint8 *ls = src;
        src += lit;
        while (lit--) *dst++ = *ls++;
        if (src >= send) break;

        /* Match offset (little-endian 16-bit) */
        uint32 off = src[0] | ((uint32)src[1] << 8);
        src += 2;

        /* Match length */
        uint32 mat = (token & 0x0F) + 4;
        if ((token & 0x0F) == 15) {
            uint8 b;
            do { b = *src++; mat += b; } while (b == 255);
        }

        /* Copy match (byte-by-byte for overlapping copies) */
        uint8 *ref = dst - off;
        while (mat--) *dst++ = *ref++;
    }
    return (uint32)(dst - dstart);
}

static void *bm_memset(void *dst, int c, uint32 n)
{
    uint8 *d = (uint8 *)dst;
    while (n--) *d++ = (uint8)c;
    return dst;
}

/* ---------- Polled PIO ATA, primary master ---------- *
 *
 * Same controller (0x1F0..0x1F7 / 0x3F6) the kernel's ide.c uses, but
 * one sector at a time and with the simplest possible state machine.
 * The kernel re-initialises the controller after we hand off, so we
 * don't need to leave it in any particular state.
 */

#define ATA_DATA      0x1F0
#define ATA_NSECT     0x1F2
#define ATA_LBA0      0x1F3
#define ATA_LBA1      0x1F4
#define ATA_LBA2      0x1F5
#define ATA_DRV       0x1F6
#define ATA_STATUS    0x1F7
#define ATA_CMD       0x1F7
#define ATA_CTL       0x3F6

#define ATA_BSY       0x80
#define ATA_DRDY      0x40
#define ATA_DF        0x20
#define ATA_ERR       0x01

static void ata_wait(void)
{
    while ((inb(ATA_STATUS) & (ATA_BSY | ATA_DRDY)) != ATA_DRDY)
        ;
}

static void ata_read_sector(uint32 lba, void *dst)
{
    ata_wait();
    outb(ATA_CTL,  0x02);                              /* nIEN */
    outb(ATA_NSECT, 1);
    outb(ATA_LBA0, (uint8)( lba        & 0xFF));
    outb(ATA_LBA1, (uint8)((lba >>  8) & 0xFF));
    outb(ATA_LBA2, (uint8)((lba >> 16) & 0xFF));
    outb(ATA_DRV,  (uint8)(0xE0 | ((lba >> 24) & 0x0F))); /* LBA, master */
    outb(ATA_CMD,  0x20);                              /* READ SECTORS */
    ata_wait();
    insl(ATA_DATA, dst, 512 / 4);
}

/* ---------- ELF segment load via per-sector scratch ---------- *
 *
 * Uses a 512-byte scratch buffer so that any combination of source
 * file offsets and destination physical addresses works, regardless
 * of segment alignment in the ELF. This is slower than the xv6
 * "round pa down to a sector boundary and accept a few bytes of
 * trash" trick, but always correct, and the speed difference at boot
 * time is irrelevant.
 */

static uint8 sect_buf[512];

static void readseg(uint8 *pa, uint32 count, uint32 offset)
{
    extern volatile uint32 boot_drive;
    if (boot_drive < 0x80) {
        /* Floppy: kernel was preloaded to KERNEL_MEM_BASE by boot2.S */
        bm_memcpy(pa, (uint8 *)(KERNEL_MEM_BASE + offset), count);
    } else {
        /* IDE: read from ATA PIO */
        while (count > 0) {
            uint32 sec     = KERNEL_LBA + (offset / 512);
            uint32 sec_off = offset % 512;
            uint32 nbytes  = 512 - sec_off;
            if (nbytes > count) nbytes = count;
            ata_read_sector(sec, sect_buf);
            bm_memcpy(pa, sect_buf + sec_off, nbytes);
            pa     += nbytes;
            offset += nbytes;
            count  -= nbytes;
        }
    }
}

/* ---------- bootmain ---------- */

#define ELF_SCRATCH 0x10000u
#define BOOTINFO_PA 0x09000u

void bootmain(void)
{
    struct elfhdr *elf = (struct elfhdr *)ELF_SCRATCH;

    /* Read the first 4 KiB of the ELF (header + program header table). */
    readseg((uint8 *)elf, 4096, 0);

    if (elf->magic != ELF_MAGIC)
        goto bad;

    /* Walk program headers, load each PT_LOAD segment to its paddr. */
    struct proghdr *ph  = (struct proghdr *)((uint8 *)elf + elf->phoff);
    struct proghdr *eph = ph + elf->phnum;
    for (; ph < eph; ph++) {
        if (ph->type != PT_LOAD)
            continue;
        uint8 *pa = (uint8 *)ph->paddr;
        readseg(pa, ph->filesz, ph->off);
        if (ph->memsz > ph->filesz)
            bm_memset(pa + ph->filesz, 0, ph->memsz - ph->filesz);
    }

    /* Build the boot_info struct the kernel will read. boot2.S
       stashed the BIOS drive number and the int 0x12 / int 0x15
       memory size results in its own .data while we still had real
       mode; copy them all across along with our magic. The card is
       left in BIOS text mode 3 -- no framebuffer fields to populate. */
    extern volatile uint32 boot_drive;
    extern volatile uint32 bios_mem_lower;
    extern volatile uint32 bios_mem_upper;
    struct boot_info *bi = (struct boot_info *)BOOTINFO_PA;
    bm_memset(bi, 0, sizeof(*bi));
    bi->magic          = BOOTINFO_MAGIC;
    bi->boot_drive     = boot_drive;
    bi->mem_lower_kb   = bios_mem_lower;
    bi->mem_upper_kb   = bios_mem_upper;
    bi->fs_lba_offset  = FS_LBA_OFFSET;
    /* Floppy: filesystem was loaded to top of RAM by boot2.S.
       If the data starts with LZ4_MAGIC, decompress in-place. */
    if (boot_drive < 0x80) {
        uint32 rd_sectors = (2880 - FS_LBA_OFFSET);
        uint32 rd_raw     = rd_sectors * 512u;
        uint32 memtop     = (1024 + bios_mem_upper) * 1024u;
        if (memtop > 0x02000000u) memtop = 0x02000000u; /* PHYSTOP */
        uint32 rd_pa      = (memtop - rd_raw) & ~0xFFFu;

        uint32 *hdr = (uint32 *)rd_pa;
        if (hdr[0] == LZ4_MAGIC) {
            uint32 orig_sz = hdr[1];
            uint32 comp_sz = hdr[2];
            uint8 *comp_data = (uint8 *)(rd_pa + 12);

            /* Move compressed data to the END of the ramdisk area
               so decompression from start doesn't overwrite it. */
            uint8 *safe = (uint8 *)(rd_pa + orig_sz - comp_sz);
            /* Copy backwards to handle overlap */
            for (uint32 i = comp_sz; i > 0; i--)
                safe[i - 1] = comp_data[i - 1];

            lz4_decompress(safe, (uint8 *)rd_pa, comp_sz);
            bi->ramdisk_pa   = rd_pa;
            bi->ramdisk_size = orig_sz;
        } else {
            bi->ramdisk_pa   = rd_pa;
            bi->ramdisk_size = rd_raw;
        }
    } else {
        bi->ramdisk_pa   = 0;
        bi->ramdisk_size = 0;
    }

    /* Hand off to the kernel ELF entry point. boot.S in the kernel
       expects (eax, ebx) = (mb_magic, mb_info), and just stashes them
       on the stack as the args to kernel_main. We pass our own magic
       and a pointer to the boot_info we just built. */
    uint32 entry = elf->entry;
    __asm__ volatile(
        "movl %0, %%eax\n\t"
        "movl %1, %%ebx\n\t"
        "jmp  *%2\n\t"
        :
        : "i"(BOOTINFO_MAGIC), "r"((uint32)BOOTINFO_PA), "r"(entry)
        : "eax", "ebx");

bad:
    /* If we ever get here, sit and spin. boot2.S has already lost
       the BIOS, so we can't print to the screen -- leave it to a
       human-with-a-debugger to figure out. */
    for (;;)
        __asm__ volatile("hlt");
}
