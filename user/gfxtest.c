/*
 * gfxtest.c - Framebuffer graphics test
 *
 * Maps the framebuffer into user space and draws directly to it.
 */

#include "ulib.h"

typedef unsigned int uint32;

static uint32 *fb;
static uint32 fb_w, fb_h, fb_pitch;

static void putpixel(int x, int y, uint32 color)
{
    if (x < 0 || x >= (int)fb_w || y < 0 || y >= (int)fb_h)
        return;
    uint32 *row = (uint32 *)((char *)fb + y * fb_pitch);
    row[x] = color;
}

static void drawrect(int x, int y, int w, int h, uint32 color)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            putpixel(i, j, color);
}

static void drawline(int x0, int y0, int x1, int y1, uint32 color)
{
    int dx = x1 - x0;
    int dy = y1 - y0;
    int sx = dx > 0 ? 1 : -1;
    int sy = dy > 0 ? 1 : -1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;

    int err = dx - dy;
    for (;;) {
        putpixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

static void drawcircle(int cx, int cy, int r, uint32 color)
{
    int x = 0, y = r;
    int d = 3 - 2 * r;
    while (x <= y) {
        putpixel(cx+x, cy+y, color);
        putpixel(cx-x, cy+y, color);
        putpixel(cx+x, cy-y, color);
        putpixel(cx-x, cy-y, color);
        putpixel(cx+y, cy+x, color);
        putpixel(cx-y, cy+x, color);
        putpixel(cx+y, cy-x, color);
        putpixel(cx-y, cy-x, color);
        if (d < 0) {
            d += 4 * x + 6;
        } else {
            d += 4 * (x - y) + 10;
            y--;
        }
        x++;
    }
}

/* Colors (ARGB8888) */
#define BLACK   0xFF000000
#define WHITE   0xFFFFFFFF
#define RED     0xFFFF0000
#define GREEN   0xFF00FF00
#define BLUE    0xFF0000FF
#define YELLOW  0xFFFFFF00
#define CYAN    0xFF00FFFF
#define MAGENTA 0xFFFF00FF

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    /* Get framebuffer info */
    struct fbinfo fi;
    if (fbinfo(&fi) < 0) {
        printf("gfxtest: fbinfo failed\n");
        exit(1);
    }

    printf("gfxtest: %dx%d, %d bpp, pitch=%d, size=%d\n",
           fi.width, fi.height, fi.bpp, fi.pitch, fi.size);

    /* Map framebuffer into our address space */
    fb = (uint32 *)fbmap();
    if (fb == (uint32 *)-1) {
        printf("gfxtest: fbmap failed\n");
        exit(1);
    }

    printf("gfxtest: framebuffer mapped at %x\n", (unsigned int)fb);

    fb_w = fi.width;
    fb_h = fi.height;
    fb_pitch = fi.pitch;

    /* Clear to dark blue */
    drawrect(0, 0, fb_w, fb_h, 0xFF001030);

    /* Draw color bars */
    int barw = fb_w / 8;
    uint32 colors[] = { WHITE, YELLOW, CYAN, GREEN, MAGENTA, RED, BLUE, BLACK };
    for (int i = 0; i < 8; i++)
        drawrect(i * barw, 20, barw, 100, colors[i]);

    /* Draw some shapes */
    drawrect(50, 180, 200, 120, RED);
    drawrect(55, 185, 190, 110, 0xFF800000);  /* Darker red fill */

    drawcircle(400, 240, 80, GREEN);
    drawcircle(400, 240, 60, CYAN);
    drawcircle(400, 240, 40, YELLOW);
    drawcircle(400, 240, 20, WHITE);

    /* Draw diagonal lines */
    for (int i = 0; i < 8; i++)
        drawline(500, 150, 600, 150 + i * 20, YELLOW);

    /* Draw a border */
    drawline(0, 0, fb_w-1, 0, WHITE);
    drawline(0, fb_h-1, fb_w-1, fb_h-1, WHITE);
    drawline(0, 0, 0, fb_h-1, WHITE);
    drawline(fb_w-1, 0, fb_w-1, fb_h-1, WHITE);

    /* Draw text area marker at bottom */
    drawrect(10, fb_h - 30, 300, 20, 0xFF333333);

    printf("gfxtest: drawing complete\n");
    return 0;
}
