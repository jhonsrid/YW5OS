/*
 * edit - Full-screen text editor in the style of MS-DOS EDIT.
 *
 * Usage:  edit [file ...]
 *
 * Keyboard:
 *   Alt / ESC       Activate menu bar
 *   Alt-F/E/S/W/H   Open menu directly
 *   Ctrl-O          Open file
 *   Ctrl-S          Save
 *   Ctrl-Q          Quit
 *   Ctrl-B          Begin mark (block select)
 *   Ctrl-X          Cut marked block
 *   Ctrl-C          Copy marked block
 *   Ctrl-V          Paste
 *   Ctrl-K          Cut current line (no mark needed)
 *   Ctrl-F          Find
 *   Ctrl-G          Go to line
 *   Arrows/PgUp/PgDn/Home/End  Navigation
 *
 * Long lines are always word-wrapped at the window width (preferring
 * word boundaries; unbreakable runs are hard-broken).
 */

#include "ulib.h"
#include "tui.h"

/* ---- Configuration ---- */

#define MAX_LINES    4096
#define MAX_LINE_LEN 512
#define MAX_WINDOWS  16
#define EDIT_ROWS    (TUI_ROWS - 2)
#define EDIT_COLS    TUI_COLS
#define FNAME_MAX    25

/* Menu item IDs. */
enum {
    ID_NEW = 1, ID_OPEN, ID_SAVE, ID_SAVEAS, ID_EXIT,
    ID_MARK, ID_CUT, ID_COPY, ID_PASTE, ID_CUTLINE,
    ID_FIND, ID_FINDNEXT, ID_GOTO,
    ID_WIN_NEXT, ID_WIN_PREV, ID_WIN_CLOSE,
    ID_WIN_BASE = 100,
    ID_HELP = 200,
};

/* ---- Per-window state ---- */

struct window {
    char *lines[MAX_LINES];
    int   nlines;
    int   cx, cy;
    int   scroll_y;
    int   modified;
    char  filename[256];
    /* Mark (block selection). */
    int   mark_active;
    int   mark_sy, mark_sx;  /* start of mark */
};

static struct window wins[MAX_WINDOWS];
static int nwins;
static int cur_win;

/* Clipboard (shared across windows). */
static char *clip[MAX_LINES];
static int   nclip;

/* Search state (shared). */
static char find_str[128];

/* Redraw control: dirty_from..dirty_to are doc lines that need
   redrawing. -1 means nothing dirty (cursor-only update).
   Setting dirty_from=0, dirty_to=MAX_LINES means full redraw. */
static int dirty_from, dirty_to;

/* Bumped whenever document text may have changed so the word-wrap
 * caches below can be invalidated. */
static int wrap_gen;

static void dirty_all(void)   { dirty_from = 0; dirty_to = MAX_LINES; wrap_gen++; }
static void dirty_none(void)  { dirty_from = -1; dirty_to = -1; }
static void dirty_line(int y) {
    if (dirty_from < 0) { dirty_from = y; dirty_to = y; }
    else { if (y < dirty_from) dirty_from = y; if (y > dirty_to) dirty_to = y; }
    wrap_gen++;
}
static void dirty_from_line(int y) {
    dirty_line(y);
    dirty_to = MAX_LINES;
}

/* ---- Accessors for current window ---- */

#define W       (&wins[cur_win])
#define LINES   (W->lines)
#define NLINES  (W->nlines)
#define CX      (W->cx)
#define CY      (W->cy)

/* ---- Line management ---- */

static char *line_new(const char *s)
{
    char *p = malloc(MAX_LINE_LEN);
    if (!p) return 0;
    if (s) {
        int n = strlen(s);
        if (n >= MAX_LINE_LEN) n = MAX_LINE_LEN - 1;
        memmove(p, s, n);
        p[n] = 0;
    } else {
        p[0] = 0;
    }
    return p;
}

static void clip_clear(void)
{
    for (int i = 0; i < nclip; i++)
        if (clip[i]) free(clip[i]);
    nclip = 0;
}

static void insert_line(int at, const char *s)
{
    if (NLINES >= MAX_LINES) return;
    for (int i = NLINES; i > at; i--)
        LINES[i] = LINES[i - 1];
    LINES[at] = line_new(s);
    NLINES++;
}

static void delete_line(int at)
{
    if (NLINES <= 1) return;
    if (LINES[at]) free(LINES[at]);
    for (int i = at; i < NLINES - 1; i++)
        LINES[i] = LINES[i + 1];
    LINES[NLINES - 1] = 0;
    NLINES--;
}

/* ---- Mark helpers ---- */

/* Get mark range normalised so r1:c1 <= r2:c2. */
static void mark_range(int *r1, int *c1, int *r2, int *c2)
{
    int sy = W->mark_sy, sx = W->mark_sx;
    int ey = CY, ex = CX;
    if (sy > ey || (sy == ey && sx > ex)) {
        *r1 = ey; *c1 = ex; *r2 = sy; *c2 = sx;
    } else {
        *r1 = sy; *c1 = sx; *r2 = ey; *c2 = ex;
    }
}

