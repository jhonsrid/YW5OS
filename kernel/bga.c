/*
 * bga.c - Bochs Graphics Adapter (BGA) linear framebuffer driver
 *
 * Despite QEMU's misleading `-vga std` flag name, this driver does NOT
 * talk to a legacy IBM VGA register set. It uses the Bochs Display
 * Interface (BGA) registers at I/O ports 0x01CE/0x01CF — a non-VGA
 * mode-set extension shared by Bochs, QEMU std-vga, and most VBE BIOSes
 * — to program a 640x480x32 linear framebuffer. The LFB physical
 * address is discovered via PCI BAR0 of the std-vga device
 * (vendor 0x1234, device 0x1111).
 *
 * Two halves of the LFB are used as front and back buffers (BGA virtual
 * height = 960). fb_flip() swaps them by reprogramming the BGA Y_OFFSET
 * register — true hardware page flipping, no copies.
 *
 * On top of that we render a kernel text console using the 8x16 font
 * from font8x16.c, so kernel printf appears on screen as well as on
 * the UART.
 *
 * The exported syscall names (fbmap/fbinfo/fbflip) keep the generic
 * "framebuffer" terminology to remain implementation-agnostic.
 */

#include "types.h"
#include "x86.h"
#include "vm.h"
#include "kalloc.h"
#include "string.h"
#include "printf.h"
#include "bga.h"

/* Multiboot1 info struct (only the fields we need). */
#define MBI_FB_FLAG  (1u << 12)

struct mb_info {
    uint32 flags;
    uint32 mem_lower;
    uint32 mem_upper;
    uint32 boot_device;
    uint32 cmdline;
    uint32 mods_count;
    uint32 mods_addr;
    uint32 syms[4];
    uint32 mmap_length;
    uint32 mmap_addr;
    uint32 drives_length;
    uint32 drives_addr;
    uint32 config_table;
    uint32 boot_loader_name;
    uint32 apm_table;
    uint32 vbe_control_info;
    uint32 vbe_mode_info;
    uint16 vbe_mode;
    uint16 vbe_interface_seg;
    uint16 vbe_interface_off;
    uint16 vbe_interface_len;
    uint64 framebuffer_addr;
    uint32 framebuffer_pitch;
    uint32 framebuffer_width;
    uint32 framebuffer_height;
    uint8  framebuffer_bpp;
    uint8  framebuffer_type;
    uint8  color_info[6];
} __attribute__((packed));

static int      fb_present;
static uint32   fb_phys;
static uint32   fb_pitch;
static uint32   fb_width;
static uint32   fb_height;
static uint32   fb_bpp;
static uint32   fb_bytes;        /* one buffer (visible region)        */
static uint32   fb_bytes_total;  /* full LFB region (front + back)     */
static int      fb_back;         /* current back-buffer index (0 or 1) */

/* Kernel-side text console state — writes glyphs from font8x16 into the
   FRONT buffer of the LFB. Coordinates are in character cells. */
extern const unsigned char font8x16[256][16];

#define TEXT_FG 0x00C0C0C0u
#define TEXT_BG 0x00000000u

static uint32   text_cols;       /* fb_width  / 8  */
static uint32   text_rows;       /* fb_height / 16 */
static uint32   text_col;
static uint32   text_row;

/* ---------- Bochs Graphics Adapter (BGA) ---------- *
 *
 * QEMU's `-vga std` (and real Bochs/Plex86) emulates BGA, with index/data
 * registers at IO ports 0x01CE/0x01CF. We program a fixed 640x480x32 LFB
 * mode and discover the LFB physical address by scanning the PCI bus for
 * the std-VGA device (vendor 0x1234, device 0x1111, BAR0 = LFB).
 */

#define VBE_DISPI_IOPORT_INDEX 0x01CE
#define VBE_DISPI_IOPORT_DATA  0x01CF

#define VBE_DISPI_INDEX_ID         0
#define VBE_DISPI_INDEX_XRES       1
#define VBE_DISPI_INDEX_YRES       2
#define VBE_DISPI_INDEX_BPP        3
#define VBE_DISPI_INDEX_ENABLE     4
#define VBE_DISPI_INDEX_BANK       5
#define VBE_DISPI_INDEX_VIRT_WIDTH 6
#define VBE_DISPI_INDEX_VIRT_HEIGHT 7

#define VBE_DISPI_DISABLED         0x00
#define VBE_DISPI_ENABLED          0x01
#define VBE_DISPI_LFB_ENABLED      0x40

static void bga_write(uint16 index, uint16 value)
{
    outw(VBE_DISPI_IOPORT_INDEX, index);
    outw(VBE_DISPI_IOPORT_DATA,  value);
}

static uint16 bga_read(uint16 index)
{
    outw(VBE_DISPI_IOPORT_INDEX, index);
    return inw(VBE_DISPI_IOPORT_DATA);
}

/* ---------- Minimal PCI config-space access ---------- */

#define PCI_CONFIG_ADDR 0xCF8
#define PCI_CONFIG_DATA 0xCFC

