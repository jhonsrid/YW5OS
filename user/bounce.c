/*
 * bounce.c - Bouncing ball animation in VGA Mode 13h.
 *
 * Mode 13h is a flat 320x200x256 framebuffer at the user-mapped
 * VGA window. The window lives in the legacy A0000 aperture, so
 * every byte written to it traps into QEMU's emulated VGA path —
 * a full 64 KiB blit is ~16k MMIO callbacks per frame and is the
 * dominant cost of presentation.
 *
 * To minimise that, we draw into a RAM back buffer each frame and
 * only copy the *dirty* tiles back→LFB via the reusable tile
 * tracker in dirty.h. The ball footprint is ~32x32, so per-frame
 * LFB traffic drops from 64000 bytes to ~2000.
 *
 * Two virtual buffers (nbuffers=2 in the dirty grid) is the trick
 * that lets us erase last frame's ball ghost without explicitly
 * tracking the previous position: every mark goes into both
 * buffers' bitmaps, and we alternate which one we flush, so each
 * present pushes the union of *this* frame's and *last* frame's
 * marks to the LFB. See dirty.h for the model.
 *
 * Ctrl-C: the kernel default SIGINT handler exits the process,
 * which calls proc_release_fb in the kernel — that drops the
 * card back to BIOS text mode 3, so no special signal handler is
 * needed here.
 */

#include "ulib.h"
#include "dirty.h"

#define W       320
#define H       200
#define FB_SZ   (W * H)
#define TILE    16

/* 3-3-2 RGB packing — same encoding as the kernel DAC palette. */
static unsigned char rgb(int r, int g, int b)
{
    return (unsigned char)(((r & 0xE0))      |
                           ((g & 0xE0) >> 3) |
                           ((b & 0xC0) >> 6));
}

static unsigned char *back;       /* RAM back buffer */
static unsigned char *bgimg;      /* pre-rendered grid background */
static unsigned char *fb;         /* mapped VGA window */
static dirty_grid    dirty;

#define GRID_PITCH 32

/* Build the static grid background once: dark blue field, lighter
 * blue grid lines on a 32-pixel pitch, 2-pixel white border. The
 * gradient from the BGA-era bounce is dropped — 3-3-2 only has
 * 4 blue levels, so a vertical fade looks like coarse banding. */
static void make_bg(unsigned char field, unsigned char grid, unsigned char border)
{
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            unsigned char c = field;
            if ((x % GRID_PITCH) == 0 || (y % GRID_PITCH) == 0)
                c = grid;
            if (y < 2 || y >= H - 2 || x < 2 || x >= W - 2)
                c = border;
            bgimg[y * W + x] = c;
        }
    }
}

static void clear_to_bg(void)
{
    memcpy(back, bgimg, FB_SZ);
}

/* Filled circle, midpoint Bresenham. Per-pixel writes go to the
 * back buffer (cached RAM, fast) — only the per-frame memcpy
 * touches the (uncached) LFB. */
static void fillcircle(int cx, int cy, int r, unsigned char colour)
{
    int x = 0, y = r;
    int d = 1 - r;
    while (x <= y) {
        for (int i = -y; i <= y; i++) {
            int px = cx + i;
            if (px < 0 || px >= W) continue;
            int py1 = cy - x, py2 = cy + x;
            if (py1 >= 0 && py1 < H) back[py1 * W + px] = colour;
            if (py2 >= 0 && py2 < H) back[py2 * W + px] = colour;
        }
        for (int i = -x; i <= x; i++) {
            int px = cx + i;
            if (px < 0 || px >= W) continue;
            int py1 = cy - y, py2 = cy + y;
            if (py1 >= 0 && py1 < H) back[py1 * W + px] = colour;
            if (py2 >= 0 && py2 < H) back[py2 * W + px] = colour;
        }
        if (d < 0) d += 2 * x + 3;
        else       { d += 2 * (x - y) + 5; y--; }
        x++;
    }
}

/* Tile blit callback: copy one tile-aligned rectangle from the
 * RAM back buffer to the LFB, row by row via the fast memcpy.
 * Coords come in tile-aligned but we still clip to the screen
 * because tile_size doesn't divide H exactly (200/16 = 12.5). */
static void blit_tile(void *arg, int x, int y, int w, int h)
{
    (void)arg;
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    for (int row = y; row < y + h; row++)
        memcpy(fb + row * W + x, back + row * W + x, w);
}

static void present(int parity)
{
    /* No vsync: the per-frame blit is ~2 KB of dirty tiles, far
       too small a window to tear visibly on a 32-pixel sprite. */
    dirty_repaint(&dirty, parity, blit_tile, NULL);
}