/* ---- File I/O ---- */

static int load_file_into(struct window *w, const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;

    for (int i = 0; i < w->nlines; i++)
        if (w->lines[i]) free(w->lines[i]);
    w->nlines = 0;

    char buf[512];
    char linebuf[MAX_LINE_LEN];
    int lpos = 0;
    int n;

    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; i++) {
            if (buf[i] == '\n' || buf[i] == '\r') {
                linebuf[lpos] = 0;
                if (w->nlines < MAX_LINES)
                    w->lines[w->nlines++] = line_new(linebuf);
                lpos = 0;
                if (buf[i] == '\r' && i + 1 < n && buf[i + 1] == '\n')
                    i++;
            } else {
                if (lpos < MAX_LINE_LEN - 1)
                    linebuf[lpos++] = buf[i];
            }
        }
    }
    if (lpos > 0 || w->nlines == 0) {
        linebuf[lpos] = 0;
        if (w->nlines < MAX_LINES)
            w->lines[w->nlines++] = line_new(linebuf);
    }

    close(fd);
    w->cx = w->cy = w->scroll_y = 0;
    w->modified = 0;
    w->mark_active = 0;
    return 0;
}

static int save_file(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREATE | O_TRUNC);
    if (fd < 0) return -1;

    char buf[4096];
    int bpos = 0;

    for (int i = 0; i < NLINES; i++) {
        int len = strlen(LINES[i]);
        /* Flush if this line + newline won't fit. */
        if (bpos + len + 1 > (int)sizeof(buf)) {
            if (bpos > 0) { write(fd, buf, bpos); bpos = 0; }
            /* If single line is bigger than buffer, write directly. */
            if (len + 1 > (int)sizeof(buf)) {
                write(fd, LINES[i], len);
                write(fd, "\n", 1);
                continue;
            }
        }
        memmove(buf + bpos, LINES[i], len);
        bpos += len;
        buf[bpos++] = '\n';
    }
    if (bpos > 0)
        write(fd, buf, bpos);

    close(fd);
    W->modified = 0;
    return 0;
}

/* ---- Word wrap (always on) ----
 *
 * Document lines longer than the window width are broken into display
 * chunks. A chunk ends at the last whitespace within the window when
 * possible; unbreakable runs are hard-broken. Elided leading
 * whitespace on continuation chunks is not drawn.
 */

/* Worst case a chunk advances 2 doc columns (a single space then a
 * long run), so this bounds the number of chunks per line. */
#define MAX_CHUNKS ((MAX_LINE_LEN - 1) / 2 + 1)

static int wc_nc[MAX_LINES];          /* cached chunk counts */
static int wc_line = -1;              /* line whose chunks are cached */
static int wc_line_gen = -1;
static int wc_n;
static int wc_starts[MAX_CHUNKS];     /* wc_starts[wc_n] == -1 */

/* Prefix-sum cache: wc_row[y] is the display row of doc line y.
 * Valid for indices [0, wc_row_valid). Invalidated by wrap_gen changes. */
static int wc_row[MAX_LINES + 1];
static int wc_row_valid;
static int wc_row_gen = -1;

static int is_wrap_space(char c)
{
    return c == ' ' || c == '\t';
}

/* Fill the per-line chunk-start cache for doc line y. */
static void wrap_line(int y)
{
    if (wc_line == y && wc_line_gen == wrap_gen)
        return;
    const char *line = LINES[y];
    int len = strlen(line);
    int pos = 0, d = 0;
    wc_starts[d++] = 0;
    while (len - pos > EDIT_COLS) {
        int br = -1;
        for (int c = pos + EDIT_COLS - 1; c > pos; c--)
            if (is_wrap_space(line[c])) { br = c; break; }
        if (br < 0)
            pos += EDIT_COLS;
        else
            pos = br;
        while (pos < len && is_wrap_space(line[pos]))
            pos++;
        if (pos >= len)
            break;
        wc_starts[d++] = pos;
    }
    wc_starts[d] = -1;
    wc_n = d;
    wc_line = y;
    wc_line_gen = wrap_gen;
    wc_nc[y] = d;
}

static int line_nchunks(int y)
{
    wrap_line(y);
    return wc_nc[y];
}

/* First doc column of chunk d of line y. */
static int chunk_start(int y, int d)
{
    wrap_line(y);
    return wc_starts[d];
}

/* Chunk index containing doc column c on line y. */
static int chunk_of_col(int y, int c)
{
    wrap_line(y);
    int d = 0;
    while (d + 1 < wc_n && wc_starts[d + 1] <= c)
        d++;
    return d;
}

/* One past the last visible doc column of chunk d (trailing spaces
 * elided at the wrap point are not visible). */