static uint32 pci_read32(uint8 bus, uint8 dev, uint8 fn, uint8 off)
{
    uint32 addr = 0x80000000u
                | ((uint32)bus << 16)
                | ((uint32)dev << 11)
                | ((uint32)fn  <<  8)
                | (off & 0xFC);
    outl(PCI_CONFIG_ADDR, addr);
    return inl(PCI_CONFIG_DATA);
}

/* Find the std-VGA LFB physical address by scanning the first 32 PCI
   slots on bus 0 for vendor 0x1234 / device 0x1111 and reading BAR0. */
static uint32 pci_find_stdvga_lfb(void)
{
    for (uint8 dev = 0; dev < 32; dev++) {
        uint32 id = pci_read32(0, dev, 0, 0x00);
        if (id == 0xFFFFFFFFu)
            continue;
        uint16 vendor = id & 0xFFFF;
        uint16 device = (id >> 16) & 0xFFFF;
        if (vendor == 0x1234 && device == 0x1111) {
            uint32 bar0 = pci_read32(0, dev, 0, 0x10);
            return bar0 & ~0xFu;        /* mask flag bits */
        }
    }
    return 0;
}

int fb_init_from_mbi(uint32 mb_info_pa)
{
    (void)mb_info_pa;            /* QEMU's mb loader doesn't honor FB req */
    fb_present = 0;

    /* Probe BGA: bochs IDs are 0xB0C0..0xB0C5 */
    uint16 bga_id = bga_read(VBE_DISPI_INDEX_ID);
    if ((bga_id & 0xFFF0) != 0xB0C0) {
        printf("bga: BGA not present (id=0x%x)\n", bga_id);
        return -1;
    }

    /* Find the LFB on the PCI bus. */
    uint32 lfb = pci_find_stdvga_lfb();
    if (lfb == 0) {
        printf("bga: stdvga PCI device not found\n");
        return -1;
    }

    /*
     * Program 640x480x32 with VIRTUAL height 960 so we have a full back
     * buffer in LFB memory directly above the visible region. fbflip()
     * toggles VBE_DISPI_INDEX_Y_OFFSET between 0 and 480 — that's
     * hardware page flipping, no copying.
     */
    bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    bga_write(VBE_DISPI_INDEX_XRES,   640);
    bga_write(VBE_DISPI_INDEX_YRES,   480);
    bga_write(VBE_DISPI_INDEX_BPP,    32);
    bga_write(VBE_DISPI_INDEX_VIRT_WIDTH,  640);
    bga_write(VBE_DISPI_INDEX_VIRT_HEIGHT, 960);
    bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);

    /*
     * Reset offsets in case the ENABLE write zeros them. Y_OFFSET is
     * initialised to fb_height (= 480) so that the SECOND half of the
     * LFB is what's currently being scanned out. That makes the FIRST
     * half (fb0 in the user's mapping) the initial back buffer, which
     * matches the user-side convention `back = 0; fb = back ? fb1 : fb0`
     * — the user immediately starts drawing into the non-displayed
     * buffer with no tearing/flicker on the first frame.
     */
    bga_write(8 /* X_OFFSET */, 0);
    bga_write(9 /* Y_OFFSET */, 480);

    fb_phys        = lfb;
    fb_width       = 640;
    fb_height      = 480;
    fb_bpp         = 32;
    fb_pitch       = 640 * 4;
    fb_bytes       = fb_pitch * fb_height;
    fb_bytes_total = fb_bytes * 2;
    fb_back        = 0;
    fb_present     = 1;

    printf("bga: rev %d.%d, %ux%u (virt %ux%u) %u bpp, lfb @ pa=0x%x (%u KiB)\n",
           (bga_id >> 4) & 0xF, bga_id & 0xF,
           fb_width, fb_height, fb_width, fb_height * 2, fb_bpp,
           fb_phys, fb_bytes_total / 1024);
    return 0;
}

uint32 fb_get_phys_addr(void) { return fb_present ? fb_phys        : 0; }
uint32 fb_get_size(void)      { return fb_present ? fb_bytes_total : 0; }

void fb_get_info(struct fbinfo *info)
{
    if (!info) return;
    if (!fb_present) {
        info->width = info->height = info->pitch = info->bpp = info->size = 0;
        return;
    }
    info->width  = fb_width;
    info->height = fb_height;
    info->pitch  = fb_pitch;
    info->bpp    = fb_bpp;
    info->size   = fb_bytes;
}

int  fb_init(void)  { return fb_present ? 0 : -1; }

/*
 * fb_flip - swap the two halves of the LFB by re-programming the BGA
 * Y_OFFSET. After calling, the half that was being scanned out becomes
 * the new "back" half (free for the user to draw into).
 */
void fb_flip(void)
{
    if (!fb_present)
        return;
    fb_back ^= 1;
    bga_write(9 /* Y_OFFSET */, fb_back ? 0 : fb_height);
}

/* ---------- Kernel text console on the framebuffer ---------- *
 *
 * Renders glyphs from font8x16 directly into the LFB front buffer at
 * its kernel virtual mapping (FB_KVA). Used as a secondary output for
 * printf so boot messages also appear on screen.
 *
 * The LFB physical pages live at fb_phys (0xFD000000 on QEMU std-VGA).
 * We map them into the kernel page directory at FB_KVA. Because all
 * user pgdirs inherit the kernel half (entries 768..1023) via setupkvm,
 * this mapping is visible from every address space.
 */

