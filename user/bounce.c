/*
 * bounce.c - Double-buffered bouncing ball animation with FPS counter,
 *            procedurally-generated grid background, and tile-based
 *            dirty-rect tracking (see dirty.h for the reusable bits).
 */

#include "ulib.h"
#include "dirty.h"

typedef unsigned int uint32;

static uint32 *fb;
static uint32 fb_w, fb_h, fb_pitch;
static uint32 *fb0, *fb1;
static int back;

/* Microsecond timer via the kernel PIT-counter latch. */
static uint32 usec(void) { return uptime_us(); }

static void putpixel(int x, int y, uint32 color)
{
    if ((unsigned)x >= fb_w || (unsigned)y >= fb_h) return;
    uint32 *row = (uint32 *)((char *)fb + y * fb_pitch);
    row[x] = color;
}

static void fillrect(int x, int y, int w, int h, uint32 color)
{
    /* Clamp to screen */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)fb_w) w = fb_w - x;
    if (y + h > (int)fb_h) h = fb_h - y;
    if (w <= 0 || h <= 0) return;

    /* Fill row by row using word-fill (much faster than pixel by pixel) */
    for (int j = y; j < y + h; j++) {
        uint32 *row = (uint32 *)((char *)fb + j * fb_pitch) + x;
        for (int i = 0; i < w; i++)
            row[i] = color;
    }
}

static void circle(int cx, int cy, int r, uint32 color)
{
    int x = 0, y = r, d = 3 - 2 * r;
    while (x <= y) {
        for (int i = cx - x; i <= cx + x; i++) { putpixel(i, cy + y, color); putpixel(i, cy - y, color); }
        for (int i = cx - y; i <= cx + y; i++) { putpixel(i, cy + x, color); putpixel(i, cy - x, color); }
        if (d < 0) d += 4 * x + 6;
        else { d += 4 * (x - y) + 10; y--; }
        x++;
    }
}