static int chunk_end(int y, int d)
{
    wrap_line(y);
    int end = (d + 1 < wc_n) ? wc_starts[d + 1] : (int)strlen(LINES[y]);
    while (end > wc_starts[d] && is_wrap_space(LINES[y][end - 1]))
        end--;
    return end;
}

/* Display-row offset of doc line y (sum of wrapped rows above it).
 * Uses a lazily-built prefix-sum cache; invalidated when wrap_gen changes. */
static int disp_row_of_line(int y)
{
    if (wc_row_gen != wrap_gen) {
        wc_row[0] = 0;
        wc_row_gen = wrap_gen;
        wc_row_valid = 0;
    }
    while (wc_row_valid < y) {
        wc_row[wc_row_valid + 1] = wc_row[wc_row_valid]
                                   + line_nchunks(wc_row_valid);
        wc_row_valid++;
    }
    return wc_row[y];
}

/* Move the cursor to the start of display row dr (clamped). */
static void cursor_to_disp_row(int dr)
{
    int total = 0;
    for (int i = 0; i < NLINES; i++)
        total += line_nchunks(i);
    if (dr < 0)
        dr = 0;
    if (dr >= total)
        dr = total - 1;
    for (int y = 0; y < NLINES; y++) {
        int n = line_nchunks(y);
        if (dr < n) {
            wrap_line(y);
            CY = y;
            CX = wc_starts[dr];
            return;
        }
        dr -= n;
    }
}

/* ---- Drawing ---- */

static void draw_status(void)
{
    const char *fname = W->filename[0] ? W->filename : "[untitled]";
    int flen = strlen(fname);
    char fdisp[FNAME_MAX + 4];
    if (flen > FNAME_MAX) {
        memmove(fdisp, fname, FNAME_MAX);
        fdisp[FNAME_MAX] = '.';
        fdisp[FNAME_MAX + 1] = '.';
        fdisp[FNAME_MAX + 2] = '.';
        fdisp[FNAME_MAX + 3] = 0;
    } else {
        memmove(fdisp, fname, flen + 1);
    }

    char status[TUI_COLS + 1];
    snprintf(status, sizeof(status),
             " %s%s  Ln %d, Col %d  [%d/%d]%s",
             fdisp,
             W->modified ? " *" : "",
             CY + 1, CX + 1,
             cur_win + 1, nwins,
             W->mark_active ? "  MARK" : "");
    tui_status(status, TUI_BLACK, TUI_CYAN);
}

static void draw_chunk_r(int screen_row, int y, int d,
                         int mr1, int mc1, int mr2, int mc2)
{
    tui_goto(screen_row, 0);

    const char *line = LINES[y];
    int len = strlen(line);
    int start = chunk_start(y, d);
    int end = chunk_end(y, d);

    /* Determine the marked column range on this row. */
    int ms = -1, me = -1;  /* mark start/end columns on this row */
    if (W->mark_active) {
        if (y > mr1 && y < mr2) {
            ms = 0; me = len;
        } else if (y == mr1 && y == mr2) {
            ms = mc1; me = mc2;
        } else if (y == mr1) {
            ms = mc1; me = len;
        } else if (y == mr2) {
            ms = 0; me = mc2;
        }
    }

    int prev_marked = -1;
    for (int col = 0; col < EDIT_COLS; col++) {
        int idx = start + col;
        if (idx >= end)
            break;
        int marked = (ms >= 0 && idx >= ms && idx < me);
        if (marked != prev_marked) {
            if (marked)
                tui_color(TUI_WHITE, TUI_BLACK, 1);
            else
                tui_color(TUI_WHITE, TUI_BLUE, 0);
            prev_marked = marked;
        }
        tui_putc(line[idx]);
    }
    tui_color(TUI_WHITE, TUI_BLUE, 0);
    tui_clrtoeol();
}

static void menubar(void);

static int menubar_drawn;

static void draw_text(void)
{
    int mr1 = 0, mc1 = 0, mr2 = 0, mc2 = 0;
    if (W->mark_active)
        mark_range(&mr1, &mc1, &mr2, &mc2);

    /* Find the (doc line, chunk) at the top of the visible window. */
    int dr = W->scroll_y;
    int y = 0, d = 0;
    for (; y < NLINES; y++) {
        int n = line_nchunks(y);
        if (dr < n) { d = dr; break; }
        dr -= n;
    }

    for (int r = 0; r < EDIT_ROWS; r++) {
        if (y < NLINES)
            draw_chunk_r(r + 1, y, d, mr1, mc1, mr2, mc2);
        else {
            tui_goto(r + 1, 0);
            tui_color(TUI_CYAN, TUI_BLUE, 0);
            tui_putc('~');
            tui_color(TUI_WHITE, TUI_BLUE, 0);
            tui_clrtoeol();
        }
        if (y < NLINES) {
            d++;
            if (d >= line_nchunks(y)) {
                d = 0;
                y++;
            }
        }
    }
}

static void draw_all(void)
{
    if (!menubar_drawn) {
        menubar();
        menubar_drawn = 1;
    }
    draw_text();
    draw_status();
}

