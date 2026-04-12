/*
 * bounce.c - Bouncing ball animation in VGA Mode 13h.
 *
 * Mode 13h is a flat 320x200x256 framebuffer at the user-mapped
 * VGA window. The window lives in the legacy A0000 aperture, so
 * every byte written to it traps into QEMU's emulated VGA path --
 * a full 64 KiB blit is ~16k MMIO callbacks per frame and is the
 * dominant cost of presentation.
 *
 * To minimise that, we draw into a RAM back buffer each frame and
 * present only the bounding box of (previous ball ∪ current ball)
 * to the LFB. The ball footprint is ~42x42 plus margin, so per-
 * frame LFB traffic drops from 64000 bytes to ~3500.
 *
 * Tear-free: the present is done via fbpresent(), an atomic syscall
 * that waits for vblank then blits the rect with interrupts off so
 * the timer can't preempt us mid-blit (which is what was causing
 * residual tearing -- the raster would catch our writes if we got
 * scheduled away between fbvsync and the blit).
 *
 * Ctrl-C: the kernel default SIGINT handler exits the process,
 * which calls proc_release_fb in the kernel -- that drops the
 * card back to BIOS text mode 3, so no special signal handler is
 * needed here.
 */

#include "ulib.h"

#define W       320
#define H       200
#define FB_SZ   (W * H)
#define BALL_R  32
#define BALL_D  (2 * BALL_R + 1)

/* 3-3-2 RGB packing -- same encoding as the kernel DAC palette. */
static unsigned char rgb(int r, int g, int b)
{
    return (unsigned char)(((r & 0xE0))      |
                           ((g & 0xE0) >> 3) |
                           ((b & 0xC0) >> 6));
}

static unsigned char *back;       /* RAM back buffer */
static unsigned char *bgimg;      /* pre-rendered grid background */

#define GRID_PITCH 32

/* Build the static grid background once: dark blue field, lighter
 * blue grid lines on a 32-pixel pitch, 2-pixel white border. The
 * gradient from the BGA-era bounce is dropped -- 3-3-2 only has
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

/* ---- Spinning checkerboard ball ----------------------------------- *
 *
 * For each pixel inside the unit disc we compute, once at startup,
 * the latitude and base longitude of the corresponding point on the
 * front hemisphere of the unit sphere:
 *
 *   nx = dx / R           (in [-1, 1])
 *   ny = dy / R
 *   nz = sqrt(1 - nx² - ny²)
 *   lat = ny mapped into [0, NLAT)         (no asin -- bands are
 *                                            equal-dy, which on a
 *                                            chunky 320x200 ball
 *                                            looks fine)
 *   lon = atan2(nx, nz) mapped into [0, 256)
 *
 * To draw a frame, we walk the table and for each interior pixel
 * compute  band = ((lon + spin) >> 5) & 7  (8 wedges) and pick
 * red or white from a (lat + band) parity check. The whole rotation
 * comes for free -- only one integer add per pixel per frame.
 */

#define BALL_NLAT   4
#define BALL_NLON   8
#define COV_MAX     16              /* 4x4 supersamples per pixel */

/* ball_cov: 0 = outside, COV_MAX = fully inside, in between = edge.
 * The edge pixels get alpha-blended with the background in 3-3-2
 * RGB space at draw time so the silhouette is anti-aliased. */
static unsigned char ball_cov[BALL_D][BALL_D];
static unsigned char ball_lat[BALL_D][BALL_D];
static unsigned char ball_lon[BALL_D][BALL_D];

static int isqrt_i(int n)
{
    if (n <= 0) return 0;
    int r = 0;
    while ((r + 1) * (r + 1) <= n)
        r++;
    return r;
}

/* atan2 returning angle in [0, 256). Cheap symmetric octant trick:
   in the principal octant (|y| <= |x|, x >= 0) approximate atan
   linearly as 32 * y / x; reflect into the other 7 octants by
   sign and swap. Accurate to ~5 % which is invisible at this size. */
static int atan2_256(int y, int x)
{
    if (x == 0 && y == 0) return 0;
    int ax = x < 0 ? -x : x;
    int ay = y < 0 ? -y : y;
    int a;
    if (ax >= ay)
        a = (32 * ay) / ax;
    else
        a = 64 - (32 * ax) / ay;
    if (x < 0) a = 128 - a;
    if (y < 0) a = 256 - a;
    return a & 0xFF;
}

