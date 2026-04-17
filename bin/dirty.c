/*
 * dirty.c - Tile-based dirty-rectangle tracker (see dirty.h).
 */

#include "dirty.h"

void dirty_init(dirty_grid *g, int fb_w, int fb_h, int tile_size, int nbuffers)
{
    g->tile_w = tile_size;
    g->tile_h = tile_size;
    g->cols   = (fb_w + tile_size - 1) / tile_size;
    g->rows   = (fb_h + tile_size - 1) / tile_size;
    g->nbuffers = nbuffers;
    if (g->nbuffers > DIRTY_MAX_BUFFERS)
        g->nbuffers = DIRTY_MAX_BUFFERS;
    if (g->cols * g->rows > DIRTY_MAX_TILES) {
        /* Refuse silently -- tile size too small for the screen. */
        g->cols = g->rows = 0;
        return;
    }
    for (int b = 0; b < g->nbuffers; b++)
        for (int i = 0; i < g->cols * g->rows; i++)
            g->map[b][i] = 0;
}

void dirty_mark(dirty_grid *g, int x, int y, int w, int h)
{
    if (g->cols == 0)
        return;
    int x0 = x / g->tile_w;
    int y0 = y / g->tile_h;
    int x1 = (x + w + g->tile_w - 1) / g->tile_w;   /* exclusive */
    int y1 = (y + h + g->tile_h - 1) / g->tile_h;   /* exclusive */
    if (x0 < 0)        x0 = 0;
    if (y0 < 0)        y0 = 0;
    if (x1 > g->cols)  x1 = g->cols;
    if (y1 > g->rows)  y1 = g->rows;
    for (int b = 0; b < g->nbuffers; b++) {
        for (int j = y0; j < y1; j++) {
            unsigned char *row = &g->map[b][j * g->cols];
            for (int i = x0; i < x1; i++)
                row[i] = 1;
        }
    }
}

void dirty_repaint(dirty_grid *g, int buf, dirty_cb cb, void *arg)
{
    if (buf < 0 || buf >= g->nbuffers || g->cols == 0)
        return;
    for (int j = 0; j < g->rows; j++) {
        unsigned char *row = &g->map[buf][j * g->cols];
        for (int i = 0; i < g->cols; i++) {
            if (row[i]) {
                cb(arg, i * g->tile_w, j * g->tile_h, g->tile_w, g->tile_h);
                row[i] = 0;
            }
        }
    }
}

void dirty_clear(dirty_grid *g, int buf)
{
    if (buf < 0 || buf >= g->nbuffers)
        return;
    for (int i = 0; i < g->cols * g->rows; i++)
        g->map[buf][i] = 0;
}

void dirty_mark_all(dirty_grid *g)
{
    for (int b = 0; b < g->nbuffers; b++)
        for (int i = 0; i < g->cols * g->rows; i++)
            g->map[b][i] = 1;
}
