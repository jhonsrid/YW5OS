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

/*
 * Two framebuffer modes are supported at runtime:
 *
 *   FB_MODE_BGA  — QEMU multiboot path. BGA's virtual-height trick
 *                  gives us two screen-sized buffers in the LFB
 *                  itself, so double-buffering is hardware
 *                  page-flipping (reprogram Y_OFFSET). User-mapped
 *                  region IS the LFB. PCD-cached to the device.
 *
 *   FB_MODE_VBE  — disk-image / 86Box path. The VBE-set LFB is
 *                  a single hardware buffer; we emulate double-
 *                  buffering in software by allocating a two-screen
 *                  shadow buffer out of regular RAM (cached, fast to
 *                  draw into) and memcpy'ing the active half into
 *                  the LFB on every fb_flip(). The user sees exactly
 *                  the same API as FB_MODE_BGA.
 */
enum fb_mode {
    FB_MODE_NONE = 0,
    FB_MODE_BGA,
    FB_MODE_VBE,
};

static enum fb_mode fb_mode;
static int      fb_present;
static uint32   fb_phys;
static uint32   fb_pitch;
static uint32   fb_width;
static uint32   fb_height;
static uint32   fb_bpp;
static uint32   fb_bytes;        /* one screen (visible region)        */
static uint32   fb_bytes_total;  /* total user-mappable region         */
static int      fb_back;         /* current back-buffer index (0 or 1) */

/* FB_MODE_VBE shadow buffer. Array of per-page kernel VAs returned by
   kalloc(), covering fb_bytes_total bytes. Pages may be physically
   non-contiguous — fine, we map them one-by-one into user space. */
#define FB_SHADOW_MAX_PAGES 1024      /* up to 4 MiB of shadow = 1024x1024x32 x2 */
static void    *fb_shadow[FB_SHADOW_MAX_PAGES];
static uint32   fb_shadow_npages;

/* Kernel-side LFB mapping — filled in by fb_console_init, used by
   both the text console (both modes) and fb_flip's shadow→LFB copy
   (VBE mode). Declared here so fb_flip/fb_map_to_user can reference
   it before the text-console block below. */
static uint32 *fb_kva_ptr;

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

