/*
 * vga_mode13.c - VGA Mode 13h (320x200, 256 colours, linear).
 *
 * Mode 13h is the classic DOS BIOS mode for 256-colour graphics.
 * Chain-4 addressing routes consecutive byte addresses to
 * consecutive pixels, so the CPU sees a flat 64,000-byte buffer
 * at physical 0xA0000 and `fb[y*320+x] = c;` Just Works.
 *
 * The whole module is direct outb writes to the standard VGA port
 * range 0x3C0..0x3DA. No BIOS calls, no chip-specific code, no
 * MMIO. Works on every PC-compat VGA card from 1988 onwards.
 *
 * Sequence overview for vga_enter_mode13():
 *   1.  Write Misc Output (port 0x3C2) to select the 25.175 MHz dot
 *       clock and 400-line vertical timing polarity.
 *   2.  Reset the Sequencer (SR0) so the CRTC sees a stable clock
 *       while we reprogram its registers.
 *   3.  Program the Sequencer (chain-4 ON, 8-dot character clock).
 *   4.  Take the Sequencer out of reset.
 *   5.  Unlock the CRTC (clear bit 7 of CR11).
 *   6.  Write the CRTC table for 320x200 (640-dot horizontal timing
 *       with double-pixel, 400-line vertical timing with double-scan
 *       to halve to 200 visible lines, dword addressing).
 *   7.  Program the Graphics Controller for 256-colour shift mode.
 *   8.  Program the Attribute Controller for 256-colour palette
 *       passthrough and 8-bit colour width.
 *   9.  Re-enable video output.
 *
 * vga_exit_mode13_to_text3() restores the BIOS text mode 3 register
 * state, palette and font from the snapshot taken at boot by
 * vga_save_text_state().
 */

#include "types.h"
#include "x86.h"
#include "string.h"
#include "vga_mode13.h"

/* ---------- VGA port constants ---------- */

#define VGA_MISC_WRITE   0x3C2
#define VGA_SEQ_INDEX    0x3C4
#define VGA_SEQ_DATA     0x3C5
#define VGA_DAC_INDEX_W  0x3C8
#define VGA_DAC_DATA     0x3C9
#define VGA_GC_INDEX     0x3CE
#define VGA_GC_DATA      0x3CF
#define VGA_CRTC_INDEX   0x3D4
#define VGA_CRTC_DATA    0x3D5
#define VGA_INPUT_STAT_1 0x3DA           /* read: bit 3 = vretrace,
                                            also resets AC flip-flop */
#define VGA_AC_INDEX_W   0x3C0
#define VGA_AC_DATA_R    0x3C1

/* ---------- Mode 13h register tables ----------
 *
 * These are exactly the values BIOS int 10h AX=0x13 programs. The
 * key bits that distinguish 13h from text mode 3:
 *
 *   - Sequencer SR4 = 0x0E:    chain-4 enabled, ext mem ON, no odd/even
 *   - CRTC CR09     = 0x41:    max scan line, double-scan bit set
 *   - CRTC CR14     = 0x40:    underline location, dword mode bit set
 *   - CRTC CR17     = 0xA3:    mode control, byte addressing OFF
 *                              (CR14 dword mode takes precedence)
 *   - GC GC05       = 0x40:    256-colour shift mode
 *   - GC GC06       = 0x05:    graphics ON, memory map 0xA0000-0xAFFFF
 *
 * The combination of chain-4 (SR4) and dword addressing (CR14) is
 * what makes Mode 13h "linear": consecutive CPU byte addresses get
 * routed to consecutive pixels, four pixels per CRTC tick.
 */

static const uint8 mode13_seq[][2] = {
    { 0x01, 0x01 },    /* Clocking Mode: 8-dot character clock      */
    { 0x02, 0x0F },    /* Map Mask: enable all 4 planes             */
    { 0x03, 0x00 },    /* Character Map Select                      */
    { 0x04, 0x0E },    /* Memory Mode: chain-4 ON, ext mem ON       */
};

