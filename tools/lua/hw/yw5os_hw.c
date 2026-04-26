/*
 * yw5os_hw.c — native `yw5os` Lua module, auto-opened by the yw5os
 * build of Lua. Three submodules:
 *
 *   yw5os.vga    — Mode 13h framebuffer, Surface userdata, 2D primitives
 *   yw5os.opl3   — FM synth register/voice helpers
 *   yw5os.audio  — /dev/audio stream + sample-buffer generators
 *
 * Design rule: Lua orchestrates, C does bulk work. Every method that
 * touches more than a handful of pixels/samples is one C call — Lua
 * never iterates pixel-by-pixel because soft-float + VM dispatch
 * would cap us at ~5 fps on a 486.
 */

#include <stddef.h>
#include <stdarg.h>
#include "lua.h"
#include "lauxlib.h"

/* ---- ulib syscalls (don't drag in ulib.h — header collisions) ---- */

typedef unsigned int  uint32;
typedef unsigned short uint16;
typedef unsigned char  uint8;

extern void         *fbmap(void);
extern int           fbpresent(const void *src, int x, int y, int w, int h);
extern int           fbvsync(void);
extern int           fbinfo(void *info);
extern int           opl3(int reg, int val);
extern int           audioflush(void);
extern int           open(const char *path, int flags);
extern int           close(int fd);
extern int           write(int fd, const void *buf, int n);
extern int           read(int fd, void *buf, int n);
extern int           lseek(int fd, int offset, int whence);
extern int           usleep(unsigned int us);
extern int           readraw(void);
extern int           readraw_nb(void);
extern unsigned int  uptime_us(void);
extern void         *malloc(unsigned int);
extern void          free(void *);
extern void         *memcpy(void *, const void *, int);
extern void         *memset(void *, int, int);

#define O_RDONLY 0
#define O_WRONLY 1

struct fbinfo {
    uint32 width, height, pitch, bpp, size;
};

extern const unsigned char font8x8_basic[128][8];

/* ---- helpers ---- */

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Clip a rectangle (dx, dy, w, h) against bounds [0, dw) x [0, dh).
 * Updates (sox, soy) for the source offset if the rect was clipped
 * to the top-left. Returns 1 if the rect is non-empty. */
static int clip_rect(int dw, int dh,
                     int *dx, int *dy, int *w, int *h,
                     int *sox, int *soy)
{
    *sox = 0;
    *soy = 0;
    if (*dx < 0) { *sox = -*dx; *w += *dx; *dx = 0; }
    if (*dy < 0) { *soy = -*dy; *h += *dy; *dy = 0; }
    if (*dx + *w > dw) *w = dw - *dx;
    if (*dy + *h > dh) *h = dh - *dy;
    return (*w > 0 && *h > 0);
}

/* ============================== Surface ============================== */

#define SURFACE_MT "yw5os.vga.Surface"

typedef struct {
    int   w, h, pitch;
    uint8 *buf;
    int   owned;       /* 1 = free buf on __gc */
    int   is_screen;   /* 1 = backed by fbmap, so present + vsync work */
} Surface;

static Surface *check_surface(lua_State *L, int idx)
{
    return (Surface *)luaL_checkudata(L, idx, SURFACE_MT);
}

/* Push a new Surface userdata onto the stack. buf may be NULL to
 * allocate w*h bytes on the Lua heap. */
static Surface *push_surface(lua_State *L, int w, int h,
                             uint8 *buf, int owned, int is_screen)
{
    Surface *s = (Surface *)lua_newuserdata(L, sizeof(Surface));
    s->w = w;
    s->h = h;
    s->pitch = w;
    if (buf == NULL) {
        buf = (uint8 *)malloc((unsigned)(w * h));
        if (!buf) luaL_error(L, "surface: out of memory (%dx%d)", w, h);
        memset(buf, 0, w * h);
        owned = 1;
    }
    s->buf = buf;
    s->owned = owned;
    s->is_screen = is_screen;
    luaL_setmetatable(L, SURFACE_MT);
    return s;
}

/* ---- Surface methods ---- */

static int l_surf_gc(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    if (s->owned && s->buf) {
        free(s->buf);
        s->buf = NULL;
    }
    return 0;
}

static int l_surf_width(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    lua_pushinteger(L, s->w);
    return 1;
}

static int l_surf_height(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    lua_pushinteger(L, s->h);
    return 1;
}

static int l_surf_fill(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int c = (int)luaL_checkinteger(L, 2) & 0xFF;
    memset(s->buf, c, s->w * s->h);
    return 0;
}

static int l_surf_pixel(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int x = (int)luaL_checkinteger(L, 2);
    int y = (int)luaL_checkinteger(L, 3);
    int c = (int)luaL_checkinteger(L, 4) & 0xFF;
    if (x >= 0 && x < s->w && y >= 0 && y < s->h)
        s->buf[y * s->pitch + x] = (uint8)c;
    return 0;
}

static int l_surf_get(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int x = (int)luaL_checkinteger(L, 2);
    int y = (int)luaL_checkinteger(L, 3);
    if (x < 0 || x >= s->w || y < 0 || y >= s->h) {
        lua_pushinteger(L, 0);
    } else {
        lua_pushinteger(L, s->buf[y * s->pitch + x]);
    }
    return 1;
}

static int l_surf_hline(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int x = (int)luaL_checkinteger(L, 2);
    int y = (int)luaL_checkinteger(L, 3);
    int w = (int)luaL_checkinteger(L, 4);
    int c = (int)luaL_checkinteger(L, 5) & 0xFF;
    if (y < 0 || y >= s->h) return 0;
    if (x < 0) { w += x; x = 0; }
    if (x + w > s->w) w = s->w - x;
    if (w <= 0) return 0;
    memset(s->buf + y * s->pitch + x, c, w);
    return 0;
}