int fb_init_from_bootinfo(struct boot_info *bi)
{
    fb_present = 0;
    fb_mode    = FB_MODE_NONE;

    /*
     * Path A: the loader (e.g. stage2 on the disk-image / 86Box path)
     * already mode-set the framebuffer via VBE int 10h and handed us
     * the LFB phys + dimensions in boot_info. We allocate a two-
     * screen shadow buffer out of kernel RAM and will memcpy the
     * user's "back half" into the LFB on every fb_flip().
     */
    if (bi && bi->fb_phys != 0) {
        fb_phys   = bi->fb_phys;
        fb_width  = bi->fb_width;
        fb_height = bi->fb_height;
        fb_bpp    = bi->fb_bpp;
        fb_pitch  = bi->fb_pitch;
        fb_bytes  = fb_pitch * fb_height;

        /* Allocate the shadow buffer — two screens, page-by-page.
           Writes to it are cached/fast; the LFB is only touched in
           fb_flip(). We require pitch*height to be a multiple of 4096
           so each half is page-aligned in the user mapping — the
           current 640x480x32 target gives pitch=2560, bytes=1228800,
           exactly 300 pages per half, so this holds trivially. */
        if ((fb_bytes % 4096) != 0) {
            printf("bga: VBE fb_bytes=%u not page-aligned, refusing\n",
                   fb_bytes);
            return -1;
        }
        fb_bytes_total   = fb_bytes * 2;
        fb_shadow_npages = fb_bytes_total / 4096;
        if (fb_shadow_npages > FB_SHADOW_MAX_PAGES) {
            printf("bga: VBE shadow needs %u pages > cap %u\n",
                   fb_shadow_npages, FB_SHADOW_MAX_PAGES);
            return -1;
        }
        for (uint32 i = 0; i < fb_shadow_npages; i++) {
            void *p = kalloc();
            if (!p) {
                printf("bga: VBE shadow alloc failed at page %u\n", i);
                /* Free what we already grabbed, to be tidy. */
                while (i-- > 0) kfree(fb_shadow[i]);
                fb_shadow_npages = 0;
                return -1;
            }
            memset(p, 0, 4096);
            fb_shadow[i] = p;
        }

        fb_back    = 0;
        fb_present = 1;
        fb_mode    = FB_MODE_VBE;
        printf("bga: VBE fb %ux%u %u bpp pitch=%u @ pa=0x%x, shadow %u pages (%u KiB)\n",
               fb_width, fb_height, fb_bpp, fb_pitch, fb_phys,
               fb_shadow_npages, (fb_shadow_npages * 4096) / 1024);
        return 0;
    }

    /*
     * Path B (legacy / QEMU multiboot path): no loader-supplied fb,
     * probe the Bochs Graphics Adapter ourselves and program it.
     */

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
    fb_mode        = FB_MODE_BGA;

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
 * fb_flip - advance to the next buffer.
 *
 * BGA path: reprogram Y_OFFSET. Hardware page flip, no copying. The
 *           half that was being scanned out becomes the new back.
 *
 * VBE path: memcpy the shadow half the user just finished drawing
 *           into the LFB. The LFB is uncached (PCD) so every store
 *           hits device memory immediately. After the copy, flip the
 *           back index so the next frame's user draw lands in the
 *           other shadow half.
 *
 * Convention (shared with fb_init): fb_back == 0 on entry means the
 * user has just drawn into shadow[0] (the first half of the mapped
 * region, matching bounce.c's `fb0`). We copy that half, then toggle.
 */
void fb_flip(void)
{
    if (!fb_present)
        return;

    if (fb_mode == FB_MODE_BGA) {
        fb_back ^= 1;
        bga_write(9 /* Y_OFFSET */, fb_back ? 0 : fb_height);
        return;
    }

    if (fb_mode == FB_MODE_VBE && fb_kva_ptr) {
        /* Shadow layout:
             fb_shadow[0..pages_per_half)            = shadow[0] (fb0)
             fb_shadow[pages_per_half..2*pph)        = shadow[1] (fb1)
           memcpy the pages for the "just-drawn" half into the LFB. */
        uint32 pph       = fb_shadow_npages / 2;
        uint32 src_start = (fb_back == 0) ? 0 : pph;
        uint8 *dst       = (uint8 *)fb_kva_ptr;
        for (uint32 i = 0; i < pph; i++)
            memmove(dst + i * 4096, fb_shadow[src_start + i], 4096);
        fb_back ^= 1;
        return;
    }
}

/*
 * fb_map_to_user - install the user's framebuffer mapping in pgdir.
 *
 * BGA path: maps fb_bytes_total bytes of the LFB (physically
 *           contiguous) into pgdir at `user_va`, PCD-cached. The user
 *           sees two screen halves directly in device memory; user
 *           draws there and the fb_flip syscall is a no-copy Y_OFFSET
 *           reprogram.
 *
 * VBE path: maps the two-screen shadow buffer (RAM, possibly non-
 *           contiguous) into pgdir at `user_va`, regular cached
 *           memory so draws are fast. fb_flip does the RAM->LFB copy.
 *
 * Returns 0 on success, -1 on failure.
 */
int fb_map_to_user(pde_t *pgdir, uint32 user_va)
{
    if (!fb_present)
        return -1;

    if (fb_mode == FB_MODE_BGA) {
        for (uint32 off = 0; off < fb_bytes_total; off += 4096) {
            if (mappages(pgdir, user_va + off, 4096,
                         fb_phys + off,
                         PTE_W | PTE_U | PTE_PCD) < 0)
                return -1;
        }
        return 0;
    }

    if (fb_mode == FB_MODE_VBE) {
        for (uint32 i = 0; i < fb_shadow_npages; i++) {
            uint32 pa = V2P((uint32)fb_shadow[i]);
            if (mappages(pgdir, user_va + i * 4096, 4096,
                         pa, PTE_W | PTE_U) < 0)
                return -1;
        }
        return 0;
    }

    return -1;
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

/* fb_kva_ptr is declared near the top of the file so fb_flip and
   fb_map_to_user can use it. fb_console_init assigns it below. */

/*
 * Text console layout:
 *
 *   - BGA mode: there are TWO buffers in the LFB (virt height 960).
 *     We write glyphs into both halves so the console stays visible
 *     regardless of which half the graphics-mode page-flipper is
 *     currently showing. "Second half" lives at byte offset
 *     fb_bytes == fb_pitch * fb_height.
 *
 *   - VBE mode: there is ONE hardware buffer, and the (separate)
 *     shadow buffer never shows kernel text — the graphics programs
 *     will overwrite the whole screen anyway. So we only write to
 *     the first half. FB_BACK_BYTE_OFFSET is 0 in this case.
 *
 * Everything is now indexed via `fb_pitch` (bytes per scanline) so
 * that VBE modes with padded scanlines (pitch != width*4) render
 * correctly. `pix_row(y)` returns a uint32* pointing at the start of
 * scanline `y` in the first half.
 */
static inline uint32 fb_back_byte_offset(void)
{
    return (fb_mode == FB_MODE_BGA) ? fb_bytes : 0;
}

static inline uint32 *fb_pix_row(uint32 half_byte_off, uint32 y)
{
    return (uint32 *)((uint8 *)fb_kva_ptr + half_byte_off + y * fb_pitch);
}

static void fb_text_clear(void)
{
    if (!fb_kva_ptr)
        return;
    uint32 back_off = fb_back_byte_offset();
    for (uint32 y = 0; y < fb_height; y++) {
        uint32 *row0 = fb_pix_row(0,        y);
        uint32 *row1 = back_off ? fb_pix_row(back_off, y) : 0;
        for (uint32 x = 0; x < fb_width; x++) {
            row0[x] = TEXT_BG;
            if (row1) row1[x] = TEXT_BG;
        }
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
    uint32 back_off = fb_back_byte_offset();
    for (int row = 0; row < 16; row++) {
        unsigned char bits = g[row];
        uint32 *l0 = fb_pix_row(0, py + row) + px;
        uint32 *l1 = back_off ? fb_pix_row(back_off, py + row) + px : 0;
        for (int col = 0; col < 8; col++) {
            uint32 c = (bits & (0x80 >> col)) ? TEXT_FG : TEXT_BG;
            l0[col] = c;
            if (l1) l1[col] = c;
        }
    }
}

static void fb_scroll(void)
{
    if (!fb_kva_ptr)
        return;
    /* Scroll up by 16 scanlines (one text row) in every live half.
       We move scanline [16..fb_height) to [0..fb_height-16), then
       blank the last 16 scanlines. Using fb_pitch everywhere keeps
       us correct on VBE cards that pad scanlines. */
    uint32 back_off = fb_back_byte_offset();
    for (int half = 0; half < (back_off ? 2 : 1); half++) {
        uint32 base_off = half ? back_off : 0;
        for (uint32 y = 0; y + 16 < fb_height; y++) {
            uint32 *dst = fb_pix_row(base_off, y);
            uint32 *src = fb_pix_row(base_off, y + 16);
            for (uint32 x = 0; x < fb_width; x++)
                dst[x] = src[x];
        }
        for (uint32 y = (fb_height >= 16 ? fb_height - 16 : 0); y < fb_height; y++) {
            uint32 *dst = fb_pix_row(base_off, y);
            for (uint32 x = 0; x < fb_width; x++)
                dst[x] = TEXT_BG;
        }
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

    /* Map the LFB into the kernel half. The kernel half is shared by
       all proc pgdirs (setupkvm copies entries 768+), so this mapping
       is visible everywhere. PCD is set so writes go straight to the
       device — without it, dirty cache lines from overlapping sprite
       draws sit in L1/L2 and the host display thread reads stale
       physical memory, causing flicker on moving content.

       BGA mode maps both halves (fb_bytes_total = 2*fb_bytes) because
       the text console writes to both, and the BGA user-mapping is
       direct to the LFB. VBE mode only maps the single hardware
       screen — the shadow buffer is the user-visible region and
       doesn't need a kernel mapping beyond the kalloc direct map. */
    uint32 map_bytes = (fb_mode == FB_MODE_BGA) ? fb_bytes_total : fb_bytes;
    for (uint32 off = 0; off < map_bytes; off += 4096) {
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