static void init_ball_tables(void)
{
    const int r2 = BALL_R * BALL_R;
    const int r2_64 = 64 * r2;
    for (int dy = -BALL_R; dy <= BALL_R; dy++) {
        for (int dx = -BALL_R; dx <= BALL_R; dx++) {
            int iy = dy + BALL_R, ix = dx + BALL_R;

            /* 4x4 supersample for coverage. Sub-sample offsets are
               (-3, -1, 1, 3) / 8 in pixel units; multiplied by 8 they
               become integers, and the radius² test stays integer. */
            int cov = 0;
            for (int sy = 0; sy < 4; sy++) {
                int fy8 = 8 * dy + 2 * sy - 3;
                for (int sx = 0; sx < 4; sx++) {
                    int fx8 = 8 * dx + 2 * sx - 3;
                    if (fx8 * fx8 + fy8 * fy8 <= r2_64)
                        cov++;
                }
            }
            ball_cov[iy][ix] = (unsigned char)cov;

            /* Lat/lon are only used for interior shading, but it's
               cheaper to just always compute them than to gate. */
            int d2 = dx * dx + dy * dy;
            int nz = (d2 <= r2) ? isqrt_i(r2 - d2) : 0;
            int lat = (dy + BALL_R) * BALL_NLAT / BALL_D;
            if (lat >= BALL_NLAT) lat = BALL_NLAT - 1;
            ball_lat[iy][ix] = (unsigned char)lat;
            ball_lon[iy][ix] = (unsigned char)atan2_256(dx, nz);
        }
    }
}

/* Blend two 3-3-2 palette indices in `cov`/COV_MAX proportions.
 * Unpacks each into a full 8-bit-per-channel value, lerps, then
 * re-packs. Loses some precision in the blue channel (only 2 bits)
 * but the eye doesn't notice on a 32-pixel sphere. */
static unsigned char blend332(unsigned char fg, unsigned char bg, int cov)
{
    int inv = COV_MAX - cov;
    int fr = fg & 0xE0;
    int fgg = (fg & 0x1C) << 3;
    int fb = (fg & 0x03) << 6;
    int br = bg & 0xE0;
    int bgg = (bg & 0x1C) << 3;
    int bb = (bg & 0x03) << 6;
    int nr = (fr  * cov + br  * inv) / COV_MAX;
    int ng = (fgg * cov + bgg * inv) / COV_MAX;
    int nb = (fb  * cov + bb  * inv) / COV_MAX;
    return (unsigned char)((nr & 0xE0) | ((ng & 0xE0) >> 3) | ((nb & 0xC0) >> 6));
}