static int l_surf_vline(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int x = (int)luaL_checkinteger(L, 2);
    int y = (int)luaL_checkinteger(L, 3);
    int h = (int)luaL_checkinteger(L, 4);
    int c = (int)luaL_checkinteger(L, 5) & 0xFF;
    if (x < 0 || x >= s->w) return 0;
    if (y < 0) { h += y; y = 0; }
    if (y + h > s->h) h = s->h - y;
    if (h <= 0) return 0;
    uint8 *p = s->buf + y * s->pitch + x;
    for (int i = 0; i < h; i++, p += s->pitch) *p = (uint8)c;
    return 0;
}

static int l_surf_rect(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int x = (int)luaL_checkinteger(L, 2);
    int y = (int)luaL_checkinteger(L, 3);
    int w = (int)luaL_checkinteger(L, 4);
    int h = (int)luaL_checkinteger(L, 5);
    int c = (int)luaL_checkinteger(L, 6) & 0xFF;
    int sox, soy;
    if (!clip_rect(s->w, s->h, &x, &y, &w, &h, &sox, &soy))
        return 0;
    uint8 *row = s->buf + y * s->pitch + x;
    for (int i = 0; i < h; i++, row += s->pitch) memset(row, c, w);
    return 0;
}

static int l_surf_rect_outline(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int x = (int)luaL_checkinteger(L, 2);
    int y = (int)luaL_checkinteger(L, 3);
    int w = (int)luaL_checkinteger(L, 4);
    int h = (int)luaL_checkinteger(L, 5);
    int t = (int)luaL_optinteger(L, 6, 1);
    int c = (int)luaL_checkinteger(L, 7) & 0xFF;
    if (t < 1) t = 1;
    if (t * 2 > w || t * 2 > h) {
        lua_pushinteger(L, c);
        lua_replace(L, 6);
        return l_surf_rect(L);
    }
    /* four filled bars */
    for (int i = 0; i < t; i++) {
        /* top */
        if (y + i >= 0 && y + i < s->h) {
            int ax = x < 0 ? 0 : x;
            int aw = x + w > s->w ? s->w - ax : (x + w) - ax;
            if (aw > 0) memset(s->buf + (y+i) * s->pitch + ax, c, aw);
        }
        /* bottom */
        int by = y + h - 1 - i;
        if (by >= 0 && by < s->h) {
            int ax = x < 0 ? 0 : x;
            int aw = x + w > s->w ? s->w - ax : (x + w) - ax;
            if (aw > 0) memset(s->buf + by * s->pitch + ax, c, aw);
        }
    }
    /* left + right sides (excluding corners already drawn) */
    for (int j = t; j < h - t; j++) {
        int py = y + j;
        if (py < 0 || py >= s->h) continue;
        for (int i = 0; i < t; i++) {
            int lx = x + i, rx = x + w - 1 - i;
            if (lx >= 0 && lx < s->w) s->buf[py * s->pitch + lx] = (uint8)c;
            if (rx >= 0 && rx < s->w) s->buf[py * s->pitch + rx] = (uint8)c;
        }
    }
    return 0;
}

static int l_surf_line(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int x0 = (int)luaL_checkinteger(L, 2);
    int y0 = (int)luaL_checkinteger(L, 3);
    int x1 = (int)luaL_checkinteger(L, 4);
    int y1 = (int)luaL_checkinteger(L, 5);
    int c  = (int)luaL_checkinteger(L, 6) & 0xFF;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        if (x0 >= 0 && x0 < s->w && y0 >= 0 && y0 < s->h)
            s->buf[y0 * s->pitch + x0] = (uint8)c;
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
    return 0;
}

/* Bresenham midpoint circle; `fill` arg optional (default false). */
static int l_surf_circle(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int cx = (int)luaL_checkinteger(L, 2);
    int cy = (int)luaL_checkinteger(L, 3);
    int r  = (int)luaL_checkinteger(L, 4);
    int c  = (int)luaL_checkinteger(L, 5) & 0xFF;
    int fill = lua_toboolean(L, 6);
    if (r < 0) return 0;
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        if (fill) {
            /* horizontal spans for the 4 symmetric pairs */
            int spans[4][3] = {
                { cx - x, cx + x, cy + y },
                { cx - x, cx + x, cy - y },
                { cx - y, cx + y, cy + x },
                { cx - y, cx + y, cy - x },
            };
            for (int i = 0; i < 4; i++) {
                int x0 = spans[i][0], x1 = spans[i][1], py = spans[i][2];
                if (py < 0 || py >= s->h) continue;
                if (x0 < 0) x0 = 0;
                if (x1 >= s->w) x1 = s->w - 1;
                if (x1 >= x0)
                    memset(s->buf + py * s->pitch + x0, c, x1 - x0 + 1);
            }
        } else {
            int pts[8][2] = {
                { cx + x, cy + y }, { cx - x, cy + y },
                { cx + x, cy - y }, { cx - x, cy - y },
                { cx + y, cy + x }, { cx - y, cy + x },
                { cx + y, cy - x }, { cx - y, cy - x },
            };
            for (int i = 0; i < 8; i++) {
                int px = pts[i][0], py = pts[i][1];
                if (px >= 0 && px < s->w && py >= 0 && py < s->h)
                    s->buf[py * s->pitch + px] = (uint8)c;
            }
        }
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x + 1); }
    }
    return 0;
}