#define FB_KVA  0xE0000000u      /* kernel-side window for the LFB */

extern pde_t *setupkvm(void);    /* kpgdir is private to vm.c, but */
extern int   mappages(pde_t *pgdir, uint32 va, uint32 sz, uint32 pa, uint32 perm);

/* The kernel page directory is internal to vm.c. Provide an accessor. */
extern pde_t *get_kpgdir(void);

static uint32 *fb_kva_ptr;       /* fb_kva cast as a pixel array */

/*
 * The kernel text console writes to BOTH halves of the LFB so it stays
 * visible regardless of which half is currently being scanned out (the
 * user-mode page-flipping in bounce/gfxtest swaps which half the BGA
 * displays). The first half is at fb_kva_ptr[0..fb_w*fb_h); the second
 * half is at fb_kva_ptr[fb_w*fb_h..2*fb_w*fb_h).
 */
#define FB_BACK_OFFSET (fb_width * fb_height)

static void fb_text_clear(void)
{
    if (!fb_kva_ptr)
        return;
    uint32 npix = fb_width * fb_height;
    for (uint32 i = 0; i < npix; i++) {
        fb_kva_ptr[i]                  = TEXT_BG;
        fb_kva_ptr[i + FB_BACK_OFFSET] = TEXT_BG;
    }
    text_row = text_col = 0;
}

static void fb_draw_glyph(uint32 cx, uint32 cy, unsigned char ch)
{
    if (!fb_kva_ptr)
        return;
    const unsigned char *g = font8x16[ch];
    uint32 px = cx * 8;
    uint32 py = cy * 16;
    for (int row = 0; row < 16; row++) {
        unsigned char bits = g[row];
        uint32 *l0 = fb_kva_ptr                  + (py + row) * fb_width + px;
        uint32 *l1 = fb_kva_ptr + FB_BACK_OFFSET + (py + row) * fb_width + px;
        for (int col = 0; col < 8; col++) {
            uint32 c = (bits & (0x80 >> col)) ? TEXT_FG : TEXT_BG;
            l0[col] = c;
            l1[col] = c;
        }
    }
}

static void fb_scroll(void)
{
    if (!fb_kva_ptr)
        return;
    /* Scroll up by 16 pixels (one text row) in BOTH halves. */
    uint32 stride = fb_width;
    uint32 row_pix = stride * 16;
    uint32 visible = stride * fb_height;
    for (int half = 0; half < 2; half++) {
        uint32 *base = fb_kva_ptr + half * FB_BACK_OFFSET;
        for (uint32 i = 0; i < visible - row_pix; i++)
            base[i] = base[i + row_pix];
        for (uint32 i = visible - row_pix; i < visible; i++)
            base[i] = TEXT_BG;
    }
}

void fb_putc(int c)
{
    if (!fb_present || !fb_kva_ptr)
        return;

    if (c == '\f') {
        fb_text_clear();
        return;
    }
    if (c == '\r') {
        text_col = 0;
        return;
    }
    if (c == '\n') {
        text_col = 0;
        text_row++;
    } else if (c == '\b') {
        if (text_col > 0) {
            text_col--;
            fb_draw_glyph(text_col, text_row, ' ');
        }
    } else if (c >= 0x20 && c < 0x7F) {
        fb_draw_glyph(text_col, text_row, (unsigned char)c);
        text_col++;
        if (text_col >= text_cols) {
            text_col = 0;
            text_row++;
        }
    }

    if (text_row >= text_rows) {
        fb_scroll();
        text_row = text_rows - 1;
    }
}

/* Map the LFB into the kernel half of kpgdir at FB_KVA, then clear
   the visible area. Called from kernel_main after fb_init_from_mbi. */
void fb_console_init(void)
{
    if (!fb_present)
        return;

    pde_t *kpg = get_kpgdir();
    if (!kpg)
        return;

    /* Map fb_bytes_total bytes of LFB into the kernel half. The kernel
       half is shared by all proc pgdirs (setupkvm copies entries 768+),
       so this mapping is visible everywhere. PCD is set so writes go
       straight to the device — without it, dirty cache lines from
       overlapping sprite draws sit in L1/L2 and the host display thread
       reads stale physical memory, causing flicker on moving content. */
    for (uint32 off = 0; off < fb_bytes_total; off += 4096) {
        if (mappages(kpg, FB_KVA + off, 4096, fb_phys + off, PTE_W | PTE_PCD) < 0) {
            printf("bga_console_init: mappages failed at 0x%x\n", FB_KVA + off);
            return;
        }
    }
    fb_kva_ptr = (uint32 *)FB_KVA;
    text_cols  = fb_width  / 8;
    text_rows  = fb_height / 16;
    text_col   = text_row = 0;

    fb_text_clear();
    printf("bga_console: %ux%u text cells, kva=0x%x\n",
           text_cols, text_rows, FB_KVA);
}