static void ensure_visible(void)
{
    int dr = disp_row_of_line(CY) + chunk_of_col(CY, CX);
    if (dr < W->scroll_y)
        W->scroll_y = dr;
    if (dr >= W->scroll_y + EDIT_ROWS)
        W->scroll_y = dr - EDIT_ROWS + 1;
}

static void place_cursor(void)
{
    int d = chunk_of_col(CY, CX);
    int dr = disp_row_of_line(CY) + d;
    int col = CX - chunk_start(CY, d);  /* chunk_start restores cache for CY */
    if (col < 0)
        col = 0;
    if (col >= EDIT_COLS)
        col = EDIT_COLS - 1;
    tui_show_cursor();
    tui_goto(1 + dr - W->scroll_y, col);
}

/* ---- Menu definitions ---- */

static struct tui_menu_item file_items[] = {
    { "&New",        "Ctrl-N", ID_NEW },
    { "&Open...",    "Ctrl-O", ID_OPEN },
    { "&Save",       "Ctrl-S", ID_SAVE },
    { "Save &As...", 0,        ID_SAVEAS },
    { 0, 0, 0 },
    { "E&xit",       "Ctrl-Q", ID_EXIT },
};

static struct tui_menu_item edit_items[] = {
    { "&Mark",       "Ctrl-B", ID_MARK },
    { "Cu&t",        "Ctrl-X", ID_CUT },
    { "&Copy",       "Ctrl-C", ID_COPY },
    { "&Paste",      "Ctrl-V", ID_PASTE },
    { 0, 0, 0 },
    { "Cut &line",   "Ctrl-K", ID_CUTLINE },
};

static struct tui_menu_item search_items[] = {
    { "&Find...",       "Ctrl-F", ID_FIND },
    { "Find &next",     "F3",     ID_FINDNEXT },
    { 0, 0, 0 },
    { "&Go to line...", "Ctrl-G", ID_GOTO },
};

static struct tui_menu_item win_items[MAX_WINDOWS + 4];
static int win_nitems;

static void build_win_menu(void)
{
    int n = 0;
    win_items[n++] = (struct tui_menu_item){ "Next window", 0, ID_WIN_NEXT };
    win_items[n++] = (struct tui_menu_item){ "Previous",    0, ID_WIN_PREV };
    win_items[n++] = (struct tui_menu_item){ "Close",       0, ID_WIN_CLOSE };
    win_items[n++] = (struct tui_menu_item){ 0, 0, 0 };
    for (int i = 0; i < nwins; i++) {
        static char labels[MAX_WINDOWS][32];
        const char *fn = wins[i].filename[0] ? wins[i].filename : "[untitled]";
        int flen = strlen(fn);
        if (flen > 20) {
            memmove(labels[i], fn, 20);
            labels[i][20] = '.'; labels[i][21] = '.'; labels[i][22] = '.'; labels[i][23] = 0;
        } else {
            memmove(labels[i], fn, flen + 1);
        }
        if (wins[i].modified) {
            int l = strlen(labels[i]);
            if (l < 30) { labels[i][l] = ' '; labels[i][l+1] = '*'; labels[i][l+2] = 0; }
        }
        win_items[n++] = (struct tui_menu_item){ labels[i], 0, ID_WIN_BASE + i };
    }
    win_nitems = n;
}

static struct tui_menu_item help_items[] = {
    { "Help...",  "F1",  ID_HELP },
};

static struct tui_menu menus[5];
static int nmenus;

static void build_menus(void)
{
    build_win_menu();
    nmenus = 0;
    menus[nmenus++] = (struct tui_menu){ "File",   file_items,   6 };
    menus[nmenus++] = (struct tui_menu){ "Edit",   edit_items,   6 };
    menus[nmenus++] = (struct tui_menu){ "Search", search_items, 4 };
    menus[nmenus++] = (struct tui_menu){ "Window", win_items,    win_nitems };
    menus[nmenus++] = (struct tui_menu){ "Help",   help_items,   1 };
}

static void menubar(void)
{
    build_menus();
    tui_menubar_draw(menus, nmenus, TUI_BLACK, TUI_WHITE);
}

/* ---- Edit operations ---- */

/* Copy the marked block into the clipboard. */
static void mark_to_clip(void)
{
    if (!W->mark_active) return;
    clip_clear();
    int r1, c1, r2, c2;
    mark_range(&r1, &c1, &r2, &c2);

    if (r1 == r2) {
        /* Single-line selection. */
        int len = c2 - c1;
        char *p = malloc(len + 1);
        if (p) {
            memmove(p, LINES[r1] + c1, len);
            p[len] = 0;
            clip[nclip++] = p;
        }
    } else {
        /* Multi-line: first partial, middle full, last partial. */
        /* First line from c1 to end. */
        clip[nclip++] = line_new(LINES[r1] + c1);
        /* Middle lines in full. */
        for (int y = r1 + 1; y < r2 && nclip < MAX_LINES; y++)
            clip[nclip++] = line_new(LINES[y]);
        /* Last line from start to c2. */
        if (nclip < MAX_LINES) {
            int len = c2;
            char *p = malloc(len + 1);
            if (p) {
                memmove(p, LINES[r2], len);
                p[len] = 0;
                clip[nclip++] = p;
            }
        }
    }
}