/* s:blit(src, dx, dy)              -- whole src → (dx, dy)
 * s:blit(src, sx, sy, w, h, dx, dy) -- sub-rect
 */
static int l_surf_blit(lua_State *L)
{
    Surface *dst = check_surface(L, 1);
    Surface *src = check_surface(L, 2);
    int top = lua_gettop(L);
    int sx, sy, w, h, dx, dy;
    if (top <= 4) {
        sx = 0; sy = 0; w = src->w; h = src->h;
        dx = (int)luaL_checkinteger(L, 3);
        dy = (int)luaL_checkinteger(L, 4);
    } else {
        sx = (int)luaL_checkinteger(L, 3);
        sy = (int)luaL_checkinteger(L, 4);
        w  = (int)luaL_checkinteger(L, 5);
        h  = (int)luaL_checkinteger(L, 6);
        dx = (int)luaL_checkinteger(L, 7);
        dy = (int)luaL_checkinteger(L, 8);
    }
    /* clip src rect to src bounds */
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
    if (sx + w > src->w) w = src->w - sx;
    if (sy + h > src->h) h = src->h - sy;
    /* clip dst rect */
    int sox, soy;
    if (!clip_rect(dst->w, dst->h, &dx, &dy, &w, &h, &sox, &soy))
        return 0;
    sx += sox; sy += soy;
    const uint8 *sp = src->buf + sy * src->pitch + sx;
    uint8       *dp = dst->buf + dy * dst->pitch + dx;
    for (int i = 0; i < h; i++) {
        memcpy(dp, sp, w);
        sp += src->pitch;
        dp += dst->pitch;
    }
    return 0;
}

static int l_surf_blit_masked(lua_State *L)
{
    Surface *dst = check_surface(L, 1);
    Surface *src = check_surface(L, 2);
    int sx = (int)luaL_checkinteger(L, 3);
    int sy = (int)luaL_checkinteger(L, 4);
    int w  = (int)luaL_checkinteger(L, 5);
    int h  = (int)luaL_checkinteger(L, 6);
    int dx = (int)luaL_checkinteger(L, 7);
    int dy = (int)luaL_checkinteger(L, 8);
    int key = (int)luaL_checkinteger(L, 9) & 0xFF;
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
    if (sx + w > src->w) w = src->w - sx;
    if (sy + h > src->h) h = src->h - sy;
    int sox, soy;
    if (!clip_rect(dst->w, dst->h, &dx, &dy, &w, &h, &sox, &soy))
        return 0;
    sx += sox; sy += soy;
    for (int i = 0; i < h; i++) {
        const uint8 *sp = src->buf + (sy + i) * src->pitch + sx;
        uint8       *dp = dst->buf + (dy + i) * dst->pitch + dx;
        for (int j = 0; j < w; j++) {
            uint8 v = sp[j];
            if (v != (uint8)key) dp[j] = v;
        }
    }
    return 0;
}

/* Text rendering with the embedded 8×8 font.
 * s:text(x, y, str, fg, [bg])  -- bg = nil → transparent background */
static int l_surf_text(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    int x = (int)luaL_checkinteger(L, 2);
    int y = (int)luaL_checkinteger(L, 3);
    size_t len;
    const char *str = luaL_checklstring(L, 4, &len);
    int fg = (int)luaL_checkinteger(L, 5) & 0xFF;
    int has_bg = !lua_isnoneornil(L, 6);
    int bg = has_bg ? ((int)luaL_checkinteger(L, 6) & 0xFF) : 0;
    int cx = x;
    for (size_t k = 0; k < len; k++) {
        unsigned char c = (unsigned char)str[k];
        if (c >= 128) c = '?';
        const unsigned char *glyph = font8x8_basic[c];
        for (int gy = 0; gy < 8; gy++) {
            int py = y + gy;
            if (py < 0 || py >= s->h) continue;
            unsigned char row = glyph[gy];
            for (int gx = 0; gx < 8; gx++) {
                int px = cx + gx;
                if (px < 0 || px >= s->w) continue;
                if (row & (1u << gx))
                    s->buf[py * s->pitch + px] = (uint8)fg;
                else if (has_bg)
                    s->buf[py * s->pitch + px] = (uint8)bg;
            }
        }
        cx += 8;
    }
    return 0;
}

/* ---- Screen-only methods ---- *
 * The screen surface wraps the LFB — drawing on it directly is very
 * slow (MMIO) and causes tearing because every byte trips the VGA
 * emulation. The intended usage is:
 *
 *   local back = vga.surface(W, H)
 *   ...draw on back...
 *   screen:present(back)                    -- whole screen
 *   screen:present(back, x, y, w, h)        -- dirty rect only
 *
 * present() passes the source buffer straight to fbpresent(), which
 * does vsync + atomic (cli'd) blit from src RAM to LFB. */

static int l_surf_present(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    if (!s->is_screen) return luaL_error(L, "present: not the screen");
    Surface *src = check_surface(L, 2);
    if (src->w < s->w || src->h < s->h)
        return luaL_error(L,
            "present: source %dx%d is smaller than screen %dx%d",
            src->w, src->h, s->w, s->h);
    int top = lua_gettop(L);
    int x, y, w, h;
    if (top <= 2) {
        x = 0; y = 0; w = s->w; h = s->h;
    } else {
        x = (int)luaL_checkinteger(L, 3);
        y = (int)luaL_checkinteger(L, 4);
        w = (int)luaL_checkinteger(L, 5);
        h = (int)luaL_checkinteger(L, 6);
    }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->w) w = s->w - x;
    if (y + h > s->h) h = s->h - y;
    if (w <= 0 || h <= 0) return 0;
    fbpresent(src->buf, x, y, w, h);
    return 0;
}

