/*
 * fb.c - Framebuffer console driver
 *
 * Allocates a framebuffer via the BCM2835 mailbox, then renders
 * text using an 8x16 bitmap font. Mirrors console output so the
 * display shows the same text as the UART.
 */

#include "types.h"
#include "fb.h"
#include "mailbox.h"
#include "string.h"
#include "printf.h"

/* Font data (zap-vga16.psf) — 256 glyphs x 16 rows x 1 byte per row */
extern const unsigned char font8x16[256][16];

/* Framebuffer state */
static volatile uint32 *fb_addr;   /* Pointer to pixel data */
static uint32 fb_phys_addr;        /* Physical address */
static uint32 fb_pitch;            /* Bytes per row */
static uint32 fb_size_bytes;       /* Total size */
static int fb_cur_row;
static int fb_cur_col;
static int fb_display_half;

/* Colors (ARGB8888) */
#define FG_COLOR    0xFFCCCCCC  /* Light gray */
#define BG_COLOR    0xFF000000  /* Black */

/*
 * Mailbox property tag buffer for framebuffer setup.
 * Must be 16-byte aligned.
 */
static volatile uint32 __attribute__((aligned(16))) mbox_buf[36];

int fb_init(void)
{
    int i = 0;

    /* Build property tag message */
    mbox_buf[i++] = 0;             /* Total size — filled in at end */
    mbox_buf[i++] = 0;             /* Request code */

    /* Set physical display size */
    mbox_buf[i++] = 0x00048003;    /* Tag: Set physical size */
    mbox_buf[i++] = 8;             /* Value buffer size */
    mbox_buf[i++] = 0;             /* Request */
    mbox_buf[i++] = FB_WIDTH;
    mbox_buf[i++] = FB_HEIGHT;

    /* Set virtual display size (2x height for double buffering) */
    mbox_buf[i++] = 0x00048004;    /* Tag: Set virtual size */
    mbox_buf[i++] = 8;
    mbox_buf[i++] = 0;
    mbox_buf[i++] = FB_WIDTH;
    mbox_buf[i++] = FB_HEIGHT * 2;

    /* Set depth */
    mbox_buf[i++] = 0x00048005;    /* Tag: Set depth */
    mbox_buf[i++] = 4;
    mbox_buf[i++] = 0;
    mbox_buf[i++] = FB_DEPTH;

    /* Set pixel order (RGB) */
    mbox_buf[i++] = 0x00048006;    /* Tag: Set pixel order */
    mbox_buf[i++] = 4;
    mbox_buf[i++] = 0;
    mbox_buf[i++] = 0;             /* 0 = BGR, 1 = RGB */

    /* Allocate framebuffer */
    mbox_buf[i++] = 0x00040001;    /* Tag: Allocate buffer */
    mbox_buf[i++] = 8;
    mbox_buf[i++] = 0;
    mbox_buf[i++] = 4096;          /* Alignment */
    mbox_buf[i++] = 0;             /* Size (response) */

    /* Get pitch */
    mbox_buf[i++] = 0x00040008;    /* Tag: Get pitch */
    mbox_buf[i++] = 4;
    mbox_buf[i++] = 0;
    mbox_buf[i++] = 0;             /* Pitch (response) */

    /* End tag */
    mbox_buf[i++] = 0;

    /* Fill in total size */
    mbox_buf[0] = i * 4;

    if (mbox_call(MBOX_CH_PROP, mbox_buf) < 0) {
        printf("fb_init: mailbox call failed\n");
        return -1;
    }

    /* Extract framebuffer address (convert from GPU bus address to ARM physical) */
    /* GPU bus address has 0xC0000000 or 0x40000000 prefix; mask to physical */
    uint32 fb_phys = mbox_buf[23] & 0x3FFFFFFF;
    fb_pitch = mbox_buf[28];

    if (fb_phys == 0) {
        printf("fb_init: framebuffer allocation failed\n");
        return -1;
    }

    fb_phys_addr = fb_phys;
    fb_size_bytes = fb_pitch * FB_HEIGHT;  /* Size of one buffer */
    fb_addr = (volatile uint32 *)fb_phys;  /* Draw to front initially */
    fb_cur_row = 0;
    fb_cur_col = 0;

    /* Clear front buffer to background color */
    uint32 total_pixels = FB_WIDTH * FB_HEIGHT;
    for (uint32 j = 0; j < total_pixels; j++)
        fb_addr[j] = BG_COLOR;

    printf("fb_init: %dx%d framebuffer at %p, pitch=%u (double-buffered)\n",
           FB_WIDTH, FB_HEIGHT, (void *)fb_phys, fb_pitch);

    /* Register as uart_putc mirror so all output goes to framebuffer too */
    extern void (*uart_putc_hook)(int c);
    uart_putc_hook = fb_putc;

    return 0;
}

/* Draw a single character glyph at (row, col) in character coordinates */
static void fb_draw_char(int row, int col, int c)
{
    if (c < 0 || c >= 256) c = '?';
    const unsigned char *glyph = font8x16[c];

    uint32 px = col * FONT_W;
    uint32 py = row * FONT_H;
    uint32 stride = fb_pitch / 4;

    for (int y = 0; y < FONT_H; y++) {
        uint8 bits = glyph[y];
        volatile uint32 *line = fb_addr + (py + y) * stride + px;
        for (int x = 0; x < FONT_W; x++) {
            line[x] = (bits & (0x80 >> x)) ? FG_COLOR : BG_COLOR;
        }
    }
}

