/*
 * gfxtest.c - VGA Mode 13h test pattern (320x200x256, linear).
 *
 * Maps the framebuffer, draws a static test pattern (colour bars,
 * filled rectangles, concentric circles, lines, border), then
 * holds the image until the user presses Ctrl-C. The default
 * SIGINT handler exits the process and the kernel restores text
 * mode automatically.
 */

#include "ulib.h"

#define W       320
#define H       200

static unsigned char *fb;

static unsigned char rgb(int r, int g, int b)
{
    return (unsigned char)(((r & 0xE0))      |
                           ((g & 0xE0) >> 3) |
                           ((b & 0xC0) >> 6));
}

static void putpixel(int x, int y, unsigned char colour)
{
    if ((unsigned)x < W && (unsigned)y < H)
        fb[y * W + x] = colour;
}

static void fillrect(int x, int y, int w, int h, unsigned char colour)
{
    if (x < 0)        { w += x; x = 0; }
    if (y < 0)        { h += y; y = 0; }
    if (x + w > W)    w = W - x;
    if (y + h > H)    h = H - y;
    if (w <= 0 || h <= 0) return;
    for (int row = y; row < y + h; row++)
        memset(fb + row * W + x, colour, w);
}

static void drawline(int x0, int y0, int x1, int y1, unsigned char colour)
{
    int dx = x1 - x0, dy = y1 - y0;
    int sx = dx > 0 ? 1 : -1;
    int sy = dy > 0 ? 1 : -1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = dx - dy;
    for (;;) {
        putpixel(x0, y0, colour);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

static void drawcircle(int cx, int cy, int r, unsigned char colour)
{
    int x = 0, y = r;
    int d = 3 - 2 * r;
    while (x <= y) {
        putpixel(cx + x, cy + y, colour);
        putpixel(cx - x, cy + y, colour);
        putpixel(cx + x, cy - y, colour);
        putpixel(cx - x, cy - y, colour);
        putpixel(cx + y, cy + x, colour);
        putpixel(cx - y, cy + x, colour);
        putpixel(cx + y, cy - x, colour);
        putpixel(cx - y, cy - x, colour);
        if (d < 0) d += 4 * x + 6;
        else       { d += 4 * (x - y) + 10; y--; }
        x++;
    }
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    fb = (unsigned char *)fbmap();
    if (fb == (unsigned char *)-1) {
        printf("gfxtest: fbmap failed\n");
        exit(1);
    }

    unsigned char black   = rgb(0,   0,   0);
    unsigned char white   = rgb(255, 255, 255);
    unsigned char red     = rgb(255, 0,   0);
    unsigned char green   = rgb(0,   255, 0);
    unsigned char blue    = rgb(0,   0,   255);
    unsigned char yellow  = rgb(255, 255, 0);
    unsigned char cyan    = rgb(0,   255, 255);
    unsigned char magenta = rgb(255, 0,   255);
    unsigned char dkblue  = rgb(0,   16,  64);

    fillrect(0, 0, W, H, dkblue);

    /* Colour bars across the top. */
    int barw = W / 8;
    unsigned char bars[8] = { white, yellow, cyan, green,
                              magenta, red, blue, black };
    for (int i = 0; i < 8; i++)
        fillrect(i * barw, 8, barw, 40, bars[i]);

    /* A pair of nested filled rectangles. */
    fillrect( 30, 80, 80, 60, red);
    fillrect( 35, 85, 70, 50, rgb(128, 0, 0));

    /* Concentric circles. */
    drawcircle(180, 110, 40, green);
    drawcircle(180, 110, 30, cyan);
    drawcircle(180, 110, 20, yellow);
    drawcircle(180, 110, 10, white);

    /* Diagonal lines fanning out. */
    for (int i = 0; i < 8; i++)
        drawline(240, 70, 310, 70 + i * 10, yellow);

    /* Static border. */
    drawline(0,     0,     W - 1, 0,     white);
    drawline(0,     H - 1, W - 1, H - 1, white);
    drawline(0,     0,     0,     H - 1, white);
    drawline(W - 1, 0,     W - 1, H - 1, white);

    /* Hold the image until the user gets bored. SIGINT exits. */
    for (;;)
        sleep(60);
}