static int l_surf_vsync(lua_State *L)
{
    Surface *s = check_surface(L, 1);
    if (!s->is_screen) return luaL_error(L, "vsync: not the screen");
    fbvsync();
    return 0;
}

/* opt_intfield(L, tidx, key, default) — fetch integer table field. */
static int opt_intfield(lua_State *L, int tidx, const char *key, int deflt)
{
    lua_getfield(L, tidx, key);
    int v = lua_isnil(L, -1) ? deflt : (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    return v;
}

/* ============================== Pacer ============================== *
 * Frame-rate pacer built on uptime_us/usleep. Hides the target-time
 * bookkeeping so the demo loop stays clean. */

#define PACER_MT "yw5os.vga.Pacer"

typedef struct {
    unsigned int target;   /* next deadline, us */
    unsigned int dt;       /* frame period, us */
} Pacer;

static int l_vga_pacer(lua_State *L)
{
    int fps = (int)luaL_checkinteger(L, 1);
    if (fps < 1) fps = 1;
    if (fps > 1000) fps = 1000;
    Pacer *p = (Pacer *)lua_newuserdata(L, sizeof(Pacer));
    p->dt = 1000000u / (unsigned)fps;
    p->target = uptime_us();
    luaL_setmetatable(L, PACER_MT);
    return 1;
}

static int l_pacer_wait(lua_State *L)
{
    Pacer *p = (Pacer *)luaL_checkudata(L, 1, PACER_MT);
    p->target += p->dt;
    unsigned int now = uptime_us();
    int wait = (int)(p->target - now);
    if (wait > 0) usleep((unsigned int)wait);
    else          p->target = now;  /* re-anchor after a long frame */
    return 0;
}

/* ============================== vga module ============================== */

static int l_vga_rgb332(lua_State *L)
{
    int r = (int)luaL_checkinteger(L, 1);
    int g = (int)luaL_checkinteger(L, 2);
    int b = (int)luaL_checkinteger(L, 3);
    lua_pushinteger(L, ((r & 0xE0)) | ((g & 0xE0) >> 3) | ((b & 0xC0) >> 6));
    return 1;
}

static int l_vga_open(lua_State *L)
{
    void *lfb = fbmap();
    if (lfb == (void *)-1 || lfb == NULL)
        return luaL_error(L, "fbmap failed — is another process holding the framebuffer?");
    struct fbinfo info;
    if (fbinfo(&info) < 0)
        return luaL_error(L, "fbinfo failed");
    push_surface(L, (int)info.width, (int)info.height,
                 (uint8 *)lfb, /*owned=*/0, /*is_screen=*/1);
    return 1;
}

static int l_vga_surface(lua_State *L)
{
    int w = (int)luaL_checkinteger(L, 1);
    int h = (int)luaL_checkinteger(L, 2);
    if (w < 1 || h < 1 || w > 2048 || h > 2048)
        return luaL_error(L, "surface: bad size %dx%d", w, h);
    push_surface(L, w, h, NULL, 1, 0);
    return 1;
}

/* ============================== opl3 module ============================== */

static int l_opl3_reg(lua_State *L)
{
    int reg = (int)luaL_checkinteger(L, 1);
    int val = (int)luaL_checkinteger(L, 2);
    opl3(reg, val);
    return 0;
}

static int l_opl3_keyon(lua_State *L)
{
    int ch    = (int)luaL_checkinteger(L, 1);
    int fnum  = (int)luaL_checkinteger(L, 2);
    int block = (int)luaL_checkinteger(L, 3);
    opl3(0xB0 + ch, ((fnum >> 8) & 0x03) | (block << 2));
    opl3(0xB0 + ch, 0x20 | ((fnum >> 8) & 0x03) | (block << 2));
    opl3(0xA0 + ch, fnum & 0xFF);
    return 0;
}

static int l_opl3_keyoff(lua_State *L)
{
    int ch = (int)luaL_checkinteger(L, 1);
    opl3(0xB0 + ch, 0);
    return 0;
}

/* Fetch table[key] as an array of 2 integers — used for op, mult, tl, etc. */
static void get_pair(lua_State *L, int tidx, const char *key,
                     int *a, int *b, int def_a, int def_b)
{
    *a = def_a; *b = def_b;
    lua_getfield(L, tidx, key);
    if (lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 1); if (!lua_isnil(L, -1)) *a = (int)lua_tointeger(L, -1); lua_pop(L, 1);
        lua_rawgeti(L, -1, 2); if (!lua_isnil(L, -1)) *b = (int)lua_tointeger(L, -1); lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

/* opl3.voice{ch=, op={mod, car}, mult={m,c}, tl={m,c}, ar_dr={m,c},
 *            sl_rr={m,c}, fbcnt=, fnum=, block=, vib={true,true}} */
static int l_opl3_voice(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    int ch     = opt_intfield(L, 1, "ch",     0);
    int fbcnt  = opt_intfield(L, 1, "fbcnt",  0x3E);
    int fnum   = opt_intfield(L, 1, "fnum",   344);
    int block  = opt_intfield(L, 1, "block",  4);

    int op_m, op_c;
    int mult_m, mult_c;
    int tl_m, tl_c;
    int ar_dr_m, ar_dr_c;
    int sl_rr_m, sl_rr_c;
    int vib_m, vib_c;
    get_pair(L, 1, "op",    &op_m,    &op_c,    0, 3);
    get_pair(L, 1, "mult",  &mult_m,  &mult_c,  1, 1);
    get_pair(L, 1, "tl",    &tl_m,    &tl_c,    0x20, 0x00);
    get_pair(L, 1, "ar_dr", &ar_dr_m, &ar_dr_c, 0xF0, 0xF0);
    get_pair(L, 1, "sl_rr", &sl_rr_m, &sl_rr_c, 0xF0, 0xF0);
    get_pair(L, 1, "vib",   &vib_m,   &vib_c,   1, 1);

    int amvib_m = (vib_m ? 0x40 : 0x00);
    int amvib_c = (vib_c ? 0x40 : 0x00);

    /* Modulator op */
    opl3(0x20 + op_m, amvib_m | (mult_m & 0x0F));
    opl3(0x40 + op_m, tl_m);
    opl3(0x60 + op_m, ar_dr_m);
    opl3(0x80 + op_m, sl_rr_m);
    /* Carrier op */
    opl3(0x20 + op_c, amvib_c | (mult_c & 0x0F));
    opl3(0x40 + op_c, tl_c);
    opl3(0x60 + op_c, ar_dr_c);
    opl3(0x80 + op_c, sl_rr_c);
    /* Feedback/connection + F-number (key off) */
    opl3(0xC0 + ch, fbcnt);
    opl3(0xA0 + ch, fnum & 0xFF);
    opl3(0xB0 + ch, ((fnum >> 8) & 0x03) | (block << 2));
    return 0;
}

/* MIDI note → (fnum @ block 4, block). Computed at module init from
 * the standard YMF262 formula: freq = fnum * 49716 / 2^(20-block).
 * Picks the smallest block for which fnum < 1024. */
static uint16 midi_fnum[128];
static uint8  midi_block[128];

/* Small integer pow-of-2-ish table for 2^(n/12) * 1000. */
static int semi_mult_x1000[12] = {
    1000, 1059, 1122, 1189, 1260, 1335, 1414, 1498,
    1587, 1682, 1782, 1888
};

static void midi_table_init(void)
{
    /* A4 = MIDI 69 = 440 Hz. For each MIDI note, compute frequency
     * (millihertz) and pick fnum/block. */
    for (int n = 0; n < 128; n++) {
        int semis_from_c0 = n;
        int octave = semis_from_c0 / 12;
        int semi   = semis_from_c0 % 12;
        /* C0 = 16.35 Hz. We scale by 2^octave * semi_mult_x1000[semi]. */
        /* freq_mHz = 16350 * 2^octave * semi_mult_x1000[semi] / 1000
         *          = 16.35 * 2^octave * semi_mult */
        long long freq_mHz = 16350LL * semi_mult_x1000[semi];
        freq_mHz <<= octave;   /* * 2^octave */
        freq_mHz /= 1000;
        /* freq = fnum * 49716 / 2^(20-block)
         * fnum = freq * 2^(20-block) / 49716
         * millihertz: fnum = (freq_mHz/1000) * 2^(20-block) / 49716
         *           = freq_mHz * 2^(20-block) / 49716000
         */
        int block = 0;
        int fnum = 0;
        for (block = 7; block >= 0; block--) {
            long long num = freq_mHz;
            num <<= (20 - block);
            num /= 49716000LL;
            if (num < 1024 && num >= 300) { fnum = (int)num; break; }
        }
        if (block < 0) { block = 0; fnum = 0; }
        midi_fnum[n]  = (uint16)fnum;
        midi_block[n] = (uint8)block;
    }
}

static int l_opl3_note(lua_State *L)
{
    int ch = (int)luaL_checkinteger(L, 1);
    int n  = (int)luaL_checkinteger(L, 2);
    if (n < 0) n = 0;
    if (n > 127) n = 127;
    int fnum  = midi_fnum[n];
    int block = midi_block[n];
    opl3(0xA0 + ch, fnum & 0xFF);
    opl3(0xB0 + ch,         ((fnum >> 8) & 0x03) | (block << 2));
    opl3(0xB0 + ch, 0x20 |  ((fnum >> 8) & 0x03) | (block << 2));
    return 0;
}

/* ============================== SampleBuf ============================== *
 * 16-bit signed LE stereo PCM buffer @ 44.1 kHz. All sample-level
 * work is in C; Lua sees an opaque userdata that can be combined,
 * written to /dev/audio, or measured. */

#define SAMPLEBUF_MT "yw5os.audio.SampleBuf"
#define AUDIO_RATE   44100

typedef struct {
    int nframes;       /* stereo frames */
    short *data;       /* nframes * 2 shorts, LE stereo */
} SampleBuf;

static SampleBuf *push_samplebuf(lua_State *L, int nframes)
{
    SampleBuf *b = (SampleBuf *)lua_newuserdata(L, sizeof(SampleBuf));
    b->nframes = nframes;
    b->data = nframes > 0
              ? (short *)malloc((unsigned)(nframes * 2 * (int)sizeof(short)))
              : NULL;
    if (nframes > 0 && !b->data)
        luaL_error(L, "samplebuf: out of memory for %d frames", nframes);
    if (b->data) memset(b->data, 0, nframes * 2 * (int)sizeof(short));
    luaL_setmetatable(L, SAMPLEBUF_MT);
    return b;
}

static int l_sb_gc(lua_State *L)
{
    SampleBuf *b = (SampleBuf *)luaL_checkudata(L, 1, SAMPLEBUF_MT);
    if (b->data) { free(b->data); b->data = NULL; }
    return 0;
}

static int l_sb_frames(lua_State *L)
{
    SampleBuf *b = (SampleBuf *)luaL_checkudata(L, 1, SAMPLEBUF_MT);
    lua_pushinteger(L, b->nframes);
    return 1;
}

static int l_sb_ms(lua_State *L)
{
    SampleBuf *b = (SampleBuf *)luaL_checkudata(L, 1, SAMPLEBUF_MT);
    lua_pushinteger(L, (b->nframes * 1000) / AUDIO_RATE);
    return 1;
}

/* Integer sin LUT, 256 entries, scaled to ±INT16_MAX. Filled at init. */
static short sin_lut[256];

static void sin_lut_init(void)
{
    /* Taylor: sin(x) = x - x^3/6 + x^5/120 - x^7/5040 ... for x in [-π,π].
     * We fill a quarter-wave in Q15 fixed point and mirror the rest. */
    for (int i = 0; i < 256; i++) {
        /* theta in "fixed Q15": i/256 * 2π. Use integer math with a
         * Taylor on scaled input. */
        /* theta_q = i * 205887 / 256  (2π ≈ 6.2832, × 2^15 ≈ 205887) */
        long long th = (long long)i * 205887 / 256;
        /* th is theta in Q15. Reduce to [0, 2π) then to [-π, π). */
        long long two_pi_q = 205887;
        th %= two_pi_q;
        if (th > two_pi_q / 2) th -= two_pi_q;
        /* Taylor: sin(th) ≈ th - th^3/6 + th^5/120, all in Q15. */
        long long t  = th;
        long long t2 = (t * t) >> 15;
        long long t3 = (t2 * t) >> 15;
        long long t5 = (t3 * t2) >> 15;
        long long y  = t - t3 / 6 + t5 / 120;
        /* Q15 → int16. */
        long long out = y;
        if (out > 32767)  out = 32767;
        if (out < -32768) out = -32768;
        sin_lut[i] = (short)out;
    }
}

/* ============================== audio module ============================== */

#define AUDIODEV_MT "yw5os.audio.AudioDev"

typedef struct {
    int fd;
} AudioDev;

static int l_audio_open(lua_State *L)
{
    int fd = open("/dev/audio", O_WRONLY);
    if (fd < 0) return luaL_error(L, "/dev/audio: open failed");
    AudioDev *a = (AudioDev *)lua_newuserdata(L, sizeof(AudioDev));
    a->fd = fd;
    luaL_setmetatable(L, AUDIODEV_MT);
    return 1;
}

static int l_audiodev_gc(lua_State *L)
{
    AudioDev *a = (AudioDev *)luaL_checkudata(L, 1, AUDIODEV_MT);
    if (a->fd >= 0) { close(a->fd); a->fd = -1; }
    return 0;
}

static int l_audiodev_close(lua_State *L) { return l_audiodev_gc(L); }

static int l_audiodev_write(lua_State *L)
{
    AudioDev  *a = (AudioDev  *)luaL_checkudata(L, 1, AUDIODEV_MT);
    SampleBuf *b = (SampleBuf *)luaL_checkudata(L, 2, SAMPLEBUF_MT);
    if (a->fd < 0) return luaL_error(L, "audiodev: closed");
    int total = b->nframes * 2 * (int)sizeof(short);
    const char *p = (const char *)b->data;
    int done = 0;
    while (done < total) {
        int n = write(a->fd, p + done, total - done);
        if (n <= 0) break;
        done += n;
    }
    lua_pushinteger(L, done / (2 * (int)sizeof(short)));
    return 1;
}

static int l_audio_flush(lua_State *L)
{
    (void)L;
    audioflush();
    return 0;
}

static int opt_doublefield(lua_State *L, int tidx, const char *key, double deflt)
{
    lua_getfield(L, tidx, key);
    int v;
    if (lua_isnil(L, -1)) v = (int)(deflt * 1000);
    else v = (int)(lua_tonumber(L, -1) * 1000);
    lua_pop(L, 1);
    return v;   /* returns "value × 1000" as int */
}

/* audio.tone{freq=440, ms=200, vol=0.5, shape="sine"|"square"|"saw"} */
static int l_audio_tone(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    int freq = opt_intfield(L, 1, "freq", 440);
    int ms   = opt_intfield(L, 1, "ms",   200);
    int vol_x1000 = opt_doublefield(L, 1, "vol", 0.5);
    if (vol_x1000 < 0) vol_x1000 = 0;
    if (vol_x1000 > 1000) vol_x1000 = 1000;
    const char *shape = "sine";
    lua_getfield(L, 1, "shape");
    if (lua_isstring(L, -1)) shape = lua_tostring(L, -1);
    lua_pop(L, 1);

    int nframes = (AUDIO_RATE * ms) / 1000;
    SampleBuf *b = push_samplebuf(L, nframes);
    /* amplitude in int16 space = 32767 * vol */
    int amp = (32767 * vol_x1000) / 1000;
    /* phase_step in Q24: 2^24 / AUDIO_RATE per Hz */
    uint32 phase_step = ((uint32)freq << 24) / AUDIO_RATE;
    uint32 phase = 0;
    int is_sine   = (shape[0] == 's' && shape[1] == 'i');
    int is_square = (shape[0] == 's' && shape[1] == 'q');
    int is_saw    = (shape[0] == 's' && shape[1] == 'a');
    (void)is_saw;
    for (int i = 0; i < nframes; i++) {
        int v;
        if (is_sine) {
            int idx = (phase >> 16) & 0xFF;        /* 8-bit phase */
            v = (sin_lut[idx] * amp) / 32767;
        } else if (is_square) {
            v = ((phase >> 23) & 1) ? amp : -amp;
        } else {
            /* saw: phase >> 9 is 0..32767 */
            int s = (int)((phase >> 9) & 0x7FFF) - (int)0x4000;
            v = (s * amp) / 16384;
        }
        b->data[i*2    ] = (short)v;
        b->data[i*2 + 1] = (short)v;
        phase += phase_step;
    }
    return 1;
}

static int l_audio_silence(lua_State *L)
{
    int ms = (int)luaL_checkinteger(L, 1);
    int nframes = (AUDIO_RATE * ms) / 1000;
    push_samplebuf(L, nframes);
    return 1;
}

static int l_audio_noise(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    int ms = opt_intfield(L, 1, "ms", 200);
    int vol_x1000 = opt_doublefield(L, 1, "vol", 0.3);
    if (vol_x1000 < 0) vol_x1000 = 0;
    if (vol_x1000 > 1000) vol_x1000 = 1000;
    int amp = (32767 * vol_x1000) / 1000;
    int nframes = (AUDIO_RATE * ms) / 1000;
    SampleBuf *b = push_samplebuf(L, nframes);
    /* xorshift16 */
    uint16 s = 0xACE1;
    for (int i = 0; i < nframes; i++) {
        s ^= s << 7;
        s ^= s >> 9;
        s ^= s << 8;
        int v = (((int)(short)s) * amp) >> 15;
        b->data[i*2    ] = (short)v;
        b->data[i*2 + 1] = (short)v;
    }
    return 1;
}

/* audio.concat{a, b, c, ...} — concatenate N SampleBufs */
static int l_audio_concat(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    int n = (int)lua_rawlen(L, 1);
    int total = 0;
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 1, i);
        SampleBuf *x = (SampleBuf *)luaL_checkudata(L, -1, SAMPLEBUF_MT);
        total += x->nframes;
        lua_pop(L, 1);
    }
    SampleBuf *out = push_samplebuf(L, total);
    int off = 0;
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 1, i);
        SampleBuf *x = (SampleBuf *)luaL_checkudata(L, -1, SAMPLEBUF_MT);
        memcpy(out->data + off * 2, x->data, x->nframes * 2 * (int)sizeof(short));
        off += x->nframes;
        lua_pop(L, 1);
    }
    return 1;
}