static const uint8 mode13_crtc[][2] = {
    { 0x00, 0x5F },    /* Horizontal Total                          */
    { 0x01, 0x4F },    /* Horizontal Display End                    */
    { 0x02, 0x50 },    /* Horizontal Blank Start                    */
    { 0x03, 0x82 },    /* Horizontal Blank End                      */
    { 0x04, 0x54 },    /* Horizontal Sync Start                     */
    { 0x05, 0x80 },    /* Horizontal Sync End                       */
    { 0x06, 0xBF },    /* Vertical Total (400-line timing)          */
    { 0x07, 0x1F },    /* Overflow                                  */
    { 0x08, 0x00 },    /* Preset Row Scan                           */
    { 0x09, 0x41 },    /* Maximum Scan Line: double-scan ON; the
                          400-line vertical timing scans each
                          source line twice, giving 200 visible
                          lines from a 400-line dot clock           */
    { 0x0A, 0x00 },    /* Cursor Start                              */
    { 0x0B, 0x00 },    /* Cursor End                                */
    { 0x0C, 0x00 },    /* Start Address High                        */
    { 0x0D, 0x00 },    /* Start Address Low                         */
    { 0x0E, 0x00 },    /* Cursor Location High                      */
    { 0x0F, 0x00 },    /* Cursor Location Low                       */
    { 0x10, 0x9C },    /* Vertical Sync Start                       */
    { 0x11, 0x8E },    /* Vertical Sync End (CR11 bit 7 unlocked)   */
    { 0x12, 0x8F },    /* Vertical Display End: 200 visible lines   */
    { 0x13, 0x28 },    /* Offset (40 dword units = 320 pixels/line) */
    { 0x14, 0x40 },    /* Underline Location: dword addressing ON   */
    { 0x15, 0x96 },    /* Vertical Blank Start                      */
    { 0x16, 0xB9 },    /* Vertical Blank End                        */
    { 0x17, 0xA3 },    /* Mode Control                              */
};

static const uint8 mode13_gc[][2] = {
    { 0x00, 0x00 },    /* Set/Reset                                 */
    { 0x01, 0x00 },    /* Enable Set/Reset                          */
    { 0x02, 0x00 },    /* Color Compare                             */
    { 0x03, 0x00 },    /* Data Rotate                               */
    { 0x04, 0x00 },    /* Read Map Select                           */
    { 0x05, 0x40 },    /* Mode: 256-colour shift mode               */
    { 0x06, 0x05 },    /* Misc: graphics ON, chain odd/even OFF,
                          memory map = 0xA0000..0xAFFFF (64 KiB)    */
    { 0x07, 0x0F },    /* Color Don't Care                          */
    { 0x08, 0xFF },    /* Bit Mask                                  */
};

static const uint8 mode13_ac[][2] = {
    { 0x00, 0x00 }, { 0x01, 0x01 }, { 0x02, 0x02 }, { 0x03, 0x03 },
    { 0x04, 0x04 }, { 0x05, 0x05 }, { 0x06, 0x06 }, { 0x07, 0x07 },
    { 0x08, 0x08 }, { 0x09, 0x09 }, { 0x0A, 0x0A }, { 0x0B, 0x0B },
    { 0x0C, 0x0C }, { 0x0D, 0x0D }, { 0x0E, 0x0E }, { 0x0F, 0x0F },
    { 0x10, 0x41 },    /* Mode Control: graphics ON, blink OFF      */
    { 0x11, 0x00 },    /* Overscan colour                           */
    { 0x12, 0x0F },    /* Colour Plane Enable                       */
    { 0x13, 0x00 },    /* Horizontal Pixel Panning                  */
    { 0x14, 0x00 },    /* Color Select                              */
};

/* ---------- Saved BIOS text-mode-3 state ----------
 *
 * Captured once at boot by vga_save_text_state() while the card is
 * still in the BIOS-initialised text mode 3. We restore from this
 * snapshot in vga_exit_mode13_to_text3() so the card returns to
 * exactly the state the BIOS POST left it in, without us having to
 * hand-code mode-3 register values.
 *
 * The font (4 KiB) lives in plane 2 of VGA memory at offset 0..4095.
 * Mode 13h overwrites it with pixel data (chain-4 fans byte writes
 * across all four planes), so we have to snapshot and restore it
 * explicitly.
 */
#define VGA_NUM_SEQ_REGS  5
#define VGA_NUM_CRTC_REGS 25
#define VGA_NUM_GC_REGS   9
#define VGA_NUM_AC_REGS   21
#define VGA_FONT_BYTES    4096
#define VGA_DAC_ENTRIES   256

