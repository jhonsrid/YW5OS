/*
 * bounce.c - Double-buffered bouncing ball animation with FPS counter
 */

#include "ulib.h"

typedef unsigned int uint32;

static uint32 *fb;
static uint32 fb_w, fb_h, fb_pitch;
static uint32 *fb0, *fb1;
static int back;

/* Microsecond timer (BCM2835 system timer CLO register) */
static uint32 usec(void) { return *(volatile uint32 *)0x20003004; }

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

    int bx = 100, by = 200, dx = 4, dy = 3, br = 20;
    int frames = 0;
    int total_frames = 0;
    int fps = 0;
    uint32 start_us = usec();
    uint32 last_sec_us = start_us;

    int duration = 3;
    if (argc >= 2) duration = atoi(argv[1]);
    if (duration <= 0) duration = 3;

    printf("bounce: %dx%d, running for %d seconds\n", fb_w, fb_h, duration);

    uint32 frame_us = 16667;  /* 1000000 / 60 = 16667 microseconds per frame */

    while (usec() - start_us < (uint32)duration * 1000000) {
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
        circle(bx, by, br, YELLOW);
        circle(bx, by, br - 3, RED);

        /* FPS counter */
        drawnumber(10, 10, fps, CYAN);

        /* Update ball */
        bx += dx; by += dy;
        if (bx - br <= 2 || bx + br >= (int)fb_w - 2) dx = -dx;
        if (by - br <= 2 || by + br >= (int)fb_h - 2) dy = -dy;

        fbflip();
        back = !back;
        frames++;
        total_frames++;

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

    fb = fb0;
    write(1, "\f", 1);
    printf("bounce: done (%d fps)\n", fps);
    return 0;
}
