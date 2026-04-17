/*
 * dirty.h - Reusable tile-based dirty-rectangle tracker for
 *           double-buffered framebuffers.
 *
 * Designed to work with N independently-retained buffers (typical case
 * is N=2, front + back). The model:
 *
 *   - The screen is divided into a fixed grid of tiles.
 *   - Each tracked buffer has its own dirty bitmap.
 *   - dirty_mark(x, y, w, h) marks every tile the rectangle overlaps,
 *     in EVERY buffer's bitmap. This is correct because each buffer
 *     will eventually need to repaint that area (its current contents
 *     are stale w.r.t. whatever drawing the caller is about to do).
 *   - dirty_repaint(buf, cb, arg) walks buffer `buf`'s bitmap and
 *     calls cb() once per dirty tile, then clears that buffer's bits.
 *     The callback typically blits a tile-sized chunk of background
 *     into the back buffer at the given pixel coordinates.
 *
 * Standalone usage pattern (per frame):
 *
 *      fb = current_back_buffer();
 *      dirty_repaint(&dirty, current_buf_idx, blit_bg, fb);
 *      draw_sprite_at(fb, x, y);
 *      dirty_mark(&dirty, x - margin, y - margin, w + 2*margin, h + 2*margin);
 *      flip();
 *
 * The tracker is allocation-free: storage is sized at compile time via
 * the macros below. Tune them up if you need more buffers/tiles.
 */
#pragma once

#define DIRTY_MAX_BUFFERS 4
#define DIRTY_MAX_TILES   2048   /* enough for 1024x768 / 32-px tiles */

typedef struct dirty_grid {
    int tile_w, tile_h;          /* tile size in pixels                      */
    int cols, rows;              /* grid dimensions in tiles                 */
    int nbuffers;                /* number of buffers being tracked          */
    /* map[buf][row*cols + col] != 0 if that tile needs repainting in `buf`  */
    unsigned char map[DIRTY_MAX_BUFFERS][DIRTY_MAX_TILES];
} dirty_grid;

/* Callback signature for dirty_repaint. Coordinates are pixel-space and
 * always tile-aligned (caller is responsible for clipping if its source
 * doesn't fully cover the tile). */
typedef void (*dirty_cb)(void *arg, int px, int py, int pw, int ph);

/* Initialise. fb_w/fb_h are screen dimensions in pixels; tile_size is
 * the side length of one tile (square); nbuffers is how many distinct
 * back buffers exist (1 for single-buffered, 2 for typical front/back). */
void dirty_init(dirty_grid *g, int fb_w, int fb_h, int tile_size, int nbuffers);

/* Mark a rectangle dirty in EVERY buffer. */
void dirty_mark(dirty_grid *g, int x, int y, int w, int h);

/* Walk buffer `buf`'s dirty list, calling cb() for each dirty tile,
 * then clear that buffer's bitmap. */
void dirty_repaint(dirty_grid *g, int buf, dirty_cb cb, void *arg);

/* Clear one buffer's dirty bits without painting (rare). */
void dirty_clear(dirty_grid *g, int buf);

/* Mark every tile in every buffer dirty (e.g. after a full screen change). */
void dirty_mark_all(dirty_grid *g);