static struct {
    int   saved;
    uint8 misc;
    uint8 seq[VGA_NUM_SEQ_REGS];
    uint8 crtc[VGA_NUM_CRTC_REGS];
    uint8 gc[VGA_NUM_GC_REGS];
    uint8 ac[VGA_NUM_AC_REGS];
    uint8 dac[VGA_DAC_ENTRIES * 3];
    uint8 font[VGA_FONT_BYTES];
} vga_text_state;

/* Snapshot of the visible text buffer at vga_enter_mode13 time, so
 * we can restore the kernel console contents on exit. The 80x25
 * visible region is 4000 bytes; we round up to one page. */
#define VGA_TEXT_BUF_BYTES  4096
static uint8 vga_text_buf_save[VGA_TEXT_BUF_BYTES];

/* ---------- helpers ---------- */

/* Write a (index, value) table to a standard VGA index/data port
 * pair (Sequencer, CRTC, or Graphics Controller). The Attribute
 * Controller is awkwarder and has its own helper below. */
static void indexed_write_table(uint16 index_port, uint16 data_port,
                                const uint8 t[][2], int n)
{
    for (int i = 0; i < n; i++) {
        outb(index_port, t[i][0]);
        outb(data_port,  t[i][1]);
    }
}

/* Read indexed registers `start..start+n-1` into `dst[0..n-1]`. */
static void indexed_read_range(uint16 index_port, uint16 data_port,
                               int start, uint8 *dst, int n)
{
    for (int i = 0; i < n; i++) {
        outb(index_port, (uint8)(start + i));
        dst[i] = inb(data_port);
    }
}

/* Write indexed registers `start..start+n-1` from `src[0..n-1]`. */
static void indexed_write_range(uint16 index_port, uint16 data_port,
                                int start, const uint8 *src, int n)
{
    for (int i = 0; i < n; i++) {
        outb(index_port, (uint8)(start + i));
        outb(data_port,  src[i]);
    }
}

/* The Attribute Controller's index and data registers share port
 * 0x3C0; an internal flip-flop alternates between them. We reset
 * the flip-flop to "index" by reading port 0x3DA, then write index
 * then data alternately. To re-enable video output at the end, we
 * write 0x20 to the index port -- that sets the "Palette Address
 * Source" bit which routes the AC palette back to the DAC. */
static void ac_write_table(const uint8 t[][2], int n)
{
    for (int i = 0; i < n; i++) {
        (void)inb(VGA_INPUT_STAT_1);
        outb(VGA_AC_INDEX_W, t[i][0]);
        outb(VGA_AC_INDEX_W, t[i][1]);
    }
    (void)inb(VGA_INPUT_STAT_1);
    outb(VGA_AC_INDEX_W, 0x20);
}

/* Open the plane-2 window at 0xA0000 so the CPU can read or write
 * the BIOS font. Returns the previous SR4/GC4/GC5/GC6 values via
 * out-pointers; pass them back to vga_close_plane2_window() to
 * restore the previous Sequencer/Graphics Controller state. */
static void vga_open_plane2_window(uint8 *saved_sr4, uint8 *saved_gc4,
                                   uint8 *saved_gc5, uint8 *saved_gc6)
{
    outb(VGA_SEQ_INDEX, 0x04); *saved_sr4 = inb(VGA_SEQ_DATA);
    outb(VGA_GC_INDEX,  0x04); *saved_gc4 = inb(VGA_GC_DATA);
    outb(VGA_GC_INDEX,  0x05); *saved_gc5 = inb(VGA_GC_DATA);
    outb(VGA_GC_INDEX,  0x06); *saved_gc6 = inb(VGA_GC_DATA);

    outb(VGA_SEQ_INDEX, 0x04); outb(VGA_SEQ_DATA, 0x06);  /* ext mem, no chain */
    outb(VGA_GC_INDEX,  0x04); outb(VGA_GC_DATA,  0x02);  /* read plane 2 */
    outb(VGA_GC_INDEX,  0x05); outb(VGA_GC_DATA,  0x00);  /* read mode 0  */
    outb(VGA_GC_INDEX,  0x06); outb(VGA_GC_DATA,  0x05);  /* 0xA0000 64K  */
}