/* ---- Bounce sound effects ---------------------------------------- *
 *
 * /dev/audio is 44.1 kHz 16-bit signed stereo. We pre-build two short
 * decaying square waves at startup and write them whenever the ball
 * hits something. The kernel ring buffer is large enough that the
 * write returns instantly, so the animation never blocks on audio.
 */
#define SFX_RATE         44100
#define SFX_CH           2
#define SFX_FRAMES_FLOOR ((SFX_RATE *  70) / 1000)
#define SFX_FRAMES_WALL  ((SFX_RATE *  35) / 1000)

static short sfx_floor[SFX_FRAMES_FLOOR * SFX_CH];
static short sfx_wall [SFX_FRAMES_WALL  * SFX_CH];
static int   audio_fd = -1;

/* Square wave whose amplitude ramps linearly from peak to 0. */
static void buildsfx(short *buf, int frames, int freq, int peak)
{
    int half_period = SFX_RATE / (2 * freq);
    if (half_period < 1) half_period = 1;
    for (int i = 0; i < frames; i++) {
        int amp = (peak * (frames - i)) / frames;
        short v = ((i / half_period) & 1) ? (short)amp : (short)-amp;
        buf[i * SFX_CH]     = v;
        buf[i * SFX_CH + 1] = v;
    }
}

static void playsfx(const short *buf, int frames)
{
    if (audio_fd < 0) return;
    write(audio_fd, (const char *)buf, frames * SFX_CH * (int)sizeof(short));
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    fb = (unsigned char *)fbmap();
    if (fb == (unsigned char *)-1) {
        printf("bounce: fbmap failed\n");
        exit(1);
    }
    back  = malloc(FB_SZ);
    bgimg = malloc(FB_SZ);
    if (!back || !bgimg) {
        printf("bounce: malloc failed\n");
        exit(1);
    }

    /* Two virtual buffers — see file header for the alternation
       trick. Mark everything dirty up front so the first two
       presents push a full frame to the LFB. */
    dirty_init(&dirty, W, H, TILE, 2);
    dirty_mark_all(&dirty);

    /* Build sound effects and open the audio device. Floor thump
       is low and loud; wall tap is higher and quieter. Running
       silently if /dev/audio is unavailable is fine. */
    buildsfx(sfx_floor, SFX_FRAMES_FLOOR, 110, 14000);
    buildsfx(sfx_wall,  SFX_FRAMES_WALL,  330,  3500);
    audio_fd = open("/dev/audio", O_WRONLY);
    if (audio_fd < 0)
        printf("bounce: /dev/audio unavailable, running silently\n");

    unsigned char field  = rgb(0,   16,  64);   /* dark blue field */
    unsigned char grid   = rgb(48,  80,  128);  /* lighter blue    */
    unsigned char fg     = rgb(255, 192, 0);    /* yellow ball     */
    unsigned char rim    = rgb(192, 32,  0);    /* red rim         */
    unsigned char border = rgb(192, 192, 192);  /* light grey edge */

    make_bg(field, grid, border);

    /* Ball physics in 8.8 fixed point. */
    int br      = 21;
    int bx_s    = 160 << 8;
    int by_s    =  60 << 8;
    int dx_s    = (3 << 8);          /* horizontal velocity */
    int dy_s    = 0;
    const int gravity = 40;          /* ~0.16 px/frame^2    */
    int parity  = 0;

    for (;;) {
        clear_to_bg();

        int bx = bx_s >> 8;
        int by = by_s >> 8;

        fillcircle(bx, by, br,     fg);
        fillcircle(bx, by, br - 3, rim);
        fillcircle(bx, by, br - 6, fg);

        /* Mark this frame's ball footprint dirty in BOTH virtual
           buffers, with a 1px margin for safety. The previous
           frame's mark is still pending in the buffer we're about
           to flush, so the present erases the ball ghost too. */
        dirty_mark(&dirty, bx - br - 1, by - br - 1,
                            2 * br + 2, 2 * br + 2);

        present(parity);
        parity ^= 1;

        /* Update physics. */
        dy_s += gravity;
        bx_s += dx_s;
        by_s += dy_s;

        /* Walls (no energy loss). */
        if ((bx_s >> 8) - br <= 2) {
            bx_s = (br + 2) << 8;
            dx_s = -dx_s;
            playsfx(sfx_wall, SFX_FRAMES_WALL);
        } else if ((bx_s >> 8) + br >= W - 2) {
            bx_s = (W - 2 - br) << 8;
            dx_s = -dx_s;
            playsfx(sfx_wall, SFX_FRAMES_WALL);
        }
        int floor_s = (H - 2 - br) << 8;
        if (by_s >= floor_s) {
            by_s = 2 * floor_s - by_s;
            dy_s = -dy_s;
            playsfx(sfx_floor, SFX_FRAMES_FLOOR);
        }
    }
}