/* audio.mix{a, b, c, ...} — sum-mix all buffers, saturating. Result
 * length = max of inputs. */
static int l_audio_mix(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    int n = (int)lua_rawlen(L, 1);
    int max_frames = 0;
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 1, i);
        SampleBuf *x = (SampleBuf *)luaL_checkudata(L, -1, SAMPLEBUF_MT);
        if (x->nframes > max_frames) max_frames = x->nframes;
        lua_pop(L, 1);
    }
    SampleBuf *out = push_samplebuf(L, max_frames);
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 1, i);
        SampleBuf *x = (SampleBuf *)luaL_checkudata(L, -1, SAMPLEBUF_MT);
        int lim = x->nframes * 2;
        for (int k = 0; k < lim; k++) {
            int v = (int)out->data[k] + (int)x->data[k];
            if (v >  32767) v =  32767;
            if (v < -32768) v = -32768;
            out->data[k] = (short)v;
        }
        lua_pop(L, 1);
    }
    return 1;
}

struct wav_header {
    char   riff[4];
    uint32 file_size;
    char   wave[4];
    char   fmt[4];
    uint32 fmt_size;
    uint16 format;
    uint16 channels;
    uint32 sample_rate;
    uint32 byte_rate;
    uint16 block_align;
    uint16 bits_per_sample;
};