static void vga_close_plane2_window(uint8 saved_sr4, uint8 saved_gc4,
                                    uint8 saved_gc5, uint8 saved_gc6)
{
    outb(VGA_SEQ_INDEX, 0x04); outb(VGA_SEQ_DATA, saved_sr4);
    outb(VGA_GC_INDEX,  0x04); outb(VGA_GC_DATA,  saved_gc4);
    outb(VGA_GC_INDEX,  0x05); outb(VGA_GC_DATA,  saved_gc5);
    outb(VGA_GC_INDEX,  0x06); outb(VGA_GC_DATA,  saved_gc6);
}

/* ---------- public API ---------- */

void vga_enter_mode13(void)
{
    /* Mode 13h chain-4 routes byte writes across all four planes,
       so writing pixel data starting at offset 0 will trash the
       text buffer (which lives in plane 0/1 at offset 0). Snapshot
       the visible text region first; the restore path memcpys it
       back. */
    memcpy(vga_text_buf_save, (void *)0xC00B8000u, VGA_TEXT_BUF_BYTES);

    /* Misc Output: 25.175 MHz dot clock, 400-line vertical sync
       polarity, RAM enable. */
    outb(VGA_MISC_WRITE, 0x63);

    /* Hold the Sequencer in reset while we reprogram the CRTC, so
       the CRTC sees a stable input clock during the transition. */
    outb(VGA_SEQ_INDEX, 0x00);
    outb(VGA_SEQ_DATA,  0x01);

    indexed_write_table(VGA_SEQ_INDEX, VGA_SEQ_DATA,
                        mode13_seq,
                        sizeof(mode13_seq) / sizeof(mode13_seq[0]));

    outb(VGA_SEQ_INDEX, 0x00);
    outb(VGA_SEQ_DATA,  0x03);          /* take Sequencer out of reset */

    /* Unlock the CRTC: clear bit 7 of CR11. */
    outb(VGA_CRTC_INDEX, 0x11);
    uint8 cr11 = inb(VGA_CRTC_DATA);
    outb(VGA_CRTC_DATA,  cr11 & 0x7F);

    indexed_write_table(VGA_CRTC_INDEX, VGA_CRTC_DATA,
                        mode13_crtc,
                        sizeof(mode13_crtc) / sizeof(mode13_crtc[0]));

    indexed_write_table(VGA_GC_INDEX, VGA_GC_DATA,
                        mode13_gc,
                        sizeof(mode13_gc) / sizeof(mode13_gc[0]));

    ac_write_table(mode13_ac,
                   sizeof(mode13_ac) / sizeof(mode13_ac[0]));
}

/* Read every BIOS-programmed register, the DAC palette, and the
 * plane-2 font into vga_text_state. Called once at boot, while the
 * card is still in the text mode the BIOS POST left it in. */
void vga_save_text_state(void)
{
    vga_text_state.misc = inb(0x3CC);

    indexed_read_range(VGA_SEQ_INDEX, VGA_SEQ_DATA,
                       0, vga_text_state.seq,  VGA_NUM_SEQ_REGS);
    indexed_read_range(VGA_CRTC_INDEX, VGA_CRTC_DATA,
                       0, vga_text_state.crtc, VGA_NUM_CRTC_REGS);
    indexed_read_range(VGA_GC_INDEX, VGA_GC_DATA,
                       0, vga_text_state.gc,   VGA_NUM_GC_REGS);

    /* AC has its own protocol -- flip-flop reset per access, and
       bit 5 of the index byte must stay set during reads to keep
       video output on. Can't share with indexed_read_range. */
    for (int i = 0; i < VGA_NUM_AC_REGS; i++) {
        (void)inb(VGA_INPUT_STAT_1);
        outb(VGA_AC_INDEX_W, (uint8)(i | 0x20));
        vga_text_state.ac[i] = inb(VGA_AC_DATA_R);
    }
    (void)inb(VGA_INPUT_STAT_1);
    outb(VGA_AC_INDEX_W, 0x20);

    outb(0x3C7, 0);
    for (int i = 0; i < VGA_DAC_ENTRIES * 3; i++)
        vga_text_state.dac[i] = inb(VGA_DAC_DATA);

    {
        uint8 sr4, gc4, gc5, gc6;
        vga_open_plane2_window(&sr4, &gc4, &gc5, &gc6);
        memcpy(vga_text_state.font, (void *)0xC00A0000u, VGA_FONT_BYTES);
        vga_close_plane2_window(sr4, gc4, gc5, gc6);
    }

    vga_text_state.saved = 1;
}