/* Delete the marked block from the document. */
static void mark_delete(void)
{
    if (!W->mark_active) return;
    int r1, c1, r2, c2;
    mark_range(&r1, &c1, &r2, &c2);

    if (r1 == r2) {
        /* Single line: remove chars c1..c2. */
        char *line = LINES[r1];
        memmove(line + c1, line + c2, strlen(line + c2) + 1);
    } else {
        /* Stitch first line prefix + last line suffix. */
        char tmp[MAX_LINE_LEN];
        int plen = c1;
        memmove(tmp, LINES[r1], plen);
        int slen = strlen(LINES[r2] + c2);
        memmove(tmp + plen, LINES[r2] + c2, slen);
        tmp[plen + slen] = 0;

        /* Delete lines r1+1 .. r2. */
        for (int y = r2; y > r1; y--) {
            if (LINES[y]) free(LINES[y]);
            for (int i = y; i < NLINES - 1; i++)
                LINES[i] = LINES[i + 1];
            LINES[NLINES - 1] = 0;
            NLINES--;
        }
        /* Replace r1 with stitched content. */
        free(LINES[r1]);
        LINES[r1] = line_new(tmp);
    }

    CY = r1;
    CX = c1;
    W->mark_active = 0;
    W->modified = 1;
}

static void op_mark(void)
{
    W->mark_active = 1;
    W->mark_sy = CY;
    W->mark_sx = CX;
}

static void op_cut(void)
{
    if (!W->mark_active) return;
    mark_to_clip();
    mark_delete();
}

static void op_copy(void)
{
    if (!W->mark_active) return;
    mark_to_clip();
    W->mark_active = 0;
}

static void op_paste(void)
{
    if (nclip == 0) return;
    W->mark_active = 0;

    if (nclip == 1) {
        /* Insert text at cursor position in current line. */
        char *line = LINES[CY];
        int clen = strlen(clip[0]);
        int llen = strlen(line);
        if (llen + clen < MAX_LINE_LEN - 1) {
            memmove(line + CX + clen, line + CX, llen - CX + 1);
            memmove(line + CX, clip[0], clen);
            CX += clen;
            W->modified = 1;
        }
    } else {
        /* Multi-line paste: split current line, insert clip lines. */
        char *line = LINES[CY];
        char *tail = line_new(line + CX);
        line[CX] = 0;

        /* Append first clip to current line. */
        int llen = strlen(line);
        int clen = strlen(clip[0]);
        if (llen + clen < MAX_LINE_LEN - 1) {
            memmove(line + llen, clip[0], clen + 1);
        }

        /* Insert middle clip lines. */
        for (int i = 1; i < nclip - 1; i++)
            insert_line(CY + i, clip[i]);

        /* Insert last clip line + tail. */
        int last = nclip - 1;
        char tmp[MAX_LINE_LEN];
        int ll = strlen(clip[last]);
        memmove(tmp, clip[last], ll);
        int tl = strlen(tail);
        if (ll + tl < MAX_LINE_LEN - 1)
            memmove(tmp + ll, tail, tl + 1);
        else
            tmp[ll] = 0;
        insert_line(CY + nclip - 1, tmp);

        CY += nclip - 1;
        CX = ll;
        free(tail);
        W->modified = 1;
    }
}

static void op_cut_line(void)
{
    if (CY >= NLINES) return;
    clip_clear();
    clip[0] = line_new(LINES[CY]);
    nclip = 1;
    if (NLINES > 1) {
        delete_line(CY);
        if (CY >= NLINES) CY = NLINES - 1;
    } else {
        LINES[0][0] = 0;
        CX = 0;
    }
    W->mark_active = 0;
    W->modified = 1;
}

static void op_find(void)
{
    char buf[128];
    memmove(buf, find_str, sizeof(buf));
    if (!tui_input(10, 10, 40, "Find", buf, sizeof(buf),
                   TUI_BLACK, TUI_WHITE))
        return;
    memmove(find_str, buf, sizeof(find_str));
    for (int y = CY; y < NLINES; y++) {
        const char *p = strstr(LINES[y] + (y == CY ? CX + 1 : 0), find_str);
        if (p) {
            CY = y;
            CX = (int)(p - LINES[y]);
            return;
        }
    }
    tui_msgbox("Find", "Not found", TUI_BLACK, TUI_WHITE);
}

static void op_find_next(void)
{
    if (!find_str[0]) { op_find(); return; }
    for (int y = CY; y < NLINES; y++) {
        const char *p = strstr(LINES[y] + (y == CY ? CX + 1 : 0), find_str);
        if (p) {
            CY = y;
            CX = (int)(p - LINES[y]);
            return;
        }
    }
    tui_msgbox("Find", "Not found", TUI_BLACK, TUI_WHITE);
}