/* audio.wav_load(path) — decode a 16-bit-PCM WAV, nearest-neighbor
 * resampled to 44.1 kHz stereo. */
static int l_audio_wav_load(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return luaL_error(L, "wav: cannot open %s", path);
    struct wav_header h;
    if (read(fd, &h, sizeof(h)) != (int)sizeof(h)) {
        close(fd); return luaL_error(L, "wav: short read");
    }
    if (h.bits_per_sample != 16 || h.format != 1) {
        close(fd); return luaL_error(L, "wav: only 16-bit PCM supported");
    }
    /* Find the 'data' chunk — may not come right after fmt. */
    uint32 data_size = 0;
    char tag[4]; uint32 sz;
    /* Start after the fmt block: h.fmt_size extra bytes may follow
     * the 16-byte std fmt chunk. */
    int skip = (int)h.fmt_size - 16;
    if (skip > 0) lseek(fd, skip, 1);
    for (;;) {
        if (read(fd, tag, 4) != 4) { close(fd); return luaL_error(L, "wav: no data"); }
        if (read(fd, &sz,  4) != 4) { close(fd); return luaL_error(L, "wav: bad chunk"); }
        if (tag[0]=='d'&&tag[1]=='a'&&tag[2]=='t'&&tag[3]=='a') { data_size = sz; break; }
        lseek(fd, sz, 1);
    }
    int in_channels = h.channels == 2 ? 2 : 1;
    int in_frames   = data_size / (in_channels * 2);
    /* resample nearest to 44.1 kHz */
    int out_frames = (int)(((long long)in_frames * AUDIO_RATE) / h.sample_rate);
    SampleBuf *out = push_samplebuf(L, out_frames);
    /* Read in chunks and index-map nearest. */
    short *src = (short *)malloc((unsigned)(in_frames * in_channels * (int)sizeof(short)));
    if (!src) { close(fd); return luaL_error(L, "wav: OOM (%d frames)", in_frames); }
    int total_bytes = in_frames * in_channels * (int)sizeof(short);
    int done = 0;
    while (done < total_bytes) {
        int n = read(fd, (char *)src + done, total_bytes - done);
        if (n <= 0) break;
        done += n;
    }
    close(fd);
    for (int i = 0; i < out_frames; i++) {
        int si = (int)(((long long)i * h.sample_rate) / AUDIO_RATE);
        if (si >= in_frames) si = in_frames - 1;
        if (in_channels == 2) {
            out->data[i*2    ] = src[si*2    ];
            out->data[i*2 + 1] = src[si*2 + 1];
        } else {
            short v = src[si];
            out->data[i*2    ] = v;
            out->data[i*2 + 1] = v;
        }
    }
    free(src);
    return 1;
}