void vga_exit_mode13_to_text3(void)
{
    if (!vga_text_state.saved)
        return;

    /* Hold the Sequencer in reset while we restore everything. */
    outb(VGA_SEQ_INDEX, 0x00);
    outb(VGA_SEQ_DATA,  0x01);

    /* Restore the font into plane 2. The map mask, plane-2 window,
       and write mode get perturbed; everything is fixed up by the
       full-register restore below. */
    outb(VGA_SEQ_INDEX, 0x02); outb(VGA_SEQ_DATA, 0x04);  /* map mask: plane 2 */
    outb(VGA_SEQ_INDEX, 0x04); outb(VGA_SEQ_DATA, 0x06);  /* ext mem, no chain */
    outb(VGA_GC_INDEX,  0x05); outb(VGA_GC_DATA,  0x00);  /* write mode 0     */
    outb(VGA_GC_INDEX,  0x06); outb(VGA_GC_DATA,  0x05);  /* 0xA0000 64K      */
    memcpy((void *)0xC00A0000u, vga_text_state.font, VGA_FONT_BYTES);

    outb(VGA_MISC_WRITE, vga_text_state.misc);

    /* Restore SR1..SR(N-1), then SR0 (= take out of reset). */
    indexed_write_range(VGA_SEQ_INDEX, VGA_SEQ_DATA,
                        1, vga_text_state.seq + 1, VGA_NUM_SEQ_REGS - 1);
    outb(VGA_SEQ_INDEX, 0x00);
    outb(VGA_SEQ_DATA,  0x03);

    outb(VGA_CRTC_INDEX, 0x11);
    outb(VGA_CRTC_DATA,  vga_text_state.crtc[0x11] & 0x7F);
    indexed_write_range(VGA_CRTC_INDEX, VGA_CRTC_DATA,
                        0, vga_text_state.crtc, VGA_NUM_CRTC_REGS);

    indexed_write_range(VGA_GC_INDEX, VGA_GC_DATA,
                        0, vga_text_state.gc, VGA_NUM_GC_REGS);

    for (int i = 0; i < VGA_NUM_AC_REGS; i++) {
        (void)inb(VGA_INPUT_STAT_1);
        outb(VGA_AC_INDEX_W, (uint8)i);
        outb(VGA_AC_INDEX_W, vga_text_state.ac[i]);
    }
    (void)inb(VGA_INPUT_STAT_1);
    outb(VGA_AC_INDEX_W, 0x20);

    outb(VGA_DAC_INDEX_W, 0);
    for (int i = 0; i < VGA_DAC_ENTRIES * 3; i++)
        outb(VGA_DAC_DATA, vga_text_state.dac[i]);

    /* Restore the visible text buffer from the snapshot. */
    memcpy((void *)0xC00B8000u, vga_text_buf_save, VGA_TEXT_BUF_BYTES);

    /* Clear the screen so the next console output starts fresh.
       This also resyncs vga_text.c's internal cursor position. */
    extern void vga_text_clear(void);
    vga_text_clear();
}

void vga_palette_setup_332(void)
{
    /* 3-3-2 RGB: byte index Rrrgggbb expands to (R = high 3 bits,
       G = middle 3 bits, B = low 2 bits). The DAC channels are
       6-bit so we scale up:
         3-bit -> 6-bit: 0,9,18,27,36,45,54,63   (= i*9)
         2-bit -> 6-bit: 0,21,42,63              (= i*21)        */
    outb(VGA_DAC_INDEX_W, 0);
    for (int i = 0; i < 256; i++) {
        uint8 r3 = (uint8)((i >> 5) & 0x7);
        uint8 g3 = (uint8)((i >> 2) & 0x7);
        uint8 b2 = (uint8)( i       & 0x3);
        outb(VGA_DAC_DATA, (uint8)((r3 * 63) / 7));
        outb(VGA_DAC_DATA, (uint8)((g3 * 63) / 7));
        outb(VGA_DAC_DATA, (uint8)((b2 * 63) / 3));
    }
}

void vga_palette_load_rgb(const uint8 *rgb)
{
    /* DOS-era palette format: 8-bit channels. The DAC is 6-bit, so
       we right-shift by 2. Doom's PLAYPAL is the same convention. */
    outb(VGA_DAC_INDEX_W, 0);
    for (int i = 0; i < 256 * 3; i++)
        outb(VGA_DAC_DATA, (uint8)(rgb[i] >> 2));
}