static void op_goto_line(void)
{
    char buf[16] = "";
    if (!tui_input(10, 20, 30, "Go to line", buf, sizeof(buf),
                   TUI_BLACK, TUI_WHITE))
        return;
    int line = atoi(buf);
    if (line < 1) line = 1;
    if (line > NLINES) line = NLINES;
    CY = line - 1;
    CX = 0;
}

static void op_save(void);

static int ask_save(void)
{
    if (!W->modified) return 1;
    static const char *btns[] = { "Save", "Discard", "Cancel", 0 };
    char msg[64];
    if (W->filename[0])
        snprintf(msg, sizeof(msg), "%s has been modified.", W->filename);
    else
        snprintf(msg, sizeof(msg), "File has been modified.");
    int r = tui_askbox("Unsaved changes",
                       msg,
                       btns, 2,
                       TUI_BLACK, TUI_WHITE);
    if (r == 0) { op_save(); return 1; }
    if (r == 1) return 1;
    return 0;
}

static void op_new(void)
{
    if (nwins >= MAX_WINDOWS) {
        tui_msgbox("Error", "Too many windows", TUI_BLACK, TUI_WHITE);
        return;
    }
    int idx = nwins++;
    memset(&wins[idx], 0, sizeof(wins[idx]));
    wins[idx].nlines = 1;
    wins[idx].lines[0] = line_new("");
    cur_win = idx;
}

static void op_open(void)
{
    char buf[256] = "";
    if (!tui_input(10, 10, 50, "Open file", buf, sizeof(buf),
                   TUI_BLACK, TUI_WHITE))
        return;

    if (nwins >= MAX_WINDOWS) {
        tui_msgbox("Error", "Too many windows", TUI_BLACK, TUI_WHITE);
        return;
    }
    int idx = nwins++;
    memset(&wins[idx], 0, sizeof(wins[idx]));
    wins[idx].nlines = 0;
    if (load_file_into(&wins[idx], buf) < 0) {
        nwins--;
        tui_msgbox("Error", "Cannot open file", TUI_BLACK, TUI_WHITE);
        return;
    }
    int n = strlen(buf);
    if (n >= (int)sizeof(wins[idx].filename)) n = sizeof(wins[idx].filename) - 1;
    memmove(wins[idx].filename, buf, n);
    wins[idx].filename[n] = 0;
    cur_win = idx;
}

static void op_save(void)
{
    if (!W->filename[0]) {
        char buf[256] = "";
        if (!tui_input(10, 10, 50, "Save as", buf, sizeof(buf),
                       TUI_BLACK, TUI_WHITE))
            return;
        memmove(W->filename, buf, sizeof(W->filename));
    }
    if (save_file(W->filename) < 0)
        tui_msgbox("Error", "Cannot save file", TUI_BLACK, TUI_WHITE);
}

static void op_saveas(void)
{
    char buf[256];
    memmove(buf, W->filename, sizeof(buf));
    if (!tui_input(10, 10, 50, "Save as", buf, sizeof(buf),
                   TUI_BLACK, TUI_WHITE))
        return;
    memmove(W->filename, buf, sizeof(W->filename));
    if (save_file(W->filename) < 0)
        tui_msgbox("Error", "Cannot save file", TUI_BLACK, TUI_WHITE);
}

static void op_win_close(void)
{
    if (!ask_save()) return;
    for (int i = 0; i < NLINES; i++)
        if (LINES[i]) free(LINES[i]);
    for (int i = cur_win; i < nwins - 1; i++)
        wins[i] = wins[i + 1];
    nwins--;
    if (nwins == 0) {
        tui_end();
        exit(0);
    }
    if (cur_win >= nwins) cur_win = nwins - 1;
}

static void op_help(void)
{
    if (nwins >= MAX_WINDOWS) {
        tui_msgbox("Error", "Too many windows", TUI_BLACK, TUI_WHITE);
        return;
    }
    int idx = nwins++;
    memset(&wins[idx], 0, sizeof(wins[idx]));
    wins[idx].nlines = 0;
    if (load_file_into(&wins[idx], "/docs/EDITOR.md") < 0) {
        nwins--;
        tui_msgbox("Error", "Cannot open /docs/EDITOR.md", TUI_BLACK, TUI_WHITE);
        return;
    }
    memmove(wins[idx].filename, "/docs/EDITOR.md", 16);
    cur_win = idx;
}

