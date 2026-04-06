/*
 * bounce.c - Double-buffered bouncing ball animation with FPS counter
 */

#include "ulib.h"

typedef unsigned int uint32;

static uint32 *fb;
static uint32 fb_w, fb_h, fb_pitch;
static uint32 *fb0, *fb1;
static int back;

/* Approximate microsecond timer (10 ms granularity from uptime). */
static uint32 usec(void) { return (uint32)uptime() * 10000; }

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

/* Fast full-screen clear using memset (4 bytes per pixel, BG is constant) */
static void clearscreen(uint32 color)
{
    /* memset works for solid colors where all bytes are same,
       but for ARGB we need word fill */
    uint32 *p = fb;
    uint32 count = fb_h * (fb_pitch / 4);
    for (uint32 i = 0; i < count; i++)
        p[i] = color;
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

    uint32 frame_us = 16667;  /* 1000000 / 60 = 16667 microseconds per frame */

    for (;;) {
        uint32 frame_start = usec();

        fb = back ? fb1 : fb0;

        /* Clear */
        clearscreen(BG);

        /* Border */
        fillrect(0, 0, fb_w, 2, WHITE);
        fillrect(0, fb_h - 2, fb_w, 2, WHITE);
        fillrect(0, 0, 2, fb_h, WHITE);
        fillrect(fb_w - 2, 0, 2, fb_h, WHITE);

        /* Ball */
        int bx = bx_s / 256;
        int by = by_s / 256;
        circle(bx, by, br, YELLOW);
        circle(bx, by, br - 3, RED);
        circle(bx, by, br - 10, YELLOW);
        circle(bx, by, br - 18, RED);

        /* FPS counter */
        drawnumber(10, 10, fps, CYAN);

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

        fbflip();
        back = !back;
        frames++;

        /* Precise 60fps lock: wait until frame_us elapsed since frame_start */
        while (usec() - frame_start < frame_us)
            ;

        /* FPS counter: update every second */
        if (usec() - last_sec_us >= 1000000) {
            fps = frames;
            frames = 0;
            last_sec_us = usec();
        }
    }
}