static void draw_ball(int cx, int cy, int spin,
                      unsigned char col_a, unsigned char col_b)
{
    /* Wedge AA: each lon-wedge is 256/NLON = 32 lon units wide. Within
     * `aa_w` units of either boundary we lerp the current wedge color
     * with its neighbor (always the *other* checker color, since the
     * pattern alternates in parity). The transition is centered on
     * the boundary so frac=0 and frac=31 both give a 50/50 blend. */
    const int wedge_w = 256 / BALL_NLON;        /* 32 */
    const int aa_w    = 2;                       /* half-width in lon units */

    for (int dy = -BALL_R; dy <= BALL_R; dy++) {
        int py = cy + dy;
        if (py < 0 || py >= H) continue;
        int iy = dy + BALL_R;
        for (int dx = -BALL_R; dx <= BALL_R; dx++) {
            int ix = dx + BALL_R;
            int cov = ball_cov[iy][ix];
            if (cov == 0) continue;
            int px = cx + dx;
            if (px < 0 || px >= W) continue;

            int lon   = ((int)ball_lon[iy][ix] + spin) & 0xFF;
            int wedge = lon / wedge_w;
            int frac  = lon - wedge * wedge_w;          /* 0..31 */
            int parity = (ball_lat[iy][ix] + wedge) & 1;
            unsigned char fg_curr = parity ? col_a : col_b;
            unsigned char fg = fg_curr;

            if (frac < aa_w || frac >= wedge_w - aa_w) {
                unsigned char fg_other = parity ? col_b : col_a;
                int curr_w;
                if (frac < aa_w)
                    curr_w = COV_MAX / 2 + (frac * (COV_MAX / 2)) / aa_w;
                else {
                    int over = frac - (wedge_w - aa_w);
                    curr_w = COV_MAX - ((over + 1) * (COV_MAX / 2)) / aa_w;
                }
                fg = blend332(fg_curr, fg_other, curr_w);
            }

            int idx = py * W + px;
            if (cov == COV_MAX)
                back[idx] = fg;
            else
                back[idx] = blend332(fg, back[idx], cov);
        }
    }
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

    /* fbmap enters Mode 13h and maps the LFB into our address
       space. We never touch the LFB pointer directly anymore;
       fbpresent() is the only path to the screen. */
    if (fbmap() == (void *)-1) {
        printf("bounce: fbmap failed\n");
        exit(1);
    }
    back  = malloc(FB_SZ);
    bgimg = malloc(FB_SZ);
    if (!back || !bgimg) {
        printf("bounce: malloc failed\n");
        exit(1);
    }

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
    unsigned char red    = rgb(255, 0,   0);    /* checker A       */
    unsigned char white  = rgb(255, 255, 255);  /* checker B       */
    unsigned char border = rgb(192, 192, 192);  /* light grey edge */

    make_bg(field, grid, border);
    init_ball_tables();

    /* Ball physics in 8.8 fixed point. */
    int bx_s    = 160 << 8;
    int by_s    =  60 << 8;
    int dx_s    = (3 << 8);          /* horizontal velocity */
    int dy_s    = 0;
    const int gravity = 40;          /* ~0.16 px/frame^2    */
    int spin    = 0;                 /* current rotation, 0..255 */
    int spin_dt = 4;                 /* per-frame angle delta    */

    /* Previous ball position so we can compute the union bbox of
       (prev ∪ cur) each frame for the dirty present. -1 means
       "no previous frame" -- we present the whole screen on the
       first iteration to flush the static background. */
    int prev_bx = -1, prev_by = -1;

    /* 60 fps frame pacer. We anchor `target` to a fresh uptime
       reading and advance it by exactly 16667 us each iteration;
       overshoots are absorbed by skipping the sleep so the average
       rate stays at 60 Hz over time. */
    const unsigned int frame_us = 16667;
    unsigned int target = uptime_us();

    for (;;) {
        clear_to_bg();

        int bx = bx_s >> 8;
        int by = by_s >> 8;

        draw_ball(bx, by, spin, red, white);
        spin = (spin + spin_dt) & 0xFF;

        /* Pace to 60 fps. */
        target += frame_us;
        int wait = (int)(target - uptime_us());
        if (wait > 0)
            usleep((unsigned int)wait);
        else
            target = uptime_us();   /* re-anchor after a long frame */

        /* Compute the dirty bbox: union of previous and current
           ball footprints (with a 2px margin). On the first frame
           prev_bx is -1, so we present the whole screen once to
           flush the static background. */
        int x0, y0, x1, y1;
        if (prev_bx < 0) {
            x0 = 0; y0 = 0; x1 = W; y1 = H;
        } else {
            int cx0 = bx      - BALL_R - 2, cy0 = by      - BALL_R - 2;
            int cx1 = bx      + BALL_R + 2, cy1 = by      + BALL_R + 2;
            int px0 = prev_bx - BALL_R - 2, py0 = prev_by - BALL_R - 2;
            int px1 = prev_bx + BALL_R + 2, py1 = prev_by + BALL_R + 2;
            x0 = cx0 < px0 ? cx0 : px0;
            y0 = cy0 < py0 ? cy0 : py0;
            x1 = cx1 > px1 ? cx1 : px1;
            y1 = cy1 > py1 ? cy1 : py1;
        }
        fbpresent(back, x0, y0, x1 - x0, y1 - y0);
        prev_bx = bx; prev_by = by;

        /* Update physics. */
        dy_s += gravity;
        bx_s += dx_s;
        by_s += dy_s;

        /* Walls (no energy loss). */
        if ((bx_s >> 8) - BALL_R <= 2) {
            bx_s = (BALL_R + 2) << 8;
            dx_s = -dx_s;
            playsfx(sfx_wall, SFX_FRAMES_WALL);
        } else if ((bx_s >> 8) + BALL_R >= W - 2) {
            bx_s = (W - 2 - BALL_R) << 8;
            dx_s = -dx_s;
            playsfx(sfx_wall, SFX_FRAMES_WALL);
        }
        int floor_s = (H - 2 - BALL_R) << 8;
        if (by_s >= floor_s) {
            by_s = 2 * floor_s - by_s;
            dy_s = -dy_s;
            playsfx(sfx_floor, SFX_FRAMES_FLOOR);
        }
    }
}