static void handle_menu(int id)
{
    if (id >= ID_WIN_BASE && id < ID_WIN_BASE + nwins) {
        cur_win = id - ID_WIN_BASE;
        return;
    }
    switch (id) {
    case ID_NEW:       op_new(); break;
    case ID_OPEN:      op_open(); break;
    case ID_SAVE:      op_save(); break;
    case ID_SAVEAS:    op_saveas(); break;
    case ID_EXIT:
        for (int i = 0; i < nwins; i++) {
            cur_win = i;
            if (!ask_save()) return;
        }
        tui_end();
        exit(0);
        break;
    case ID_MARK:      op_mark(); break;
    case ID_CUT:       op_cut(); break;
    case ID_COPY:      op_copy(); break;
    case ID_PASTE:     op_paste(); break;
    case ID_CUTLINE:   op_cut_line(); break;
    case ID_FIND:      op_find(); break;
    case ID_FINDNEXT:  op_find_next(); break;
    case ID_GOTO:      op_goto_line(); break;
    case ID_WIN_NEXT:  cur_win = (cur_win + 1) % nwins; break;
    case ID_WIN_PREV:  cur_win = (cur_win + nwins - 1) % nwins; break;
    case ID_WIN_CLOSE: op_win_close(); break;
    case ID_HELP:      op_help(); break;
    }
}

static int menu_for_letter(int ch)
{
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    for (int i = 0; i < nmenus; i++)
        if (menus[i].title[0] == ch)
            return i;
    return -1;
}

static void run_menu(int start)
{
    build_menus();
    int id = tui_menu_run(menus, nmenus, start,
                          TUI_BLACK, TUI_WHITE,
                          TUI_BLACK, TUI_WHITE,
                          TUI_WHITE, TUI_BLACK,
                          draw_all);
    menubar_drawn = 0;
    if (id > 0) handle_menu(id);
}

/* ---- Main loop ---- */