/* Clear one character cell */
static void fb_clear_cell(int row, int col)
{
    uint32 px = col * FONT_W;
    uint32 py = row * FONT_H;
    uint32 stride = fb_pitch / 4;

    for (int y = 0; y < FONT_H; y++) {
        volatile uint32 *line = fb_addr + (py + y) * stride + px;
        for (int x = 0; x < FONT_W; x++)
            line[x] = BG_COLOR;
    }
}

/* Scroll the screen up by one text row */
static void fb_scroll(void)
{
    uint32 stride = fb_pitch / 4;
    uint32 row_pixels = FONT_H * stride;

    volatile uint32 *text_start = fb_addr;

    /* Move rows 1..FB_ROWS-1 up to 0..FB_ROWS-2 */
    memmove((void *)text_start,
            (void *)(text_start + row_pixels),
            (FB_ROWS - 1) * FONT_H * fb_pitch);

    /* Clear the last row */
    volatile uint32 *last = text_start + (FB_ROWS - 1) * row_pixels;
    for (uint32 j = 0; j < row_pixels; j++)
        last[j] = BG_COLOR;
}

/* Draw or erase block cursor by inverting the cell */
static void fb_draw_cursor(int row, int col, int show)
{
    if (row < 0 || row >= FB_ROWS || col < 0 || col >= FB_COLS)
        return;
    uint32 px = col * FONT_W;
    uint32 py = row * FONT_H;
    uint32 stride = fb_pitch / 4;
    uint32 color = show ? FG_COLOR : BG_COLOR;

    /* Draw a solid block for cursor, clear for erase */
    for (int y = 0; y < FONT_H; y++) {
        volatile uint32 *line = fb_addr + (py + y) * stride + px;
        for (int x = 0; x < FONT_W; x++)
            line[x] = color;
    }
}

/*
 * fb_putc - Write one character to the framebuffer console.
 */
void fb_putc(int c)
{
    if (fb_addr == NULL)
        return;

    /* Erase cursor at old position */
    fb_draw_cursor(fb_cur_row, fb_cur_col, 0);

    if (c == '\f') {
        /* Form feed: reset display to buffer 0, clear, reset cursor */
        fb_addr = (volatile uint32 *)fb_phys_addr;
        fb_display_half = 0;
        volatile uint32 __attribute__((aligned(16))) mbuf[8];
        mbuf[0] = 32; mbuf[1] = 0;
        mbuf[2] = 0x00048009; mbuf[3] = 8; mbuf[4] = 0;
        mbuf[5] = 0; mbuf[6] = 0; mbuf[7] = 0;
        mbox_call(MBOX_CH_PROP, mbuf);

        uint32 total = FB_WIDTH * FB_HEIGHT;
        for (uint32 j = 0; j < total; j++)
            fb_addr[j] = BG_COLOR;
        fb_cur_row = 0;
        fb_cur_col = 0;
        goto done;
    } else if (c == '\r') {
        goto done;
    } else if (c == '\n') {
        fb_cur_col = 0;
        fb_cur_row++;
    } else if (c == '\b' || c == 0x7F) {
        if (fb_cur_col > 0) {
            fb_cur_col--;
            fb_clear_cell(fb_cur_row, fb_cur_col);
        }
    } else if (c == '\t') {
        fb_cur_col = (fb_cur_col + 8) & ~7;
    } else if (c >= ' ' && c < 256) {
        fb_draw_char(fb_cur_row, fb_cur_col, c);
        fb_cur_col++;
    }

    /* Wrap */
    if (fb_cur_col >= FB_COLS) {
        fb_cur_col = 0;
        fb_cur_row++;
    }

    /* Scroll if needed */
    if (fb_cur_row >= FB_ROWS) {
        fb_scroll();
        fb_cur_row = FB_ROWS - 1;
    }

done:
    /* Draw cursor at new position */
    fb_draw_cursor(fb_cur_row, fb_cur_col, 1);
}

/*
 * fb_flip - Swap displayed buffer.
 *
 * Alternates the GPU virtual Y offset between 0 and FB_HEIGHT.
 * User programs draw to the non-displayed half, then call fbflip().
 * The kernel's fb_addr (for console text) always stays on buffer 0.
 */
void fb_flip(void)
{
    if (fb_addr == NULL) return;

    fb_display_half ^= 1;
    uint32 display_y = fb_display_half ? FB_HEIGHT : 0;

    volatile uint32 __attribute__((aligned(16))) mbuf[8];
    mbuf[0] = 8 * 4;
    mbuf[1] = 0;
    mbuf[2] = 0x00048009;    /* Tag: Set virtual offset */
    mbuf[3] = 8;
    mbuf[4] = 0;
    mbuf[5] = 0;
    mbuf[6] = display_y;
    mbuf[7] = 0;

    mbox_call(MBOX_CH_PROP, mbuf);
}

/* ---- Accessors for syscall layer ---- */

uint32 fb_get_phys_addr(void)
{
    return fb_phys_addr;
}

uint32 fb_get_size(void)
{
    return fb_size_bytes * 2;  /* Both front and back buffers */
}

void fb_get_info(struct fbinfo *info)
{
    info->width = FB_WIDTH;
    info->height = FB_HEIGHT;
    info->pitch = fb_pitch;
    info->bpp = FB_DEPTH;
    info->size = fb_size_bytes * 2;
}