/* ============================== registration ============================== */

static const luaL_Reg surface_methods[] = {
    {"width",          l_surf_width},
    {"height",         l_surf_height},
    {"fill",           l_surf_fill},
    {"pixel",          l_surf_pixel},
    {"get",            l_surf_get},
    {"hline",          l_surf_hline},
    {"vline",          l_surf_vline},
    {"rect",           l_surf_rect},
    {"rect_outline",   l_surf_rect_outline},
    {"line",           l_surf_line},
    {"circle",         l_surf_circle},
    {"blit",           l_surf_blit},
    {"blit_masked",    l_surf_blit_masked},
    {"text",           l_surf_text},
    {"present",        l_surf_present},
    {"vsync",          l_surf_vsync},
    {NULL, NULL}
};

static const luaL_Reg pacer_methods[] = {
    {"wait", l_pacer_wait},
    {NULL, NULL}
};

static const luaL_Reg samplebuf_methods[] = {
    {"frames", l_sb_frames},
    {"ms",     l_sb_ms},
    {NULL, NULL}
};

static const luaL_Reg audiodev_methods[] = {
    {"write", l_audiodev_write},
    {"close", l_audiodev_close},
    {NULL, NULL}
};

/* ---- kbd: raw keyboard read (for graphics-mode apps) ----
 *
 * In graphics mode the kernel TTY's cooked-mode echo writes to text
 * VRAM at 0xB8000, which is invisible while Mode 13h is active. Apps
 * that need per-character feedback (Lua REPL, on-screen prompts in
 * games, etc.) bypass the line discipline and do their own echo. */