int main(int argc, char **argv)
{
    nwins = 1;
    cur_win = 0;
    memset(&wins[0], 0, sizeof(wins[0]));
    wins[0].nlines = 1;
    wins[0].lines[0] = line_new("");

    if (argc >= 2) {
        for (int a = 1; a < argc && nwins <= MAX_WINDOWS; a++) {
            int idx;
            if (a == 1) {
                idx = 0;
            } else {
                idx = nwins++;
                memset(&wins[idx], 0, sizeof(wins[idx]));
                wins[idx].nlines = 0;
            }
            if (load_file_into(&wins[idx], argv[a]) < 0) {
                printf("edit: cannot open %s\n", argv[a]);
                if (a > 1) nwins--;
                continue;
            }
            int n = strlen(argv[a]);
            if (n >= (int)sizeof(wins[idx].filename)) n = sizeof(wins[idx].filename) - 1;
            memmove(wins[idx].filename, argv[a], n);
            wins[idx].filename[n] = 0;
        }
        cur_win = 0;
    }

    tui_init();
    dirty_all();

    for (;;) {
        int old_sy = W->scroll_y;
        ensure_visible();
        if (W->scroll_y != old_sy)
            dirty_all();

        if (dirty_from >= 0) {
            if (!menubar_drawn) {
                menubar();
                menubar_drawn = 1;
            }
            draw_text();
            draw_status();
        } else {
            draw_status();
        }
        dirty_none();
        place_cursor();
        tui_flush();

        int key = tui_getkey();

        int linelen = (CY < NLINES) ? strlen(LINES[CY]) : 0;
        if (CX > linelen) CX = linelen;

        /* Alt+letter opens the corresponding menu. */
        if (key >= TUI_KEY_ALT('A') && key <= TUI_KEY_ALT('z')) {
            int ch = key - 512;
            int mi = menu_for_letter(ch);
            if (mi >= 0)
                run_menu(mi);
            dirty_all();
            continue;
        }

        /* Bare ESC / bare Alt activates menu bar at File. */
        if (key == TUI_KEY_ESC) {
            run_menu(0);
            dirty_all();
            continue;
        }

        switch (key) {
        case TUI_KEY_UP: {
            int d = chunk_of_col(CY, CX);
            if (d > 0) {
                int nd = d - 1;
                int t = chunk_start(CY, nd) + (CX - chunk_start(CY, d));
                int ce = chunk_end(CY, nd);
                CX = (t < ce) ? t : ce;
            } else if (CY > 0) {
                CY--;
                if (CX > (int)strlen(LINES[CY])) CX = strlen(LINES[CY]);
            }
            if (W->mark_active) dirty_all();
            break;
        }
        case TUI_KEY_DOWN: {
            int d = chunk_of_col(CY, CX);
            if (d + 1 < line_nchunks(CY)) {
                int nd = d + 1;
                int t = chunk_start(CY, nd) + (CX - chunk_start(CY, d));
                int ce = chunk_end(CY, nd);
                CX = (t < ce) ? t : ce;
            } else if (CY < NLINES - 1) {
                CY++;
                if (CX > (int)strlen(LINES[CY])) CX = strlen(LINES[CY]);
            }
            if (W->mark_active) dirty_all();
            break;
        }
        case TUI_KEY_LEFT: {
            int d = chunk_of_col(CY, CX);
            if (CX > chunk_start(CY, d)) {
                CX--;
            } else if (d > 0) {
                int ce = chunk_end(CY, d - 1);
                CX = (ce > chunk_start(CY, d - 1))
                     ? ce - 1 : chunk_start(CY, d - 1);
            } else if (CY > 0) { CY--; CX = strlen(LINES[CY]); }
            if (W->mark_active) dirty_all();
            break;
        }
        case TUI_KEY_RIGHT: {
            int d = chunk_of_col(CY, CX);
            if (CX < chunk_end(CY, d)) {
                CX++;
            } else if (d + 1 < line_nchunks(CY)) {
                CX = chunk_start(CY, d + 1);
            } else if (CY < NLINES - 1) { CY++; CX = 0; }
            if (W->mark_active) dirty_all();
            break;
        }
        case TUI_KEY_HOME:
            CX = 0;
            if (W->mark_active) dirty_all();
            break;
        case TUI_KEY_END:
            CX = linelen;
            if (W->mark_active) dirty_all();
            break;
        case TUI_KEY_PGUP:
            cursor_to_disp_row(disp_row_of_line(CY) +
                               chunk_of_col(CY, CX) - EDIT_ROWS);
            if (W->mark_active) dirty_all();
            break;
        case TUI_KEY_PGDN:
            cursor_to_disp_row(disp_row_of_line(CY) +
                               chunk_of_col(CY, CX) + EDIT_ROWS);
            if (W->mark_active) dirty_all();
            break;

        case TUI_KEY_ENTER: {
            W->mark_active = 0;
            if (CY >= NLINES) break;
            char *rest = line_new(LINES[CY] + CX);
            LINES[CY][CX] = 0;
            insert_line(CY + 1, "");
            free(LINES[CY + 1]);
            LINES[CY + 1] = rest;
            dirty_from_line(CY);
            CY++;
            CX = 0;
            W->modified = 1;
            break;
        }

        case TUI_KEY_BS: {
            W->mark_active = 0;
            if (CX > 0 && CY < NLINES) {
                char *line = LINES[CY];
                memmove(line + CX - 1, line + CX, strlen(line + CX) + 1);
                CX--;
                W->modified = 1;
                dirty_line(CY);
            } else if (CX == 0 && CY > 0) {
                int prevlen = strlen(LINES[CY - 1]);
                if (prevlen + (int)strlen(LINES[CY]) < MAX_LINE_LEN - 1) {
                    strcat(LINES[CY - 1], LINES[CY]);
                    delete_line(CY);
                    CY--;
                    CX = prevlen;
                    W->modified = 1;
                    dirty_from_line(CY);
                }
            }
            break;
        }

        case TUI_KEY_DEL: {
            W->mark_active = 0;
            if (CY >= NLINES) break;
            if (CX < linelen) {
                char *line = LINES[CY];
                memmove(line + CX, line + CX + 1, strlen(line + CX));
                W->modified = 1;
                dirty_line(CY);
            } else if (CY < NLINES - 1) {
                if (linelen + (int)strlen(LINES[CY + 1]) < MAX_LINE_LEN - 1) {
                    strcat(LINES[CY], LINES[CY + 1]);
                    delete_line(CY + 1);
                    W->modified = 1;
                    dirty_from_line(CY);
                }
            }
            break;
        }

        /* Shortcuts -- all need full redraw. */
        case TUI_KEY_CTRL_Q:
            handle_menu(ID_EXIT);
            dirty_all();
            break;
        case TUI_KEY_CTRL_S:
            handle_menu(ID_SAVE);
            dirty_all();
            break;
        case TUI_KEY_CTRL_O:
            handle_menu(ID_OPEN);
            dirty_all();
            break;
        case TUI_KEY_CTRL_B:
            handle_menu(ID_MARK);
            dirty_all();
            break;
        case TUI_KEY_CTRL_X:
            handle_menu(ID_CUT);
            dirty_all();
            break;
        case TUI_KEY_CTRL_C:
            handle_menu(ID_COPY);
            dirty_all();
            break;
        case TUI_KEY_CTRL_V:
            handle_menu(ID_PASTE);
            dirty_all();
            break;
        case TUI_KEY_CTRL_K:
            handle_menu(ID_CUTLINE);
            dirty_all();
            break;
        case TUI_KEY_CTRL_F:
            handle_menu(ID_FIND);
            dirty_all();
            break;
        case TUI_KEY_F3:
            handle_menu(ID_FINDNEXT);
            dirty_all();
            break;
        case TUI_KEY_CTRL_G:
            handle_menu(ID_GOTO);
            dirty_all();
            break;
        case TUI_KEY_F1:
            handle_menu(ID_HELP);
            dirty_all();
            break;

        default:
            if (key >= 32 && key < 127 && CY < NLINES) {
                W->mark_active = 0;
                char *line = LINES[CY];
                int len = strlen(line);
                if (len < MAX_LINE_LEN - 1) {
                    memmove(line + CX + 1, line + CX, len - CX + 1);
                    line[CX] = (char)key;
                    CX++;
                    W->modified = 1;
                    dirty_line(CY);
                }
            }
            break;
        }
    }
}