/* Draw a digit at pixel position (px, py), 5x7 font */
static const uint8 digits[10][7] = {
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
    {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, /* 2 */
    {0x0E,0x11,0x01,0x06,0x01,0x11,0x0E}, /* 3 */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
};

static void drawdigit(int px, int py, int d, uint32 color)
{
    if (d < 0 || d > 9) return;
    for (int y = 0; y < 7; y++)
        for (int x = 0; x < 5; x++)
            if (digits[d][y] & (0x10 >> x))
                fillrect(px + x * 2, py + y * 2, 2, 2, color);
}

static void drawnumber(int px, int py, int n, uint32 color)
{
    char buf[8];
    int len = 0;
    if (n == 0) { buf[len++] = 0; }
    else { while (n > 0) { buf[len++] = n % 10; n /= 10; } }
    for (int i = len - 1; i >= 0; i--)
        drawdigit(px + (len - 1 - i) * 12, py, buf[i], color);
}

#define WHITE   0xFFFFFFFF
#define YELLOW  0xFFFFFF00
#define RED     0xFFFF0000
#define CYAN    0xFF00FFFF
#define BG      0xFF001030

/* ---- Procedural background ----------------------------------------- *
 *
 * Vertical gradient (dark blue → black) overlaid with a 32-pixel grid
 * and the static white border. Built once at startup into bg_buf, then
 * blitted into the LFB on demand by the dirty-tile callback below.
 */

#define BG_TILE 32              /* tile size for both grid and dirty */

static uint32 *bg_buf;          /* fb_w * fb_h packed RGBA            */
static dirty_grid dirty;

static void make_grid_bg(void)
{
    for (uint32 y = 0; y < fb_h; y++) {
        /* Vertical gradient: dark blue at top fading to near-black at bottom. */
        uint32 b = 0x60 - (y * 0x60) / fb_h;
        uint32 g = 0x18 - (y * 0x18) / fb_h;
        uint32 base = 0xFF000000 | (g << 8) | b;
        for (uint32 x = 0; x < fb_w; x++) {
            uint32 c = base;
            /* Lighter grid lines on a 32-pixel pitch. */
            if ((x % BG_TILE) == 0 || (y % BG_TILE) == 0)
                c = 0xFF305080;
            /* Static white border (2 px thick) baked into the bg. */
            if (y < 2 || y >= fb_h - 2 || x < 2 || x >= fb_w - 2)
                c = WHITE;
            bg_buf[y * fb_w + x] = c;
        }
    }
}

/* Blit a tile-aligned rectangle of the background into the back buffer.
   Coordinates are pixel-space; the dirty tracker always passes tile-
   sized rects, but we clip just in case fb_w/fb_h aren't multiples. */
static void blit_bg_tile(void *arg, int x, int y, int w, int h)
{
    uint32 *fb_dst = (uint32 *)arg;
    int dst_stride = fb_pitch / 4;     /* pixels per row in the LFB     */
    int src_stride = (int)fb_w;        /* bg_buf is packed              */

    if (x < 0)             { w += x; x = 0; }
    if (y < 0)             { h += y; y = 0; }
    if (x + w > (int)fb_w)  w = fb_w - x;
    if (y + h > (int)fb_h)  h = fb_h - y;
    if (w <= 0 || h <= 0)   return;

    for (int j = 0; j < h; j++) {
        uint32 *dst_row = &fb_dst[(y + j) * dst_stride + x];
        uint32 *src_row = &bg_buf[(y + j) * src_stride + x];
        for (int i = 0; i < w; i++)
            dst_row[i] = src_row[i];
    }
}

/* --- Sound effects ---
 * /dev/audio is 48kHz 16-bit stereo. We pre-build two short, linearly-decaying
 * square-wave "thock" buffers (one for the floor, one for the walls) and write
 * them on bounce events. Effects are short enough to fit in the kernel's
 * ~200ms ring buffer without blocking the animation. */
#define SFX_RATE       48000
#define SFX_CH         2
#define SFX_MS_FLOOR   70
#define SFX_MS_WALL    35
#define SFX_FRAMES_FLOOR ((SFX_RATE * SFX_MS_FLOOR) / 1000)
#define SFX_FRAMES_WALL  ((SFX_RATE * SFX_MS_WALL) / 1000)

static short sfx_floor[SFX_FRAMES_FLOOR * SFX_CH];
static short sfx_wall [SFX_FRAMES_WALL  * SFX_CH];
static int audio_fd = -1;

/* Build a decaying square wave: amplitude ramps linearly from peak to 0. */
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

    struct fbinfo fi;
    if (fbinfo(&fi) < 0) { printf("bounce: fbinfo failed\n"); exit(1); }

    fb = (uint32 *)fbmap();
    if (fb == (uint32 *)-1) { printf("bounce: fbmap failed\n"); exit(1); }

    fb_w = fi.width;
    fb_h = fi.height;
    fb_pitch = fi.pitch;

    uint32 stride = fb_pitch / 4;
    fb0 = fb;
    fb1 = fb + fb_h * stride;
    back = 0;

    /* Build the procedural grid background and pre-paint both halves
       of the LFB so the dirty tracker only ever has to repaint over
       the previous frame's sprite footprints. */
    bg_buf = malloc(fb_w * fb_h * sizeof(uint32));
    if (!bg_buf) { printf("bounce: malloc bg failed\n"); exit(1); }
    make_grid_bg();
    /* Initial blit of both buffers. */
    for (uint32 y = 0; y < fb_h; y++) {
        memmove(&fb0[y * stride], &bg_buf[y * fb_w], fb_w * 4);
        memmove(&fb1[y * stride], &bg_buf[y * fb_w], fb_w * 4);
    }
    dirty_init(&dirty, fb_w, fb_h, BG_TILE, 2);

    /* Ball physics with gravity, fixed-point (scale 256) for sub-pixel precision.
       Ball is large; gravity pulls down; bounces elastically off sides and bottom.
       Released from rest part-way down, so it never climbs above its release
       height and therefore never reaches the top. */
    int br = 80;
    int bx_s = 150 * 256;
    int release_y = (int)fb_h / 3;        /* never goes above this */
    int by_s = release_y * 256;
    int dx_s = 3 * 256;                   /* horizontal velocity */
    int dy_s = 0;                         /* vertical velocity (starts at rest) */
    const int gravity = 40;               /* ~0.16 px/frame^2 */

    /* Build sound effects and open audio device.
       Floor thump: low pitch, loud. Wall tap: higher pitch, quieter. */
    buildsfx(sfx_floor, SFX_FRAMES_FLOOR, 110, 14000);
    buildsfx(sfx_wall,  SFX_FRAMES_WALL,  330,  3500);
    audio_fd = open("/dev/audio", O_WRONLY);
    if (audio_fd < 0) printf("bounce: /dev/audio unavailable, running silently\n");
    int frames = 0;
    int fps = 0;
    uint32 last_sec_us = usec();

    printf("bounce: %dx%d, running forever\n", fb_w, fb_h);

    for (;;) {
        fb = back ? fb1 : fb0;

        /* 1. Restore tiles that this buffer dirtied in earlier frames. */
        dirty_repaint(&dirty, back, blit_bg_tile, fb);

        /* 2. Draw the ball into the (now-clean) buffer and mark its
              footprint dirty for the next frame. */
        int bx = bx_s / 256;
        int by = by_s / 256;
        circle(bx, by, br, YELLOW);
        circle(bx, by, br - 3, RED);
        circle(bx, by, br - 10, YELLOW);
        circle(bx, by, br - 18, RED);
        dirty_mark(&dirty, bx - br - 1, by - br - 1, 2 * br + 2, 2 * br + 2);

        /* 3. FPS counter — small fixed bbox in the top-left corner. */
        drawnumber(10, 10, fps, CYAN);
        dirty_mark(&dirty, 10, 10, 4 * 12, 14);   /* up to 4 digits */

        /* Update ball: gravity + integration */
        dy_s += gravity;
        bx_s += dx_s;
        by_s += dy_s;

        /* Side walls: reflect horizontally (no energy loss) */
        if (bx_s / 256 - br <= 2) {
            bx_s = (br + 2) * 256;
            dx_s = -dx_s;
            playsfx(sfx_wall, SFX_FRAMES_WALL);
        } else if (bx_s / 256 + br >= (int)fb_w - 2) {
            bx_s = ((int)fb_w - 2 - br) * 256;
            dx_s = -dx_s;
            playsfx(sfx_wall, SFX_FRAMES_WALL);
        }

        /* Floor: perfectly elastic vertical reflection.
           Reflect the overshoot rather than clamping, so no energy is lost. */
        int floor_s = ((int)fb_h - 2 - br) * 256;
        if (by_s >= floor_s) {
            by_s = 2 * floor_s - by_s;
            dy_s = -dy_s;
            playsfx(sfx_floor, SFX_FRAMES_FLOOR);
        }

        /* Wait for the vretrace edge, then flip during the blanking
           period — gives a tear-free 60 Hz lock with minimal CPU
           (kernel hlt-sleeps most of each frame). */
        fbvsync();
        fbflip();
        back = !back;
        frames++;

        /* FPS counter: update every second */
        if (usec() - last_sec_us >= 1000000) {
            fps = frames;
            frames = 0;
            last_sec_us = usec();
        }
    }
}