static int l_kbd_getc(lua_State *L)
{
    int c = readraw();
    if (c < 0) lua_pushnil(L);
    else       lua_pushinteger(L, c);
    return 1;
}

static int l_kbd_peek(lua_State *L)
{
    int c = readraw_nb();
    if (c < 0) lua_pushnil(L);
    else       lua_pushinteger(L, c);
    return 1;
}

static const luaL_Reg kbd_funcs[] = {
    {"getc", l_kbd_getc},
    {"peek", l_kbd_peek},
    {NULL, NULL}
};

static const luaL_Reg vga_funcs[] = {
    {"open",          l_vga_open},
    {"surface",       l_vga_surface},
    {"rgb332",        l_vga_rgb332},
    {"pacer",         l_vga_pacer},
    {NULL, NULL}
};

static const luaL_Reg opl3_funcs[] = {
    {"reg",    l_opl3_reg},
    {"keyon",  l_opl3_keyon},
    {"keyoff", l_opl3_keyoff},
    {"voice",  l_opl3_voice},
    {"note",   l_opl3_note},
    {NULL, NULL}
};

static const luaL_Reg audio_funcs[] = {
    {"open",     l_audio_open},
    {"tone",     l_audio_tone},
    {"noise",    l_audio_noise},
    {"silence",  l_audio_silence},
    {"wav_load", l_audio_wav_load},
    {"concat",   l_audio_concat},
    {"mix",      l_audio_mix},
    {"flush",    l_audio_flush},
    {NULL, NULL}
};

static void register_mt(lua_State *L, const char *name,
                        const luaL_Reg *methods, lua_CFunction gc)
{
    luaL_newmetatable(L, name);
    if (gc) {
        lua_pushcfunction(L, gc);
        lua_setfield(L, -2, "__gc");
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    luaL_setfuncs(L, methods, 0);
    lua_pop(L, 1);
}

int luaopen_yw5os(lua_State *L)
{
    /* one-time init */
    midi_table_init();
    sin_lut_init();

    register_mt(L, SURFACE_MT,   surface_methods,    l_surf_gc);
    register_mt(L, PACER_MT,     pacer_methods,      NULL);
    register_mt(L, SAMPLEBUF_MT, samplebuf_methods,  l_sb_gc);
    register_mt(L, AUDIODEV_MT,  audiodev_methods,   l_audiodev_gc);

    /* yw5os = { vga = {...}, opl3 = {...}, audio = {...} } */
    lua_newtable(L);

    luaL_newlib(L, vga_funcs);
    lua_setfield(L, -2, "vga");

    luaL_newlib(L, opl3_funcs);
    lua_setfield(L, -2, "opl3");

    luaL_newlib(L, audio_funcs);
    lua_setfield(L, -2, "audio");

    luaL_newlib(L, kbd_funcs);
    lua_setfield(L, -2, "kbd");

    return 1;
}

/* Auto-open hook called from lua.c pmain via luai_openlibs macro. */
void luai_openlibs_yw5os(lua_State *L)
{
    luaL_openselectedlibs(L, ~0, 0);
    luaL_requiref(L, "yw5os", luaopen_yw5os, /*glb=*/1);
    lua_pop(L, 1);
}
