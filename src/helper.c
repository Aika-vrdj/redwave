/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* The helper window (desktop only): a second, resizable window beside the
 * deck window. It shows the song list of the browser's source -- the folder
 * browsed last or a crate -- so tracks can be picked without opening the
 * BROWSE overlay; in sampler mode it shows the 16 pads of the current bank.
 *
 * - Its own renderer WITHOUT vsync, and it only redraws when something it
 *   shows changed (at most 30 times a second, ~10 while the library is being
 *   analysed), so the deck window keeps its frame rate.
 * - Drawn at the real pixel size (no logical size): a resize reflows the
 *   columns; narrow windows drop KEY, then TIME, then BPM.
 * - Crates: a sidebar on the left (FOLDERS, the crates A-Z with their track
 *   counts, "+ New crate"), resizable and collapsible; below ~420 px it is a
 *   dropdown on the source line. Tracks are added by dragging rows onto a
 *   crate, from the right-click menu, or by dropping files / folders from the
 *   file manager. Delete removes the selected tracks from the open crate
 *   (Ctrl+Z puts them back). Crates themselves live in crates.c.
 * - Sorting: clicking a column title sorts by it (again: descending, a third
 *   time: the source's own order). It is a view order only -- g_rows indexes
 *   g_lib.e, which never moves (the analysis worker indexes into it).
 * - The selection is g_ui.sel, shared with the overlay and the BROWSE_* /
 *   LOAD_* actions; while the helper is on screen those step through the
 *   rows as shown (search and sort). Ctrl / Shift-click mark more rows for
 *   dragging, the menu and Delete.
 * - Ratings: the RATING column shows the ratings file's stars when settings.conf
 *   sets ratings_file (a stream bot's votes; read-only, as before), else the
 *   user's own (ratings.c, my_ratings.json). Own stars: a click on a star of a row
 *   gives 1-5, on the same star again clears it; it never selects, loads or drags.
 *   Faint empty stars show on the selected row and under the mouse, so the column
 *   is found without clutter. Right-click > Rate does it for the marked rows too,
 *   and is the only way to give own stars while a ratings file is shown.
 * - Closing it only hides it (F2 / HELPER_TOGGLE bring it back). Its place,
 *   size, on / off, pin, source, sort and sidebar live in settings.conf.
 * - Keys, text, mouse and drop events with its window ID are handled here and
 *   never reach the deck shortcuts. MIDI is polled and does not care.
 */
#define _GNU_SOURCE
#include "od2.h"
#include "plat.h"
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define HMIN_W   260
#define HMIN_H   200
#define HDEF_W   480
#define HDR_H    34              /* tabs, search box, pin */
#define SUB_H    22              /* folder / crate / bank line */
#define COLS_H   20              /* column labels */
#define ROW_H    26
#define FOOT_H   20
#define SRC_H    24              /* a sidebar / dropdown / menu row */
#define NARROW_W 420             /* below this the sidebar becomes a dropdown */
#define STAR_H   10              /* rating stars, px across */
#define RATE_W   80              /* the RATING column: five stars and the vote count */
#define SIDE_MIN 90
#define DRAG_PX  6               /* a press becomes a drag past this */
#define DROP_MAX 5000            /* files one drop may add */
#define OFFSCREEN_ID 0x7FFF0001u /* window ID used by the offscreen fallback (tests) */

enum { SORT_NONE, SORT_ARTIST, SORT_TITLE, SORT_BPM, SORT_KEY, SORT_LEN, SORT_RATING, NSORT };
static const char *SORT_NAMES[NSORT] = { "none", "artist", "title", "bpm", "key", "length", "rating" };

static SDL_Window   *g_hw, *g_main;
static SDL_Renderer *g_hr;
static SDL_Texture  *g_hat;
static SDL_Surface  *g_hsurf;   /* offscreen fallback when no second window can be made (tests) */
static int    g_vis, g_view, g_top, g_focus, g_dirty = 1, g_changed, g_ver;
static char   g_filter[64];
static int    g_scroll, g_last_sel = -1;
static double g_last_draw = -1;
static uint64_t g_sig;

/* the rows on show: indexes into g_lib.e (all of them, or the filter's matches), in view order */
static int  *g_rows, g_nrows, g_rows_cap;
static int   g_rows_gen = -1, g_rows_src = -1, g_rows_sort = -1, g_rows_desc = -1, g_rows_notes = -1;
static char  g_rows_key[1100], g_rows_filter[64];
static double g_resort_at = -10;

/* marked rows (Ctrl / Shift-click), by g_lib.e index; they belong to g_mark_gen */
static unsigned char *g_mark;
static int g_mark_cap, g_nmark, g_mark_gen = -1, g_mark_sel = -1, g_anchor = -1;

/* crate sidebar / dropdown, inline name editing, menus, the delete question, drag, toast, undo */
static int g_side_scroll, g_dd_open, g_dd_scroll;
/* the source (FOLDERS or a crate) a source list had highlighted when last drawn, to scroll only when it moves */
typedef struct { int set, active, rows, in_view; char name[CRATE_NAME_MAX + 8]; } SrcSeen;
static SrcSeen g_side_seen, g_dd_seen;
static struct { int mode, crate, all; char buf[CRATE_NAME_MAX + 8]; } g_edit;   /* mode 1 new, 2 rename; all: the old name is selected */
enum { MENU_TRACK = 1, MENU_CRATE };
static struct { int open, kind, crate, x, y, w, n, hover, sub, sx, sy, sw, srows, sscroll, shover, row, gen; } g_menu;
/* the song menu's items, top to bottom (Remove only in a crate) */
enum { MI_SEND_A, MI_SEND_B, MI_RATE, MI_CRATE, MI_REMOVE };
static struct { int open, crate; } g_ask;
static struct { int pressed, dragging, resizing, x0, y0, x, y, entry, collapse, hover, w0, gen; } g_drag = { .collapse = -1, .hover = -1 };
static char   g_toast[200];
static Uint32 g_toast_until;
static struct { char crate[CRATE_NAME_MAX + 8]; CrateItem *it; int *pos, n; } g_undo;
static char **g_drops; static int g_ndrops, g_drops_cap;
static int g_test_mx = -1, g_test_my = -1;
static int g_hover = -1, g_hover_star;   /* own ratings: the song row under the mouse (g_lib.e index), the star 1..5 there */

/* layout of the last size, for drawing and hit tests */
typedef struct { int x, y, w, h; } Box;
static struct {
    int W, H;
    Box tab[2], pin, search, bank;
    int narrow, side_w, x0;                   /* sidebar width (0: none / collapsed), list area's left edge */
    Box side, collapse, grip, srcline;         /* sidebar, its « / » button, resize grip, the source line (dropdown) */
    int side_y, side_rows;                    /* first source row's top, rows that fit */
    Box dd;                                   /* the open dropdown */
    int dd_rows;
    int list_y, list_rows;                    /* songs */
    int art_x, art_w, tit_x, tit_w, bpm_r, key_r, time_r, show_bpm, show_key, show_time;
    int rate_x, show_rate;                    /* the stars' left edge (ratings_file set and room for them) */
    Box hdr[NSORT];                           /* column titles (sort) */
    int foot;
    int px, py, pw, ph, pcols, gap;           /* sampler pads */
} L;

static int in_box(const Box *b, int x, int y) { return b->w > 0 && x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h; }
static void touch(void) { g_dirty = 1; g_ver++; }

/* ---- filtering --------------------------------------------------------------- */
/* Search is case- and accent-insensitive for Latin letters: both sides are
 * decoded from UTF-8 and folded (A-Z and the Latin-1 letters to lower-case
 * ASCII, so "beyonce" finds "Beyoncé"); everything else, Japanese
 * included, has to match exactly. Bytes that are not valid UTF-8 count as
 * themselves. The fold (fold_next) lives in library.c; sorting uses it too. */
static int folded(const char *s, unsigned *out, int max) {
    int n = 0;
    while (*s && n < max) out[n++] = fold_next(&s);
    return n;
}
static unsigned g_needle[64];
static int      g_nneedle;                            /* g_filter, folded (set by rows_update) */
static int ci_contains(const char *hay) {
    if (!g_nneedle) return 1;
    unsigned h[512]; int nh = folded(hay, h, 512);
    for (int i = 0; i + g_nneedle <= nh; i++) {
        int k = 0;
        while (k < g_nneedle && h[i + k] == g_needle[k]) k++;
        if (k == g_nneedle) return 1;
    }
    return 0;
}
static int matches(const LibEntry *e) {
    if (!g_filter[0]) return 1;
    if (e->kind == LIB_UP) return 0;
    if (e->kind == LIB_DIR) return ci_contains(e->title);
    return ci_contains(e->artist) || ci_contains(e->title);
}

/* ---- sorting ------------------------------------------------------------------ */
/* Key: the key number (tag, Mixxx import or detection, keys.c) on the Camelot
 * wheel (1A 1B 2A .. 12B) whatever notation is shown; a tag that is no key,
 * A-Z after those; no key last. */
static const char *entry_key(const LibEntry *e) { return e->key_id ? key_text(e->key_id) : e->key; }

static int g_sort_col, g_sort_desc;                   /* while sorting */
/* Rating: looked up once per sort (ratings.c, this thread) into g_rk, by library index:
 * the average, then the votes; songs without votes last */
static struct RKey { float avg; int votes; } *g_rk; static int g_rk_cap;
static int g_rows_rgen = -1;                          /* ratings_gen() the rows were sorted with */
static int known(const LibEntry *e) {                 /* has a value in the sort column */
    if (e->missing && g_sort_col != SORT_ARTIST && g_sort_col != SORT_TITLE) return 0;   /* not on disk: last */
    switch (g_sort_col) {
    case SORT_RATING: return g_rk && g_rk[e - g_lib.e].votes > 0;
    case SORT_BPM: return e->state == 1 && e->bpm > 0;
    case SORT_LEN: return e->duration > 0;
    case SORT_KEY: return e->key_id || e->key[0] ? 1 : 0;
    }
    return 1;
}
static int cmp_rows(const void *a, const void *b) {
    int i = *(const int *)a, j = *(const int *)b;
    const LibEntry *x = &g_lib.e[i], *y = &g_lib.e[j];
    int c = 0, kx = known(x), ky = known(y);
    if (kx != ky) return kx ? -1 : 1;                 /* pending / failed / none: last, either way round */
    if (kx) {
        switch (g_sort_col) {
        case SORT_ARTIST: c = fold_cmp(x->artist, y->artist); break;
        case SORT_TITLE:  c = fold_cmp(x->title, y->title); break;
        case SORT_BPM:    c = x->bpm < y->bpm ? -1 : x->bpm > y->bpm; break;
        case SORT_LEN:    c = x->duration < y->duration ? -1 : x->duration > y->duration; break;
        case SORT_RATING: {
            const struct RKey *p = &g_rk[i], *q = &g_rk[j];
            c = p->avg < q->avg ? -1 : p->avg > q->avg;
            if (!c) c = (p->votes > q->votes) - (p->votes < q->votes);
            break;
        }
        case SORT_KEY: {
            int rx = key_rank(x->key_id), ry = key_rank(y->key_id);
            if ((rx < 0) != (ry < 0)) return rx < 0 ? 1 : -1;   /* text that is no key: after the wheel */
            c = rx >= 0 ? (rx > ry) - (rx < ry) : fold_cmp(x->key, y->key);
            break;
        }
        }
        if (g_sort_desc) c = -c;
    }
    if (!c) c = fold_cmp(x->artist, y->artist);      /* ties: artist, then title, then as listed */
    if (!c) c = fold_cmp(x->title, y->title);
    return c ? c : i - j;
}

/* only the tracks move: the parent folder and the folders stay on top */
static void sort_rows(void) {
    g_sort_col = g_set.helper_sort; g_sort_desc = g_set.helper_sort_desc;
    g_rows_rgen = ratings_gen();
    if (g_sort_col <= SORT_NONE || g_sort_col >= NSORT) return;
    int first = 0;
    while (first < g_nrows && g_lib.e[g_rows[first]].kind != LIB_TRACK) first++;
    if (g_nrows - first < 2) return;
    if (g_sort_col == SORT_RATING) {
        if (g_lib.n > g_rk_cap) {
            struct RKey *p = realloc(g_rk, sizeof *p * (size_t)(g_lib.n + 64));
            if (!p) return;
            g_rk = p; g_rk_cap = g_lib.n + 64;
        }
        for (int r = first; r < g_nrows; r++) {
            int i = g_rows[r]; Rating rt;
            if (rating_shown(g_lib.e[i].artist, g_lib.e[i].title, &rt)) { g_rk[i].avg = rt.avg; g_rk[i].votes = rt.votes; }
            else { g_rk[i].avg = 0; g_rk[i].votes = 0; }
        }
    }
    if (g_lib.mu) SDL_LockMutex(g_lib.mu);            /* bpm / duration come from the analysis threads */
    qsort(g_rows + first, g_nrows - first, sizeof(int), cmp_rows);
    if (g_lib.mu) SDL_UnlockMutex(g_lib.mu);
}

/* ---- rows ------------------------------------------------------------------------ */
static const char *src_key(void) { return g_lib.src == LIBSRC_LIST ? g_lib.src_name : g_lib.root; }

static void marks_clear(void) {
    if (g_nmark && g_mark) memset(g_mark, 0, g_mark_cap);
    g_nmark = 0; g_anchor = -1; g_mark_sel = -1;
}

static void rows_update(void) {
    if (g_rows_src != g_lib.src || strcmp(g_rows_key, src_key())) {   /* another folder / crate: the search starts over */
        g_filter[0] = 0; g_scroll = 0; g_last_sel = -1;
        marks_clear(); g_menu.open = 0; g_dd_open = 0;
    }
    if (g_mark_gen != g_lib.gen) { marks_clear(); g_mark_gen = g_lib.gen; }
    if (g_rows_gen == g_lib.gen && !strcmp(g_rows_filter, g_filter) && g_rows_src == g_lib.src && !strcmp(g_rows_key, src_key())
        && g_rows_sort == g_set.helper_sort && g_rows_desc == g_set.helper_sort_desc) return;
    g_nneedle = folded(g_filter, g_needle, 64);
    if (g_lib.n > g_rows_cap) {
        int cap = g_lib.n + 64, *p = realloc(g_rows, sizeof(int) * cap);
        if (!p) { g_nrows = 0; return; }
        g_rows = p; g_rows_cap = cap;
    }
    g_nrows = 0;
    for (int i = 0; i < g_lib.n; i++) if (matches(&g_lib.e[i])) g_rows[g_nrows++] = i;
    g_rows_notes = atomic_load(&g_lib.notes);
    sort_rows();
    g_rows_gen = g_lib.gen; g_rows_src = g_lib.src;
    g_rows_sort = g_set.helper_sort; g_rows_desc = g_set.helper_sort_desc;
    str_copy(g_rows_key, sizeof g_rows_key, src_key());
    str_copy(g_rows_filter, sizeof g_rows_filter, g_filter);
    g_last_sel = -1;                                  /* bring the selection into view */
    touch();
}

static int row_of_sel(void) {
    for (int r = 0; r < g_nrows; r++) if (g_rows[r] == g_ui.sel) return r;
    return -1;
}

/* BPMs / lengths arrived while sorted by them: the same rows in the new order;
 * the scroll and the selection stay where they are (at most once a second) */
static int g_rows_infos;
static void resort(double now) {
    int notes = atomic_load(&g_lib.notes);
    if (notes == g_rows_notes || g_rows_gen != g_lib.gen) return;
    if (now - g_resort_at < 1.0 && now >= g_resort_at) return;
    g_resort_at = now;
    g_rows_notes = notes;
    if (g_filter[0] && g_rows_infos != g_lib.infos) {   /* names arrived: the search matches again (selection stays) */
        g_rows_infos = g_lib.infos;
        int keep = g_last_sel, sc = g_scroll;
        g_rows_gen = -1; rows_update(); g_last_sel = keep; g_scroll = sc;
        return;
    }
    if (g_set.helper_sort > SORT_NONE) sort_rows();
    g_dirty = 1;
}

/* a new filter: if the selection is not among the matches, select the first track that is */
static void set_filter(const char *s) {
    rows_update();                                    /* a folder change first, or it would clear the new filter */
    str_copy(g_filter, sizeof g_filter, s);
    rows_update();
    if (g_filter[0] && g_nrows > 0 && row_of_sel() < 0) {
        int pick = g_rows[0];
        for (int r = 0; r < g_nrows; r++) if (g_lib.e[g_rows[r]].kind == LIB_TRACK) { pick = g_rows[r]; break; }
        g_ui.sel = pick;
    }
    touch();
}

void helper_search(const char *s) { set_filter(s); }

/* the helper shows a search and the selection is not among its matches: loading
 * or opening it would act on a row nobody can see */
int helper_hides_sel(void) {
    if (!helper_visible() || !g_filter[0] || g_lib.n <= 0) return 0;
    rows_update();
    return g_filter[0] && row_of_sel() < 0;
}

/* move the shared selection; while the helper is on screen it steps through what it shows */
void helper_step(int d) {
    if (g_lib.n <= 0 || !d) return;
    rows_update();
    if (g_vis && g_filter[0] && g_nrows == 0) return;  /* nothing matches: stay put */
    if (g_vis && g_nrows > 0) {
        int pos = row_of_sel(), np;
        if (pos >= 0) np = pos + d;
        else if (g_set.helper_sort == SORT_NONE) {    /* not on show: the nearest match that way */
            int first_after = g_nrows;
            for (int r = 0; r < g_nrows; r++) if (g_rows[r] > g_ui.sel) { first_after = r; break; }
            np = d > 0 ? first_after + d - 1 : first_after + d;
        } else np = d > 0 ? d - 1 : g_nrows + d;
        if (np < 0) np = 0;
        if (np >= g_nrows) np = g_nrows - 1;
        g_ui.sel = g_rows[np];
    } else {
        g_ui.sel += d;
        if (g_ui.sel < 0) g_ui.sel = 0;
        if (g_ui.sel >= g_lib.n) g_ui.sel = g_lib.n - 1;
    }
    if (!g_vis && !g_ui.browser) {                    /* nothing shows the list: say where we are */
        const LibEntry *e = &g_lib.e[g_ui.sel];
        if (e->kind == LIB_TRACK && e->artist[0]) ui_toast("%s - %s%s", e->artist, e->title, e->missing ? "  (missing)" : "");
        else ui_toast("%s", e->title);
    }
    touch();
}

/* ---- marks: the rows an action works on ---------------------------------------------- */
static void mark_grow(void) {
    if (g_lib.n <= g_mark_cap) return;
    int cap = g_lib.n + 256;
    unsigned char *p = realloc(g_mark, cap);
    if (!p) return;
    memset(p + g_mark_cap, 0, cap - g_mark_cap);
    g_mark = p; g_mark_cap = cap;
}
static int marked(int i) { return g_nmark && i >= 0 && i < g_mark_cap && g_mark[i]; }
static void mark_set(int i, int on) {
    mark_grow();
    if (i < 0 || i >= g_mark_cap || g_lib.e[i].kind != LIB_TRACK) return;
    if (!g_mark[i] && on) g_nmark++;
    if (g_mark[i] && !on) g_nmark--;
    g_mark[i] = (unsigned char)on;
}
/* marks hold while the selection is where the last click left it; moving it
 * another way (keys, the browse knob) starts over */
static void marks_check(void) {
    if (g_nmark && g_ui.sel != g_mark_sel) marks_clear();
}

/* the tracks to act on, in view order: the marked rows, else the selected one */
static int picked(int *out, int max) {
    rows_update(); marks_check();
    int n = 0;
    if (g_nmark) { for (int r = 0; r < g_nrows && n < max; r++) if (marked(g_rows[r])) out[n++] = g_rows[r]; }
    else if (g_ui.sel >= 0 && g_ui.sel < g_lib.n && g_lib.e[g_ui.sel].kind == LIB_TRACK) out[n++] = g_ui.sel;
    return n;
}

/* ---- toast ------------------------------------------------------------------------- */
void helper_toast(const char *fmt, ...) {
    char b[200];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    od2_log("helper: %s", b);
    if (!helper_visible()) { ui_toast("%s", b); return; }
    str_copy(g_toast, sizeof g_toast, b);
    g_toast_until = SDL_GetTicks() + 2600;
    touch();
}

/* ---- crate actions ------------------------------------------------------------------- */
static int open_crate(void) { return g_lib.src == LIBSRC_LIST ? crate_find(g_lib.src_name) : -1; }

static void source_setting(void) {
    char s[CRATE_NAME_MAX + 16];
    if (g_lib.src == LIBSRC_LIST) { memcpy(s, "crate:", 7); str_copy(s + 6, sizeof s - 6, g_lib.src_name); }
    else str_copy(s, sizeof s, "folders");
    if (strcmp(s, g_set.helper_source)) { str_copy(g_set.helper_source, sizeof g_set.helper_source, s); g_changed = 1; }
}

static void item_of(const LibEntry *e, CrateItem *it) {
    it->path = (char *)e->path; it->artist = (char *)e->artist; it->title = (char *)e->title;
    it->secs = e->duration > 0 ? (int)(e->duration + 0.5) : -1;
}

/* the open list gains tracks and is re-sorted: the selection stays on its track */
static void list_add_keep_sel(const CrateItem *it, int n) {
    char keep[1024]; str_copy(keep, sizeof keep, g_lib.n > 0 && g_ui.sel >= 0 && g_ui.sel < g_lib.n ? g_lib.e[g_ui.sel].path : "");
    library_list_add(it, n);
    int s = keep[0] ? library_find(keep) : -1;
    if (s >= 0) g_ui.sel = s;
    rows_update();
}

/* entries (g_lib.e indexes) into crate ci */
static void add_entries(int ci, const int *idx, int n) {
    if (ci < 0 || n <= 0) return;
    CrateItem *it = malloc(sizeof(CrateItem) * n);
    if (!it) return;
    for (int k = 0; k < n; k++) item_of(&g_lib.e[idx[k]], &it[k]);
    char name[CRATE_NAME_MAX + 8]; str_copy(name, sizeof name, crate_name(ci));
    int dups, added = crate_add(ci, it, n, &dups);
    if (added && ci == open_crate()) list_add_keep_sel(it, n);   /* not reachable by dragging, but by the menu */
    free(it);
    if (n == 1) helper_toast(added ? "Added to %s" : "already in %s", name);
    else if (!added) helper_toast("All %d already in %s", n, name);
    else if (dups) helper_toast("Added %d to %s (%d already in)", added, name, dups);
    else helper_toast("Added %d to %s", added, name);
    touch();
}

static void undo_clear(void) {
    crate_items_free(g_undo.it, g_undo.n); free(g_undo.pos);
    memset(&g_undo, 0, sizeof g_undo);
}

/* Delete / "Remove from crate": out of the open crate only (the files stay), one undo */
static void remove_picked(void) {
    int ci = open_crate();
    if (ci < 0) return;
    int cap = g_lib.n > 0 ? g_lib.n : 1, *idx = malloc(sizeof(int) * cap);
    if (!idx) return;
    int n = picked(idx, cap);
    if (!n) { free(idx); return; }
    char **paths = malloc(sizeof(char *) * n);
    if (!paths) { free(idx); return; }
    int first_row = -1;
    for (int k = 0; k < n; k++) paths[k] = strdup(g_lib.e[idx[k]].path);   /* copies: g_lib.e moves */
    for (int r = 0; r < g_nrows && first_row < 0; r++) if (g_rows[r] == idx[0]) first_row = r;
    CrateItem *out; int *pos;
    int removed = crate_remove(ci, (const char *const *)paths, n, &out, &pos);
    if (removed) {
        undo_clear();
        str_copy(g_undo.crate, sizeof g_undo.crate, crate_name(ci));
        g_undo.it = out; g_undo.pos = pos; g_undo.n = removed;
        library_list_remove((const char *const *)paths, n);
        rows_update();
        if (g_nrows > 0) {                            /* the row that took the place of the first one removed */
            int r = first_row < 0 ? 0 : first_row >= g_nrows ? g_nrows - 1 : first_row;
            g_ui.sel = g_rows[r];
        } else g_ui.sel = 0;
        helper_toast("Removed %d - Ctrl+Z to undo", removed);
    } else { crate_items_free(out, 0); free(pos); }
    for (int k = 0; k < n; k++) free(paths[k]);
    free(paths); free(idx);
    marks_clear();
    touch();
}

static void undo(void) {
    if (!g_undo.n) { helper_toast("Nothing to undo"); return; }
    int ci = crate_find(g_undo.crate);
    if (ci < 0) { helper_toast("The crate %s is gone", g_undo.crate); undo_clear(); return; }
    int back = crate_insert_at(ci, g_undo.it, g_undo.pos, g_undo.n);
    if (ci == open_crate()) {
        library_list_add(g_undo.it, g_undo.n);
        int s = library_find(g_undo.it[0].path);
        if (s >= 0) g_ui.sel = s;
        rows_update();
    }
    helper_toast("Restored %d to %s", back, g_undo.crate);
    undo_clear();
    touch();
}

static void edit_start(int mode, int crate) {
    g_edit.mode = mode; g_edit.crate = crate;
    str_copy(g_edit.buf, sizeof g_edit.buf, mode == 2 ? crate_name(crate) : "");
    g_edit.all = mode == 2;                           /* typing replaces the old name, as in a file manager */
    g_menu.open = 0;
    touch();
}
static void edit_commit(void) {
    char m[160];
    if (g_edit.mode == 1 && g_edit.buf[0]) {
        int i = crate_create(g_edit.buf, m, sizeof m);
        if (i < 0) { helper_toast("%s", m); return; }       /* stays open to fix the name */
        helper_toast("Crate %s created", crate_name(i));
    } else if (g_edit.mode == 2) {
        int was_open = g_edit.crate == open_crate();
        char old[CRATE_NAME_MAX + 8]; str_copy(old, sizeof old, crate_name(g_edit.crate));   /* the list is re-sorted by the rename */
        int i = crate_rename(g_edit.crate, g_edit.buf, m, sizeof m);
        if (i < 0) { helper_toast("%s", m); return; }
        if (was_open) { str_copy(g_lib.src_name, sizeof g_lib.src_name, crate_name(i)); source_setting(); g_rows_gen = -1; str_copy(g_rows_key, sizeof g_rows_key, src_key()); }
        if (g_undo.n && !strcmp(g_undo.crate, old)) str_copy(g_undo.crate, sizeof g_undo.crate, crate_name(i));
        helper_toast("Renamed to %s", crate_name(i));
    }
    g_edit.mode = 0;
    touch();
}

static void delete_crate(int ci) {
    char name[CRATE_NAME_MAX + 8]; str_copy(name, sizeof name, crate_name(ci));
    int was_open = ci == open_crate();
    if (crate_delete(ci) != 0) return;
    if (was_open) source_folders();
    helper_toast("Crate %s deleted (the songs stay on disk)", name);
    touch();
}

/* a source row (0 FOLDERS, 1.. crates) */
static void open_source(int s) {
    g_edit.mode = 0;
    if (s == 0) source_folders(); else source_crate(s - 1);
    touch();
}

/* ---- Explorer drops: files and folders onto a crate -------------------------------------- */
#define DROP_SCAN_MAX 20000                           /* directory entries looked at per drop */
#define DROP_SCAN_SECS 2.0                            /* and no longer than this */
typedef struct { CrateItem *v; int n, cap, capped, seen, slow; double t0; } Collect;

static int cmp_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static int scan_over(Collect *c) {
    if (c->slow) return 1;
    if (c->seen >= DROP_SCAN_MAX || now_seconds() - c->t0 > DROP_SCAN_SECS) { c->slow = 1; return 1; }
    return 0;
}

static void collect(const char *p, Collect *c, int depth) {
    struct stat st;
    if (stat(p, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (depth > 24 || (depth > 0 && plat_is_link(p))) return;   /* junctions / links: never followed */
        DIR *d = opendir(p);
        if (!d) return;
        char **names = NULL; int nn = 0, nc = 0;       /* sorted, so a capped drop keeps a sensible part */
        struct dirent *de;
        while ((de = readdir(d))) {
            if (de->d_name[0] == '.' || de->d_name[0] == '$') continue;
            if (++c->seen, scan_over(c)) break;
            if (nn == nc) { nc = nc ? nc * 2 : 64; char **q = realloc(names, sizeof(char *) * nc); if (!q) break; names = q; }
            names[nn++] = strdup(de->d_name);
        }
        closedir(d);
        if (nn > 1) qsort(names, nn, sizeof(char *), cmp_name);
        size_t l = strlen(p); int slash = l && (p[l - 1] == '/' || p[l - 1] == '\\');
        for (int i = 0; i < nn; i++) {
            if (c->n >= DROP_MAX) c->capped = 1;
            else if (!scan_over(c)) { char q[1024]; snprintf(q, sizeof q, "%s%s%s", p, slash ? "" : "/", names[i]); collect(q, c, depth + 1); }
            free(names[i]);
        }
        free(names);
        return;
    }
    if (!S_ISREG(st.st_mode) || !is_audio_file(p) || st.st_size <= 1024) return;
    if (c->n >= DROP_MAX) { c->capped = 1; return; }
    if (c->n == c->cap) { int cap = c->cap ? c->cap * 2 : 64; CrateItem *q = realloc(c->v, sizeof(CrateItem) * cap); if (!q) return; c->v = q; c->cap = cap; }
    CrateItem *it = &c->v[c->n++];
    it->path = strdup(p); path_norm(it->path);
    it->artist = NULL; it->title = NULL; it->secs = -1;
}

static int src_at(int x, int y);
static int dd_at(int x, int y);
static void to_pixels(int *x, int *y);
static void layout(int W, int H);

static void drop_complete(void) {
    int x, y;
    if (g_test_mx >= 0) { x = g_test_mx; y = g_test_my; }
    else {                                            /* where the mouse let go, in this window */
        int gx, gy, wx = 0, wy = 0;
        SDL_GetGlobalMouseState(&gx, &gy);
        if (g_hw) SDL_GetWindowPosition(g_hw, &wx, &wy);
        x = gx - wx; y = gy - wy; to_pixels(&x, &y);
    }
    if (!L.W) { int W, H; SDL_GetRendererOutputSize(g_hr, &W, &H); layout(W, H); }
    int target = -1;                                  /* crate index */
    if (g_view == 0) {
        int s = L.narrow ? (g_dd_open ? dd_at(x, y) : -1) : src_at(x, y);
        if (s >= 1 && s <= crates_count()) target = s - 1;
        else if (s < 0 && x >= L.x0 && y >= L.list_y && open_crate() >= 0) target = open_crate();   /* the open crate's list */
    }
    if (target < 0) {                                 /* not on a crate: as the deck window does it */
        if (g_ndrops) browse_drop_path(g_drops[0]);
    } else {
        Collect c = { 0 }; c.t0 = now_seconds();
        for (int i = 0; i < g_ndrops && !c.slow; i++) collect(g_drops[i], &c, 0);
        CrateItem *v = c.v; int n = c.n, capped = c.capped;
        if (n <= 300)                                 /* a few: names and lengths for #EXTINF */
            for (int i = 0; i < n; i++) {
                char t[256], a[256], k[16]; read_tags(v[i].path, t, sizeof t, a, sizeof a, k, sizeof k);
                v[i].title = strdup(t); v[i].artist = strdup(a);
                AnalysisResult r; if (cache_load_info(g_lib.cache, v[i].path, &r) == 0 && r.duration > 0) v[i].secs = (int)(r.duration + 0.5);
            }
        char name[CRATE_NAME_MAX + 8]; str_copy(name, sizeof name, crate_name(target));
        int dups = 0, added = n ? crate_add(target, v, n, &dups) : 0;
        if (added && target == open_crate()) list_add_keep_sel(v, n);
        if (!n) helper_toast("No music in what was dropped");
        else if (capped) helper_toast("Added %d to %s -- only the first %d files of a drop", added, name, DROP_MAX);
        else if (c.slow) helper_toast("Added %d to %s -- the folder was too big, stopped looking", added, name);
        else if (n == 1) helper_toast(added ? "Added to %s" : "already in %s", name);
        else if (dups) helper_toast("Added %d to %s (%d already in)", added, name, dups);
        else helper_toast("Added %d to %s", added, name);
        od2_log("helper: drop of %d item(s): %d audio files, %d added to %s, %d already in%s%s (%d entries looked at)", g_ndrops, n, added, name, dups,
                capped ? ", capped" : "", c.slow ? ", scan stopped" : "", c.seen);
        crate_items_free(v, n);
    }
    for (int i = 0; i < g_ndrops; i++) free(g_drops[i]);
    g_ndrops = 0;
    g_dd_open = 0;
    touch();
}

static void drop_add(const char *p) {
    if (g_ndrops == g_drops_cap) {
        int c = g_drops_cap ? g_drops_cap * 2 : 16;
        char **q = realloc(g_drops, sizeof(char *) * c);
        if (!q) return;
        g_drops = q; g_drops_cap = c;
    }
    g_drops[g_ndrops++] = strdup(p);
}

void helper_test_drop(int x, int y, const char *const *paths, int n) {
    g_test_mx = x; g_test_my = y;
    for (int i = 0; i < g_ndrops; i++) free(g_drops[i]);
    g_ndrops = 0;
    for (int i = 0; i < n; i++) drop_add(paths[i]);
    drop_complete();
    g_test_mx = g_test_my = -1;
}

/* ---- window -------------------------------------------------------------------- */
static void usable_bounds(int display, SDL_Rect *u) {
    if (SDL_GetDisplayUsableBounds(display < 0 ? 0 : display, u) != 0 || u->w < 64 || u->h < 64) {
        u->x = 0; u->y = 0; u->w = 1920; u->h = 1080;
    }
}

/* first run: right of the deck window, else left of it, else at the right edge */
static void place_default(int *x, int *y, int *w, int *h) {
    *w = HDEF_W; *h = 600; *x = 40; *y = 40;
    if (!g_main) return;
    int mx, my, mw, mh, bt = 0, bl = 0, bb = 0, br = 0;
    SDL_GetWindowPosition(g_main, &mx, &my); SDL_GetWindowSize(g_main, &mw, &mh);
    SDL_GetWindowBordersSize(g_main, &bt, &bl, &bb, &br);
    SDL_Rect u; usable_bounds(SDL_GetWindowDisplayIndex(g_main), &u);
    const int gap = 8;
    *h = mh; if (*h > u.h - bt - bb) *h = u.h - bt - bb;
    if (*h < HMIN_H) *h = HMIN_H;
    *y = my;
    int right = mx + mw + br + gap + bl, left = mx - bl - gap - br - *w;
    if (right + *w + br <= u.x + u.w) *x = right;
    else if (left - bl >= u.x) *x = left;
    else {
        int space = u.x + u.w - br - right;
        if (space >= HMIN_W) { *x = right; *w = space; }
        else *x = u.x + u.w - br - *w;                /* overlaps the deck window: the user moves it */
    }
}

/* a saved place: the top edge must be on a display that exists now */
static int top_border(void) {                         /* title bar height: positions are client-area */
    int t = 0;
    if (g_main && SDL_GetWindowBordersSize(g_main, &t, NULL, NULL, NULL) == 0 && t > 0) return t;
    return 32;
}
/* A saved window (client-area position and size) onto the display that holds
 * its title bar's middle or left end, trimmed to fit and with the title bar
 * on screen; 0 when no display holds it (that monitor is gone). Pure, so the
 * deck window (main.c) uses it too and test mode can check it. */
int window_clamp(const SDL_Rect *disp, int n, int bt, int *x, int *y, int *w, int *h) {
    for (int d = 0; d < n; d++) {
        const SDL_Rect *u = &disp[d];
        if (u->w <= 0 || u->h <= 0) continue;
        SDL_Point p = { *x + *w / 2, *y + 8 }, q = { *x + 40, *y + 8 };
        if (!SDL_PointInRect(&p, u) && !SDL_PointInRect(&q, u)) continue;
        if (*w > u->w) *w = u->w;
        if (*h > u->h - bt) *h = u->h - bt;
        if (*y < u->y + bt) *y = u->y + bt;
        if (*y + 40 > u->y + u->h) *y = u->y + u->h - 40;
        return 1;
    }
    return 0;
}
static int clamp_saved(int *x, int *y, int *w, int *h) {
    SDL_Rect u[16]; int n = SDL_GetNumVideoDisplays();
    if (n > 16) n = 16;
    for (int d = 0; d < n; d++) if (SDL_GetDisplayUsableBounds(d, &u[d]) != 0) u[d].w = u[d].h = 0;
    return window_clamp(u, n < 0 ? 0 : n, top_border(), x, y, w, h);
}

static int make_renderer(void) {
    if (g_hw) {
        g_hr = SDL_CreateRenderer(g_hw, -1, SDL_RENDERER_ACCELERATED);   /* no PRESENTVSYNC: see the top */
        if (!g_hr) g_hr = SDL_CreateRenderer(g_hw, -1, SDL_RENDERER_SOFTWARE);
    } else if (g_hsurf) g_hr = SDL_CreateSoftwareRenderer(g_hsurf);
    if (!g_hr) { od2_log("helper: renderer: %s", SDL_GetError()); return -1; }
    g_hat = ui_atlas_create(g_hr);
    if (!g_hat) { od2_log("helper: font atlas failed"); SDL_DestroyRenderer(g_hr); g_hr = NULL; return -1; }
    return 0;
}

static int offscreen_open(int w, int h) {
    g_hsurf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!g_hsurf || make_renderer() != 0) {
        if (g_hsurf) SDL_FreeSurface(g_hsurf);
        g_hsurf = NULL; return -1;
    }
    od2_log("helper: offscreen %dx%d (no second window here)", w, h);
    return 0;
}

static void show_window(void) {                      /* without taking the focus from the deck window */
    SDL_SetHint(SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN, "1");
    SDL_ShowWindow(g_hw);
    SDL_SetHint(SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN, "0");
}

static void store_geometry(void) {
    if (!g_hw || (SDL_GetWindowFlags(g_hw) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED))) return;
    int x, y, w, h;
    SDL_GetWindowPosition(g_hw, &x, &y); SDL_GetWindowSize(g_hw, &w, &h);
    if (x != g_set.helper_x || y != g_set.helper_y || w != g_set.helper_w || h != g_set.helper_h) {
        g_set.helper_x = x; g_set.helper_y = y; g_set.helper_w = w; g_set.helper_h = h; g_changed = 1;
    }
}

int helper_open(SDL_Window *main_win) {
    if (g_hw || g_hsurf) return 0;
    g_main = main_win;
    int first = g_set.helper_w <= 0, x, y, w, h;
    g_top = g_set.helper_top;
    g_vis = first ? 1 : g_set.helper;
    if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        od2_log("helper: no video: %s", SDL_GetError());
        return main_win ? -1 : offscreen_open(HDEF_W, 600);
    }
    if (first) place_default(&x, &y, &w, &h);
    else {
        x = g_set.helper_x; y = g_set.helper_y; w = g_set.helper_w; h = g_set.helper_h;
        if (!clamp_saved(&x, &y, &w, &h)) {          /* that display is gone: beside the deck window, saved size if it fits */
            int dw, dh; place_default(&x, &y, &dw, &dh);
            SDL_Rect u; usable_bounds(g_main ? SDL_GetWindowDisplayIndex(g_main) : 0, &u);
            if (w > u.w) w = u.w;
            if (h > dh) h = dh;
            if (x + w > u.x + u.w) x = u.x + u.w - w;
            if (x < u.x) x = u.x;
        }
    }
    if (w < HMIN_W) w = HMIN_W;
    if (h < HMIN_H) h = HMIN_H;
    g_hw = SDL_CreateWindow(APP_TITLE " - library", x, y, w, h,
                            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN | (g_top ? SDL_WINDOW_ALWAYS_ON_TOP : 0));
    if (!g_hw) {
        od2_log("helper: window: %s", SDL_GetError());
        return main_win ? -1 : offscreen_open(w, h);
    }
    SDL_SetWindowMinimumSize(g_hw, HMIN_W, HMIN_H);
    if (make_renderer() != 0) {
        SDL_DestroyWindow(g_hw); g_hw = NULL;
        return main_win ? -1 : offscreen_open(w, h);
    }
    SDL_RendererInfo ri; SDL_GetRendererInfo(g_hr, &ri);
    od2_log("helper: window %dx%d at %d,%d (%s), renderer %s, %s", w, h, x, y, first ? "first run" : "restored",
            ri.name, g_vis ? "shown" : "hidden");
    if (first) { g_set.helper = 1; store_geometry(); g_changed = 1; }
    if (g_vis) show_window();
    g_dirty = 1;
    return 0;
}

void helper_close(void) {
    store_geometry();
    if (g_hat) SDL_DestroyTexture(g_hat);
    if (g_hr) SDL_DestroyRenderer(g_hr);
    if (g_hw) SDL_DestroyWindow(g_hw);
    if (g_hsurf) SDL_FreeSurface(g_hsurf);
    g_hat = NULL; g_hr = NULL; g_hw = NULL; g_hsurf = NULL;
    free(g_rows); g_rows = NULL; g_rows_cap = g_nrows = 0; g_rows_gen = -1;
    free(g_mark); g_mark = NULL; g_mark_cap = g_nmark = 0;
    undo_clear();
    for (int i = 0; i < g_ndrops; i++) free(g_drops[i]);
    free(g_drops); g_drops = NULL; g_ndrops = g_drops_cap = 0;
}

int    helper_exists(void) { return g_hw || g_hsurf; }
int    helper_visible(void) { return helper_exists() && g_vis; }
Uint32 helper_window_id(void) { return g_hw ? SDL_GetWindowID(g_hw) : g_hsurf ? OFFSCREEN_ID : 0; }
int    helper_view(void) { return g_view; }
int    helper_settings_changed(void) { int c = g_changed; g_changed = 0; return c; }
void   helper_settings_dirty(void) { g_changed = 1; }
void   helper_source_changed(void) { g_edit.mode = 0; g_menu.open = 0; g_dd_open = 0; marks_clear(); touch(); }

void helper_show(int on) {
    on = !!on;
    if (!helper_exists()) { if (on) ui_toast("The helper window is only on desktops"); return; }
    if (on && !g_vis && g_hw) show_window();
    if (!on && g_vis && g_hw) { store_geometry(); SDL_HideWindow(g_hw); }
    if (g_vis != on || g_set.helper != on) g_changed = 1;
    g_vis = on; g_set.helper = on; g_dirty = 1;
}
void helper_toggle(void) { helper_show(!g_vis); }

/* keyboard focus to a window. On Windows SDL_RaiseWindow already activates
 * it (SDL 2.32 has no SDL_SetWindowInputFocus there, it would only report
 * "not supported"); elsewhere ask for the input focus too and log a refusal
 * once. Windows may still refuse while another app is in the foreground;
 * from one of our own windows it works. */
static void focus_window(SDL_Window *w, const char *name) {
    if (!w) { od2_log("helper: no %s window to focus", name); return; }
    SDL_RaiseWindow(w);
#ifndef _WIN32
    static int warned;
    if (SDL_SetWindowInputFocus(w) != 0 && !warned) {
        warned = 1;
        od2_log("helper: focus to the %s window refused: %s (not logged again)", name, SDL_GetError());
    }
#endif
}
/* F3 / WINDOW_SWITCH: at most one switch per 300 ms, so a held key or a
 * bouncing controller button cannot ping-pong the focus */
static int switch_due(void) {
    static Uint32 last; static int any;
    Uint32 t = SDL_GetTicks();
    if (any && t - last < 300) { od2_log("helper: focus switch ignored (300 ms debounce)"); return 0; }
    any = 1; last = t;
    return 1;
}
static void focus_helper(void) {
    if (!helper_exists()) { ui_toast("The helper window is only on desktops"); return; }
    if (!g_vis) helper_show(1);
    if (g_hw) focus_window(g_hw, "library");
}
void helper_focus_switch(void) {
    if (!switch_due()) return;
    SDL_Window *f = SDL_GetKeyboardFocus();
    if (g_hw && f == g_hw && g_vis) focus_window(g_main, "deck");
    else focus_helper();
}
void helper_focus_search(void) {
    focus_helper();
    if (helper_exists()) helper_set_view(0);          /* typing now goes into the search box */
}

void helper_set_view(int v) {
    v = !!v;
    if (v != g_view) { g_view = v; g_menu.open = 0; g_dd_open = 0; touch(); }
}

void helper_set_top(int on) {
    g_top = !!on;
    if (g_hw) SDL_SetWindowAlwaysOnTop(g_hw, g_top ? SDL_TRUE : SDL_FALSE);
    if (g_set.helper_top != g_top) { g_set.helper_top = g_top; g_changed = 1; }
    g_dirty = 1;
}

void helper_resize(int w, int h) {
    if (w < HMIN_W) w = HMIN_W;
    if (h < HMIN_H) h = HMIN_H;
    if (g_hw) SDL_SetWindowSize(g_hw, w, h);
    else if (g_hsurf) {                               /* offscreen: a new surface and renderer */
        if (g_hat) SDL_DestroyTexture(g_hat);
        SDL_DestroyRenderer(g_hr); SDL_FreeSurface(g_hsurf);
        g_hat = NULL; g_hr = NULL; g_hsurf = NULL;
        offscreen_open(w, h);
    }
    L.W = 0;                                          /* a click before the next frame lays out the new size first */
    g_dirty = 1;
}

/* the sort: click a column title for A-Z / low-high, again for Z-A / high-low, a third time for the default */
static void sort_set(int col, int desc) {
    if (col < 0 || col >= NSORT) col = SORT_NONE;
    if (col == SORT_NONE) desc = 0;
    if (g_set.helper_sort != col || g_set.helper_sort_desc != desc) { g_set.helper_sort = col; g_set.helper_sort_desc = desc; g_changed = 1; }
    rows_update();                                    /* the selection stays on its track (g_ui.sel) and comes into view */
    touch();
}
static void sort_click(int col) {                    /* RATING starts with the best (high-low), the others low-high */
    int first = col == SORT_RATING;
    if (g_set.helper_sort != col) sort_set(col, first);
    else if (g_set.helper_sort_desc == first) sort_set(col, !first);
    else sort_set(SORT_NONE, 0);
}
void helper_sort_by_name(const char *s) {
    char b[32]; str_copy(b, sizeof b, s);
    size_t l = strlen(b); int desc = l && b[l - 1] == '-';
    if (desc) b[l - 1] = 0;
    for (int i = 0; i < NSORT; i++) if (!strcmp(b, SORT_NAMES[i])) { sort_set(i, desc); return; }
    od2_log("helper: no sort column %s", s);
}

/* ---- layout ---------------------------------------------------------------------- */
static int nsources(void) { return crates_count() + 2; }   /* FOLDERS, the crates, "+ New crate" */

static void layout(int W, int H) {
    memset(&L, 0, sizeof L);
    L.W = W; L.H = H;
    int x = 6;
    static const char *TABS[2] = { "SONGS", "SAMPLES" };
    for (int i = 0; i < 2; i++) {
        int tw = (int)ui_text_w(1, 13, TABS[i]) + 20;
        L.tab[i] = (Box){ x, 6, tw, HDR_H - 12 };
        x += tw + 4;
    }
    L.pin = (Box){ W - 32, 6, 26, HDR_H - 12 };
    L.search = (Box){ x + 6, 6, L.pin.x - 8 - (x + 6), HDR_H - 12 };
    if (L.search.w < 40) L.search.w = 0;
    L.foot = H >= 320 ? FOOT_H : 0;
    /* crates: a sidebar, or below NARROW_W a dropdown on the source line */
    L.narrow = W < NARROW_W;
    if (g_view == 0 && !L.narrow && g_set.helper_sidebar) {
        int sw = g_set.helper_sidebar_w;
        if (sw > W - 250) sw = W - 250;
        if (sw < SIDE_MIN) sw = SIDE_MIN;
        L.side_w = sw;
        L.side = (Box){ 0, HDR_H, sw, H - L.foot - HDR_H };
        L.collapse = (Box){ sw - 24, HDR_H + 2, 20, SUB_H - 4 };
        L.grip = (Box){ sw - 3, HDR_H + SUB_H, 7, H - L.foot - HDR_H - SUB_H };
        L.side_y = HDR_H + SUB_H + 2;
        L.side_rows = (H - L.foot - L.side_y) / SRC_H;
        if (L.side_rows < 1) L.side_rows = 1;
        L.x0 = sw + 1;
    } else if (g_view == 0 && !L.narrow) L.collapse = (Box){ 4, HDR_H + 2, 20, SUB_H - 4 };   /* collapsed: » brings it back */
    if (g_view == 0 && L.narrow) {                    /* the source line is the dropdown's button */
        L.srcline = (Box){ 4, HDR_H + 1, W - 8, SUB_H - 2 };
        int dw = W - 16 < 300 ? W - 16 : 300, top = HDR_H + SUB_H;
        int rows = (H - L.foot - top - 8) / SRC_H, n = nsources();
        if (rows > n) rows = n;
        if (rows < 1) rows = 1;
        L.dd = (Box){ 8, top, dw, rows * SRC_H + 4 };
        L.dd_rows = rows;
    }
    /* songs: columns from the right; when narrow KEY goes first, then TIME, then BPM */
    /* RATING goes first of all, and needs more room for the names */
    const int left = L.x0 + 14, right = W - 14, tw = 40, kw = 36, bw = 48, rw = RATE_W, gap = 10, need = 150;
    L.show_bpm = L.show_key = L.show_time = L.show_rate = 1;
    for (;;) {
        int used = (L.show_time ? tw + gap : 0) + (L.show_key ? kw + gap : 0) + (L.show_bpm ? bw + gap : 0) + (L.show_rate ? rw + gap : 0);
        if (right - used - left >= need + (L.show_rate ? 40 : 0) || !L.show_bpm) break;
        if (L.show_rate) L.show_rate = 0; else if (L.show_key) L.show_key = 0; else if (L.show_time) L.show_time = 0; else L.show_bpm = 0;
    }
    int r = right;
    if (L.show_time) { L.time_r = r; r -= tw + gap; }
    if (L.show_key)  { L.key_r = r;  r -= kw + gap; }
    if (L.show_bpm)  { L.bpm_r = r;  r -= bw + gap; }
    if (L.show_rate) { r -= rw; L.rate_x = r; r -= gap; }
    int flex = r - left;
    L.art_x = left; L.art_w = flex * 2 / 5 - 10;
    L.tit_x = left + flex * 2 / 5; L.tit_w = r - L.tit_x;
    int cy = HDR_H + SUB_H;
    L.hdr[SORT_ARTIST] = (Box){ L.art_x - 4, cy, L.tit_x - L.art_x, COLS_H };
    L.hdr[SORT_TITLE] = (Box){ L.tit_x - 4, cy, r - L.tit_x + 4, COLS_H };
    if (L.show_bpm) L.hdr[SORT_BPM] = (Box){ L.bpm_r - bw, cy, bw + 4, COLS_H };
    if (L.show_key) L.hdr[SORT_KEY] = (Box){ L.key_r - kw, cy, kw + 4, COLS_H };
    if (L.show_time) L.hdr[SORT_LEN] = (Box){ L.time_r - tw, cy, tw + 4, COLS_H };
    if (L.show_rate) L.hdr[SORT_RATING] = (Box){ L.rate_x - 4, cy, rw + 8, COLS_H };
    L.list_y = HDR_H + SUB_H + COLS_H + 2;
    L.list_rows = (H - L.foot - L.list_y) / ROW_H;
    if (L.list_rows < 1) L.list_rows = 1;
    /* samples: a 4 x 4 grid; 2 x 8 or one column when the window is tall and narrow */
    L.gap = 6; L.px = 6; L.py = HDR_H + SUB_H + 6;
    int aw = W - 12, ah = H - L.py - 6;
    double ratio = (double)ah / (aw > 1 ? aw : 1);
    L.pcols = ratio > 2.5 ? 1 : ratio > 1.4 ? 2 : 4;
    int prow = SMP_SLOTS / L.pcols;
    L.pw = (aw - L.gap * (L.pcols - 1)) / L.pcols;
    L.ph = (ah - L.gap * (prow - 1)) / prow;
    L.bank = (Box){ 6, HDR_H, 0, SUB_H };            /* width set when drawn */
}

/* the source row under x, y: 0 FOLDERS, 1.. crates, crates + 1 "+ New crate", -1 none */
static int src_at(int x, int y) {
    if (!L.side_w || !in_box(&L.side, x, y) || y < L.side_y || x >= L.side_w - 3) return -1;
    int s = g_side_scroll + (y - L.side_y) / SRC_H;
    return s < nsources() ? s : -1;
}
static int dd_at(int x, int y) {
    if (!g_dd_open || !in_box(&L.dd, x, y)) return -1;
    int s = g_dd_scroll + (y - L.dd.y - 2) / SRC_H;
    return s >= 0 && s < nsources() ? s : -1;
}

/* the source row to highlight: the one open, or where the crate knob is while it turns */
static int source_active(void) { int p = source_pending(); return p >= 0 ? p : source_index(); }

/* clamp a source list's scroll, and bring the highlighted row into view when the
 * highlight moved to another source (the first draw counts). A row that was in view
 * stays in view when the list changes around it (resized, crates added, deleted or
 * renamed). Else the scroll is the mouse wheel's. */
static void source_follow(int *scroll, SrcSeen *s, int rows) {
    int n = nsources(), a = source_active();
    const char *name = a > 0 ? crate_name(a - 1) : "";
    if (!g_drag.dragging || !s->set) {                /* not under a song being dragged onto a crate: after the drop */
        int moved = !s->set || strcmp(name, s->name) != 0;
        if (moved || (s->in_view && (a != s->active || rows != s->rows))) {
            if (a < *scroll) *scroll = a;
            if (a >= *scroll + rows) *scroll = a - rows + 1;
        }
        s->set = 1; s->active = a; s->rows = rows;
        str_copy(s->name, sizeof s->name, name);
    }
    if (*scroll > n - rows) *scroll = n - rows;
    if (*scroll < 0) *scroll = 0;
    s->in_view = a >= *scroll && a < *scroll + rows;
}

/* open the narrow layout's dropdown, on the current source (scrolled now, not at the
 * next draw: a drag hit-tests the rows before that) */
static void dd_open(void) {
    g_dd_open = 1; g_dd_scroll = 0;
    memset(&g_dd_seen, 0, sizeof g_dd_seen);
    source_follow(&g_dd_scroll, &g_dd_seen, L.dd_rows);
}

/* ---- drawing ------------------------------------------------------------------------ */
static UiCol C_(int w) { return ui_color(w); }
static void rtext(int bold, int px, int xr, int y, UiCol c, const char *s) { ui_text(bold, px, xr - ui_text_w(bold, px, s), y, c, s); }
static void tri(int cx, int y, int up, int size, UiCol c) {   /* a small filled triangle */
    for (int k = 0; k < size; k++) { int w = up ? 2 * k + 1 : 2 * (size - 1 - k) + 1; ui_fill(cx - w / 2, y + k, w, 1, c); }
}
static void tri_right(int x, int cy, int size, UiCol c) {
    for (int k = 0; k < size; k++) { int h = 2 * (size - 1 - k) + 1; ui_fill(x + k, cy - h / 2, 1, h, c); }
}
static void folder_icon(int x, int y, UiCol ic, UiCol hole) {
    ui_fill(x, y, 7, 3, ic); ui_fill(x, y + 2, 18, 11, ic); ui_fill(x + 1, y + 4, 16, 8, hole);
}
static void crate_icon(int x, int y, UiCol ic) {          /* a small box with a lid line */
    ui_frame(x, y + 2, 14, 11, ic); ui_fill(x, y + 2, 14, 3, ic); ui_fill(x + 5, y + 7, 4, 2, ic);
}

static void draw_header(void) {
    UiCol bg = C_(UC_BG), panel = C_(UC_PANEL), line = C_(UC_LINE), text = C_(UC_TEXT), dim = C_(UC_DIM), faint = C_(UC_FAINT);
    ui_fill(0, 0, L.W, HDR_H, panel);
    static const char *TABS[2] = { "SONGS", "SAMPLES" };
    for (int i = 0; i < 2; i++) {
        Box *b = &L.tab[i];
        if (i == g_view) { ui_fill(b->x, b->y, b->w, b->h, C_(UC_SEL)); ui_fill(b->x, b->y + b->h - 2, b->w, 2, text); }
        ui_text(1, 13, b->x + 10, b->y + 3, i == g_view ? text : dim, TABS[i]);
    }
    if (g_view == 0 && L.search.w) {                  /* search box */
        Box *s = &L.search;
        int typing = g_focus && !g_edit.mode;
        ui_fill(s->x, s->y, s->w, s->h, bg);
        ui_frame(s->x, s->y, s->w, s->h, typing ? dim : line);
        int tx = s->x + 7, ty = s->y + 3;
        if (g_filter[0]) {
            float fw = ui_text_w(0, 13, g_filter);
            if (fw > s->w - 16) {                         /* long: show its end */
                const char *p = g_filter;
                while (*p && ui_text_w(0, 13, p) > s->w - 16) { p++; while ((*p & 0xC0) == 0x80) p++; }
                fw = ui_text(0, 13, tx, ty, text, p);
            } else ui_text(0, 13, tx, ty, text, g_filter);
            if (typing) ui_fill(tx + (int)fw + 1, s->y + 4, 1, s->h - 8, text);
        } else {
            ui_text_fit(0, 13, tx, ty, s->w - 12, faint, s->w > 130 ? "type to search" : "search");
            if (typing) ui_fill(tx - 2, s->y + 4, 1, s->h - 8, dim);
        }
    }
    /* pin: always on top */
    Box *p = &L.pin;
    UiCol pc = g_top ? C_(UC_LOOP) : faint;
    if (g_top) ui_fill(p->x, p->y, p->w, p->h, C_(UC_SEL));
    ui_frame(p->x, p->y, p->w, p->h, g_top ? pc : line);
    int cx = p->x + p->w / 2, y0 = p->y + 4;
    ui_fill(cx - 5, y0, 10, 3, pc);                     /* head */
    ui_fill(cx - 3, y0 + 3, 6, 5, pc);                  /* body */
    ui_fill(cx - 6, y0 + 8, 12, 2, pc);                 /* collar */
    ui_fill(cx, y0 + 10, 1, 5, pc);                     /* needle */
}

static void fmt_len(char *b, size_t n, double s) { snprintf(b, n, "%d:%02d", (int)(s / 60), (int)s % 60); }

/* an inline text field (a new crate's name, a rename) */
static void edit_field(int x, int y, int w, int h) {
    UiCol text = C_(UC_TEXT);
    ui_fill(x, y, w, h, C_(UC_BG));
    ui_frame(x, y, w, h, C_(UC_LOOP));
    const char *p = g_edit.buf;
    while (*p && ui_text_w(0, 13, p) > w - 12) { p++; while ((*p & 0xC0) == 0x80) p++; }
    if (g_edit.all && p[0]) ui_fill(x + 4, y + 3, (int)ui_text_w(0, 13, p) + 2, h - 6, C_(UC_SEL));   /* selected */
    float fw = p[0] ? ui_text(0, 13, x + 5, y + (h - 16) / 2, text, p) : 0;
    if (!p[0]) ui_text_fit(0, 13, x + 5, y + (h - 16) / 2, w - 10, C_(UC_FAINT), g_edit.mode == 1 ? "name, then Enter" : "new name, then Enter");
    ui_fill(x + 5 + (int)fw + 1, y + 4, 1, h - 8, text);
}

/* one source row: FOLDERS, a crate (name, count), "+ New crate" */
static void draw_source_row(int s, int x, int y, int w, int active, int hover_drop) {
    UiCol text = C_(UC_TEXT), dim = C_(UC_DIM), faint = C_(UC_FAINT);
    int nc = crates_count();
    if (active) { ui_fill(x, y, w, SRC_H - 1, C_(UC_SEL)); ui_fill(x, y, 3, SRC_H - 1, text); }
    if (hover_drop) { ui_fill(x, y, w, SRC_H - 1, C_(UC_SEL)); ui_frame(x, y, w, SRC_H - 1, C_(UC_GOOD)); }
    if (s == 0) {
        folder_icon(x + 8, y + 5, active ? text : dim, active ? C_(UC_SEL) : C_(UC_BG));
        ui_text_fit(1, 13, x + 32, y + 4, w - 36, active ? text : dim, "FOLDERS");
        return;
    }
    if (s == nc + 1) {
        if (g_edit.mode == 1) { edit_field(x + 4, y + 1, w - 8, SRC_H - 3); return; }
        ui_text_fit(0, 13, x + 10, y + 4, w - 14, faint, "+ New crate");
        return;
    }
    int ci = s - 1;
    if (g_edit.mode == 2 && g_edit.crate == ci) { edit_field(x + 4, y + 1, w - 8, SRC_H - 3); return; }
    char cnt[16]; snprintf(cnt, sizeof cnt, "%d", crate_ntracks(ci));
    float cw = ui_text_w(0, 13, cnt);
    crate_icon(x + 10, y + 5, hover_drop ? C_(UC_GOOD) : active ? text : faint);
    ui_text_fit(0, 13, x + 32, y + 4, w - 40 - cw, active || hover_drop ? text : dim, crate_name(ci));
    rtext(0, 13, x + w - 6, y + 4, faint, cnt);
}

static void draw_sidebar(void) {
    if (!L.side_w) return;
    UiCol line = C_(UC_LINE), faint = C_(UC_FAINT), dim = C_(UC_DIM);
    ui_fill(L.side.x, L.side.y, L.side.w, L.side.h, C_(UC_PANEL));
    ui_fill(L.side_w, L.side.y, 1, L.side.h, line);
    ui_text(0, 13, 8, HDR_H + 3, faint, "LIBRARY");
    /* « collapse */
    Box *c = &L.collapse;
    for (int k = 0; k < 2; k++) {                     /* two small left-pointing chevrons */
        int bx = c->x + 5 + k * 6, cy = c->y + c->h / 2;
        for (int j = 0; j < 4; j++) { ui_fill(bx + j, cy - j, 1, 1, dim); ui_fill(bx + j, cy + j, 1, 1, dim); }
    }
    int n = nsources(), active = source_active();
    source_follow(&g_side_scroll, &g_side_seen, L.side_rows);
    for (int r = 0; r < L.side_rows && g_side_scroll + r < n; r++) {
        int s = g_side_scroll + r;
        draw_source_row(s, 0, L.side_y + r * SRC_H, L.side_w - 1, s == active,
                        g_drag.dragging && g_drag.hover == s && s >= 1 && s <= crates_count());
    }
    if (n > L.side_rows) {                            /* its scrollbar */
        int th = L.side_rows * SRC_H, bh = th * L.side_rows / n; if (bh < 12) bh = 12;
        int by = L.side_y + (th - bh) * g_side_scroll / (n - L.side_rows);
        ui_fill(L.side_w - 4, by, 2, bh, line);
    }
}

static void draw_songs(void) {
    UiCol bg = C_(UC_BG), panel = C_(UC_PANEL), line = C_(UC_LINE), text = C_(UC_TEXT), dim = C_(UC_DIM), faint = C_(UC_FAINT);
    char b[256];
    rows_update(); marks_check();
    int x0 = L.x0;
    /* source line: the folder or crate, its counts */
    int pending = 0;
    if (g_lib.mu) SDL_LockMutex(g_lib.mu);            /* state comes from the analysis thread */
    for (int i = 0; i < g_lib.n; i++) if (g_lib.e[i].kind == LIB_TRACK && g_lib.e[i].state == 0 && !g_lib.e[i].missing) pending++;
    if (g_lib.mu) SDL_UnlockMutex(g_lib.mu);
    char miss[32] = "";
    if (g_lib.nmissing) snprintf(miss, sizeof miss, " \xC2\xB7 %d missing", g_lib.nmissing);
    if (g_filter[0]) snprintf(b, sizeof b, "%d of %d", g_nrows, g_lib.n);
    else if (g_nmark > 1) snprintf(b, sizeof b, "%d selected", g_nmark);
    else if (pending && !atomic_load(&g_lib.done)) snprintf(b, sizeof b, "%d tracks \xC2\xB7 analysing %d", g_lib.ntracks, pending);
    else snprintf(b, sizeof b, "%d tracks%s", g_lib.ntracks, miss);
    float cw = ui_text_w(0, 13, b);
    rtext(0, 13, L.W - 10, HDR_H + 3, dim, b);
    const char *name;
    if (g_lib.src == LIBSRC_LIST) name = g_lib.src_name;
    else {
        const char *root = g_lib.root[0] ? g_lib.root : "all drives";
        name = root;
        for (const char *q = root; *q; q++) if ((*q == '/' || *q == '\\') && q[1]) name = q + 1;
    }
    int nx = x0 + 8;
    if (L.narrow) {                                   /* the dropdown's button */
        Box *s = &L.srcline;
        if (g_dd_open) ui_fill(s->x, s->y, s->w, s->h, C_(UC_SEL));
        int fw = (int)(L.W - 18 - cw) - s->x;
        ui_frame(s->x, s->y, fw > 60 ? fw : 60, s->h, line);
        tri(s->x + 10, s->y + 8, 0, 4, dim);
        nx = s->x + 20;
    } else if (!L.side_w && g_view == 0) {            /* sidebar collapsed: » */
        Box *c = &L.collapse;
        for (int k = 0; k < 2; k++) {
            int bx = c->x + 5 + k * 6, cy = c->y + c->h / 2;
            for (int j = 0; j < 4; j++) { ui_fill(bx + 3 - j, cy - j, 1, 1, dim); ui_fill(bx + 3 - j, cy + j, 1, 1, dim); }
        }
        nx = c->x + c->w + 6;
    }
    if (g_lib.src == LIBSRC_LIST) { crate_icon(nx, HDR_H + 3, dim); nx += 20; }
    ui_text_fit(1, 13, nx, HDR_H + 3, L.W - 26 - cw - nx, text, name);
    /* column labels: click to sort; the sorted one is brighter, with an arrow */
    int cy = HDR_H + SUB_H;
    static const char *LBL[NSORT] = { "", "ARTIST", "TITLE", "BPM", "KEY", "TIME", "RATING" };
    for (int c = 1; c < NSORT; c++) {
        if (!L.hdr[c].w) continue;
        int on = g_set.helper_sort == c, right = c >= SORT_BPM && c != SORT_RATING;
        int xr = c == SORT_BPM ? L.bpm_r : c == SORT_KEY ? L.key_r : L.time_r;
        int lx = c == SORT_ARTIST ? L.art_x : c == SORT_TITLE ? L.tit_x : c == SORT_RATING ? L.rate_x : xr - (int)ui_text_w(on, 13, LBL[c]) - (on ? 10 : 0);
        ui_text(on, 13, lx, cy + 2, on ? text : faint, LBL[c]);
        if (on) {
            int ax = right ? xr - 4 : lx + (int)ui_text_w(1, 13, LBL[c]) + 7;
            tri(ax, cy + 7, !g_set.helper_sort_desc, 5, text);
        }
    }
    ui_fill(x0, cy + COLS_H, L.W - x0, 1, line);

    if (g_lib.n == 0 || g_nrows == 0) {
        if (g_filter[0]) snprintf(b, sizeof b, "Nothing matches \"%s\"", g_filter);
        else if (g_lib.src == LIBSRC_LIST) snprintf(b, sizeof b, "This crate is empty");
        else snprintf(b, sizeof b, "No music in this folder");
        ui_text_fit(0, 15, x0 + 14, L.list_y + 14, L.W - 28 - x0, dim, b);
        if (g_filter[0]) ui_text_fit(0, 13, x0 + 14, L.list_y + 38, L.W - 28 - x0, faint, "Esc clears the search");
        else if (g_lib.src == LIBSRC_LIST) ui_text_fit(0, 13, x0 + 14, L.list_y + 38, L.W - 28 - x0, faint, "Drag songs here from FOLDERS, or drop files from Explorer");
    }
    /* keep the selection in view when it moves */
    int rows = L.list_rows, srow = row_of_sel();
    if (g_ui.sel != g_last_sel && srow >= 0) {
        if (srow < g_scroll) g_scroll = srow;
        if (srow >= g_scroll + rows) g_scroll = srow - rows + 1;
    }
    g_last_sel = g_ui.sel;
    if (g_scroll > g_nrows - rows) g_scroll = g_nrows - rows;
    if (g_scroll < 0) g_scroll = 0;

    if (g_lib.mu) SDL_LockMutex(g_lib.mu);            /* bpm / state / duration come from the analysis thread */
    for (int r = 0; r < rows && g_scroll + r < g_nrows; r++) {
        int i = g_rows[g_scroll + r], y = L.list_y + r * ROW_H, sel = i == g_ui.sel, mk = marked(i);
        const LibEntry *e = &g_lib.e[i];
        if (sel || mk) ui_fill(x0, y, L.W - 8 - x0, ROW_H - 1, C_(UC_SEL));
        if (sel) ui_fill(x0, y, 3, ROW_H - 1, text);
        else if (mk) ui_fill(x0, y, 3, ROW_H - 1, dim);
        else ui_fill(x0 + 6, y + ROW_H - 1, L.W - 14 - x0, 1, panel);
        int ty = y + 4;
        if (e->kind == LIB_UP) {                       /* an arrow pointing up */
            UiCol ic = sel ? text : dim;
            int ax = L.art_x + 9, tx = L.art_x + 26;   /* icon, then the name (no deck column any more) */
            for (int k = 0; k < 7; k++) ui_fill(ax - k, y + 6 + k, 2 * k + 1, 1, ic);
            ui_fill(ax - 2, y + 13, 5, 7, ic);
            float w = ui_text(1, 15, tx, ty, text, e->title);
            ui_text_fit(0, 13, tx + w + 12, ty + 2, L.W - 22 - (tx + w + 12), faint, e->artist);
            continue;
        }
        if (e->kind == LIB_DIR) {                      /* a folder */
            folder_icon(L.art_x, y + 7, sel ? text : dim, sel ? C_(UC_SEL) : bg);
            ui_text_fit(0, 15, L.art_x + 26, ty, L.W - 22 - (L.art_x + 26), text, e->title);
            continue;
        }
        if (e->missing) {                             /* not on disk: dimmed, marked, no load buttons */
            ui_text_fit(0, 15, L.art_x, ty, L.art_w, faint, e->artist[0] ? e->artist : "-");
            ui_text_fit(0, 15, L.tit_x, ty, L.tit_w, faint, e->title);
            const char *m = "missing";
            if (L.show_bpm) rtext(1, 13, L.bpm_r, ty + 2, C_(UC_CUE), m);
            else ui_text(1, 13, x0 + 8, ty + 2, C_(UC_CUE), "!");
            if (L.show_time && e->duration > 0) { fmt_len(b, sizeof b, e->duration); rtext(0, 13, L.time_r, ty + 2, faint, b); }
            continue;
        }
        int played = nowplaying_was_played(e->path) && !sel;   /* played this session (15 s on air): greyed names */
        UiCol tc = played ? faint : text;
        ui_text_fit(0, 15, L.art_x, ty, L.art_w, sel ? text : played ? faint : dim, e->artist[0] ? e->artist : "-");
        ui_text_fit(0, 15, L.tit_x, ty, L.tit_w, tc, e->title);
        if (L.show_bpm) {
            if (e->state == 1) { snprintf(b, sizeof b, "%.1f", e->bpm); rtext(1, 15, L.bpm_r, ty, tc, b); }
            else rtext(0, 15, L.bpm_r, ty, faint, e->state == 0 ? "\xE2\x80\xA6" : "-");   /* no tempo found */
        }
        if (L.show_key) {                             /* loaded on a deck and shifted / pitched: the key it sounds in now, in the deck's colour */
            int dk = -1, ek = 0;
            for (int k = 0; k < 2 && dk < 0; k++) {
                const Deck *d = &g_eng.deck[k];
                if (d->track && path_same(d->track->path, e->path) && (ek = deck_key_effective(d)) && ek != deck_key(d)) dk = k;
            }
            if (dk >= 0) rtext(1, 13, L.key_r, ty + 2, C_(dk ? UC_DECK_B : UC_DECK_A), key_text(ek));
            else if (e->key_id || e->key[0]) rtext(0, 13, L.key_r, ty + 2, dim, entry_key(e));
        }
        if (L.show_time && e->duration > 0) { fmt_len(b, sizeof b, e->duration); rtext(0, 13, L.time_r, ty + 2, dim, b); }
        Rating rt;
        int sy = y + (ROW_H - STAR_H) / 2 - 1, own = L.show_rate && !ratings_on();
        if (own && i == g_hover && g_hover_star > 0) {    /* what a click there gives: those stars, or none (the same star clears) */
            int cur = myrate_get(e->artist, e->title);
            ui_stars_col(L.rate_x, sy, STAR_H, cur == g_hover_star ? 0 : 2 * g_hover_star, dim, line);
        } else if (L.show_rate && rating_shown(e->artist, e->title, &rt) && rt.votes > 0) {
            float w = ui_stars(L.rate_x, sy, STAR_H, rt.halves, sel ? dim : line);
            if (rt.certified) ui_fill(L.rate_x + 1, y + (ROW_H + STAR_H) / 2 + 1, (int)w - 2, 1, (UiCol){ 245, 184, 46, 255 });   /* certified: a thin gold line */
            if (!rt.mine) {                               /* votes: the ratings file's */
                snprintf(b, sizeof b, "%d", rt.votes > 999 ? 999 : rt.votes);
                ui_text(0, 13, L.rate_x + w + 5, ty + 2, faint, b);
            }
        } else if (own && (sel || i == g_hover)) ui_stars(L.rate_x, sy, STAR_H, 0, line);   /* unrated: faint empty stars to click */
        /* (a ratings file shown: unrated stays blank, as before) */
    }
    if (g_lib.mu) SDL_UnlockMutex(g_lib.mu);
    if (g_nrows > rows) {                              /* scrollbar */
        int th = rows * ROW_H - 2, bh = th * rows / g_nrows; if (bh < 16) bh = 16;
        int by = L.list_y + (th - bh) * g_scroll / (g_nrows - rows);
        ui_fill(L.W - 6, L.list_y, 4, th, line);
        ui_fill(L.W - 6, by, 4, bh, dim);
    }
    ui_text_flush();
    draw_sidebar();
    if (L.foot) {
        int fy = L.H - L.foot;
        ui_fill(0, fy, L.W, L.foot, panel);
        ui_text_fit(0, 13, 8, fy + 2, L.W - 16, faint, g_lib.src == LIBSRC_LIST
            ? "drag onto a crate  \xC2\xB7  right-click: menu  \xC2\xB7  Del: remove from crate  \xC2\xB7  Backspace: folders  \xC2\xB7  F3: decks"
            : "click: select  \xC2\xB7  drag onto a crate  \xC2\xB7  right-click: menu  \xC2\xB7  Enter: open folder  \xC2\xB7  F3: decks");
    }
}

/* the narrow layout's source list, over the songs */
static void draw_dropdown(void) {
    if (!g_dd_open || !L.narrow || g_view != 0) return;
    Box *d = &L.dd;
    int n = nsources(), active = source_active();
    source_follow(&g_dd_scroll, &g_dd_seen, L.dd_rows);
    ui_fill(d->x + 3, d->y + 3, d->w, d->h, C_(UC_BG));   /* shadow-ish offset */
    ui_fill(d->x, d->y, d->w, d->h, C_(UC_PANEL));
    ui_frame(d->x, d->y, d->w, d->h, C_(UC_DIM));
    for (int r = 0; r < L.dd_rows && g_dd_scroll + r < n; r++) {
        int s = g_dd_scroll + r;
        draw_source_row(s, d->x + 1, d->y + 2 + r * SRC_H, d->w - 2, s == active,
                        g_drag.dragging && g_drag.hover == s && s >= 1 && s <= crates_count());
    }
}

/* the right-click menu, and its crate list */
static const char *menu_item(int k) {
    if (g_menu.kind == MENU_CRATE) return k == 0 ? "Rename" : "Delete";
    return k == MI_SEND_A ? "Send to deck A" : k == MI_SEND_B ? "Send to deck B" : k == MI_RATE ? "Rate"
         : k == MI_CRATE ? "Add to crate" : "Remove from crate";
}
/* a send item is greyed while its deck plays (a click still says why) */
static int send_off(int k) { return (k == MI_SEND_A || k == MI_SEND_B) && g_eng.deck[k - MI_SEND_A].playing; }
#define RATE_ROWS 6                                   /* the Rate menu: 5 .. 1 stars, Clear */
static int picked_own(void);
static void draw_menu(void) {
    if (!g_menu.open) return;
    UiCol panel = C_(UC_PANEL), text = C_(UC_TEXT), dim = C_(UC_DIM), faint = C_(UC_FAINT);
    int h = g_menu.n * SRC_H + 4;
    ui_fill(g_menu.x + 3, g_menu.y + 3, g_menu.w, h, C_(UC_BG));
    ui_fill(g_menu.x, g_menu.y, g_menu.w, h, panel);
    ui_frame(g_menu.x, g_menu.y, g_menu.w, h, dim);
    for (int k = 0; k < g_menu.n; k++) {
        int y = g_menu.y + 2 + k * SRC_H;
        int tr = g_menu.kind == MENU_TRACK;
        int hl = g_menu.hover == k || (tr && ((k == MI_CRATE && g_menu.sub == 1) || (k == MI_RATE && g_menu.sub == 2)));
        if (hl) ui_fill(g_menu.x + 1, y, g_menu.w - 2, SRC_H - 1, C_(UC_SEL));
        int dis = tr && ((k == MI_CRATE && crates_count() == 0) || send_off(k));
        ui_text(0, 13, g_menu.x + 10, y + 4, dis ? faint : k == 1 && !tr ? C_(UC_CUE) : text, menu_item(k));
        if (tr && send_off(k)) rtext(0, 13, g_menu.x + g_menu.w - 8, y + 4, faint, "playing");
        if (tr && (k == MI_RATE || k == MI_CRATE)) tri_right(g_menu.x + g_menu.w - 14, y + SRC_H / 2, 5, dis ? faint : dim);
        if (tr && k == MI_SEND_B) ui_fill(g_menu.x + 6, y + SRC_H - 1, g_menu.w - 12, 1, faint);   /* decks | the rest */
    }
    if (g_menu.kind == MENU_TRACK && g_menu.sub == 2) {   /* Rate: own stars, for the marked rows or the one */
        int sh = RATE_ROWS * SRC_H + 4, cur = picked_own();
        ui_fill(g_menu.sx + 3, g_menu.sy + 3, g_menu.sw, sh, C_(UC_BG));
        ui_fill(g_menu.sx, g_menu.sy, g_menu.sw, sh, panel);
        ui_frame(g_menu.sx, g_menu.sy, g_menu.sw, sh, dim);
        for (int r = 0; r < RATE_ROWS; r++) {
            int y = g_menu.sy + 2 + r * SRC_H, s = RATE_ROWS - 1 - r;   /* 5, 4, .. 1, then 0 = clear */
            if (g_menu.shover == r) ui_fill(g_menu.sx + 1, y, g_menu.sw - 2, SRC_H - 1, C_(UC_SEL));
            if (s > 0) ui_stars(g_menu.sx + 10, y + (SRC_H - STAR_H) / 2 - 1, STAR_H, 2 * s, C_(UC_LINE));
            else ui_text(0, 13, g_menu.sx + 10, y + 4, cur > 0 ? text : faint, "Clear rating");
            if (cur == s && s > 0) rtext(0, 13, g_menu.sx + g_menu.sw - 8, y + 4, dim, "yours");
        }
    }
    if (g_menu.kind == MENU_TRACK && g_menu.sub == 1) {
        int n = crates_count(), sh = (n ? g_menu.srows : 1) * SRC_H + 4;
        ui_fill(g_menu.sx + 3, g_menu.sy + 3, g_menu.sw, sh, C_(UC_BG));
        ui_fill(g_menu.sx, g_menu.sy, g_menu.sw, sh, panel);
        ui_frame(g_menu.sx, g_menu.sy, g_menu.sw, sh, dim);
        if (!n) ui_text(0, 13, g_menu.sx + 10, g_menu.sy + 6, faint, "No crates yet: + New crate");
        int oc = open_crate();
        for (int r = 0; r < g_menu.srows && g_menu.sscroll + r < n; r++) {
            int ci = g_menu.sscroll + r, y = g_menu.sy + 2 + r * SRC_H;
            if (g_menu.shover == ci) ui_fill(g_menu.sx + 1, y, g_menu.sw - 2, SRC_H - 1, C_(UC_SEL));
            char cnt[16]; snprintf(cnt, sizeof cnt, "%d", crate_ntracks(ci));
            float cw = ui_text_w(0, 13, cnt);
            crate_icon(g_menu.sx + 8, y + 5, ci == oc ? faint : dim);
            ui_text_fit(0, 13, g_menu.sx + 28, y + 4, g_menu.sw - 40 - cw, ci == oc ? faint : text, crate_name(ci));
            rtext(0, 13, g_menu.sx + g_menu.sw - 8, y + 4, faint, cnt);
        }
        if (n > g_menu.srows) {                       /* more below / above */
            if (g_menu.sscroll > 0) tri(g_menu.sx + g_menu.sw / 2, g_menu.sy + 1, 1, 3, dim);
            if (g_menu.sscroll + g_menu.srows < n) tri(g_menu.sx + g_menu.sw / 2, g_menu.sy + sh - 4, 0, 3, dim);
        }
    }
}

static void draw_ask(void) {
    if (!g_ask.open) return;
    UiCol text = C_(UC_TEXT), dim = C_(UC_DIM);
    int w = L.W - 40 < 340 ? L.W - 40 : 340, h = 118, x = (L.W - w) / 2, y = (L.H - h) / 2;
    ui_fill(0, 0, L.W, L.H, (UiCol){ 0, 0, 0, 110 });
    ui_fill(x, y, w, h, C_(UC_PANEL));
    ui_frame(x, y, w, h, dim);
    char b[200]; snprintf(b, sizeof b, "Delete the crate \"%s\"?", crate_name(g_ask.crate));
    ui_text_fit(1, 15, x + 14, y + 12, w - 28, text, b);
    ui_text_fit(0, 13, x + 14, y + 38, w - 28, dim, "Only the crate goes. The songs stay on disk.");
    Box del = { x + w - 190, y + h - 40, 84, 28 }, can = { x + w - 98, y + h - 40, 84, 28 };
    ui_fill(del.x, del.y, del.w, del.h, C_(UC_CUE));
    ui_text(1, 13, del.x + (del.w - ui_text_w(1, 13, "DELETE")) / 2, del.y + 6, C_(UC_BG), "DELETE");
    ui_frame(can.x, can.y, can.w, can.h, dim);
    ui_text(1, 13, can.x + (can.w - ui_text_w(1, 13, "CANCEL")) / 2, can.y + 6, text, "CANCEL");
    ui_text_fit(0, 13, x + 14, y + h - 34, w - 220, C_(UC_FAINT), "Enter / Esc");
}

static void draw_toast(void) {
    if (!g_toast[0] || (Sint32)(SDL_GetTicks() - g_toast_until) >= 0) { g_toast[0] = 0; return; }
    float tw = ui_text_w(0, 15, g_toast);
    int w = (int)tw + 30; if (w > L.W - 20) w = L.W - 20;   /* +2: (int) rounds the width down and the fit would cut */
    int h = 30, x = (L.W - w) / 2, y = L.H - L.foot - h - 10;
    ui_fill(x, y, w, h, C_(UC_PANEL));
    ui_frame(x, y, w, h, C_(UC_GOOD));
    ui_text_fit(0, 15, x + 14, y + 6, w - 26, C_(UC_TEXT), g_toast);
}

static void draw_ghost(void) {
    if (!g_drag.dragging) return;
    int idx[2]; int n = g_nmark ? g_nmark : 1;
    char b[300];
    if (n > 1) snprintf(b, sizeof b, "%d tracks", n);
    else if (picked(idx, 1) == 1) {
        const LibEntry *e = &g_lib.e[idx[0]];
        if (e->artist[0]) snprintf(b, sizeof b, "%.120s - %.120s", e->artist, e->title); else snprintf(b, sizeof b, "%.200s", e->title);
    } else b[0] = 0;
    float tw = ui_text_w(0, 13, b);
    int w = (int)tw + 34; if (w > 280) w = 280;
    int x = g_drag.x + 14, y = g_drag.y + 10;
    if (x + w > L.W - 2) x = L.W - 2 - w;
    if (y + 24 > L.H - 2) y = L.H - 26;
    int ok = g_drag.hover >= 1 && g_drag.hover <= crates_count();
    ui_fill(x, y, w, 24, C_(UC_PANEL));
    ui_frame(x, y, w, 24, ok ? C_(UC_GOOD) : C_(UC_DIM));
    crate_icon(x + 6, y + 4, ok ? C_(UC_GOOD) : C_(UC_DIM));
    ui_text_fit(0, 13, x + 26, y + 4, w - 32, C_(UC_TEXT), b);
}

/* "03 Air Horn.wav" -> "Air Horn" */
static void pad_name(const char *f, char *o, size_t n) {
    str_copy(o, n, f);
    char *dot = strrchr(o, '.'); if (dot && dot != o) *dot = 0;
    char *p = o;
    while (*p >= '0' && *p <= '9') p++;
    if (p > o && (*p == ' ' || *p == '_' || *p == '-' || *p == '.')) {
        char *q = p; while (*q == ' ' || *q == '_' || *q == '-' || *q == '.') q++;
        if (*q) memmove(o, q, strlen(q) + 1);
    }
}

static void draw_samples(void) {
    UiCol bg = C_(UC_BG), panel = C_(UC_PANEL), line = C_(UC_LINE), text = C_(UC_TEXT), dim = C_(UC_DIM), faint = C_(UC_FAINT);
    char b[128], nm[96];
    int bank = g_smp_bank, loaded = 0;
    for (int s = 0; s < SMP_SLOTS; s++) loaded += sampler_slot_name(bank, s) != NULL;
    snprintf(b, sizeof b, "BANK %d", bank + 1);
    float bw = ui_text(1, 15, 8, HDR_H + 2, text, b);
    L.bank.w = (int)bw + 14;
    if (!sampler_ready()) snprintf(b, sizeof b, "loading\xE2\x80\xA6");
    else snprintf(b, sizeof b, "%d / %d loaded", loaded, SMP_SLOTS);
    rtext(0, 13, L.W - 10, HDR_H + 3, dim, b);
    uint64_t mask = sampler_playing_mask();
    for (int s = 0; s < SMP_SLOTS; s++) {
        int c = s % L.pcols, r = s / L.pcols;
        int x = L.px + c * (L.pw + L.gap), y = L.py + r * (L.ph + L.gap);
        const char *f = sampler_slot_name(bank, s);
        int on = f && (mask >> (bank * SMP_SLOTS + s) & 1);
        UiCol fc = on ? C_(UC_CUE) : f ? panel : bg;
        ui_fill(x, y, L.pw, L.ph, fc);
        ui_frame(x, y, L.pw, L.ph, on ? C_(UC_CUE) : line);
        snprintf(b, sizeof b, "%d", s + 1);
        UiCol numc = on ? bg : f ? dim : faint;
        if (f) pad_name(f, nm, sizeof nm); else snprintf(nm, sizeof nm, "empty");
        UiCol namec = on ? bg : f ? text : faint;
        if (L.ph >= 46) {                              /* number in the corner, name in the middle */
            ui_text(1, 13, x + 6, y + 4, numc, b);
            int nw = (int)ui_text_w(0, 15, nm);
            int maxw = L.pw - 12, tx = nw < maxw ? x + (L.pw - nw) / 2 : x + 6;
            ui_text_fit(0, 15, tx, y + L.ph / 2 - 6, maxw, namec, nm);
        } else {                                       /* short pads: one line */
            int ty = y + (L.ph - 16) / 2;
            float w = ui_text(1, 13, x + 6, ty + 1, numc, b);
            ui_text_fit(0, 15, x + 14 + w, ty, L.pw - 20 - w, namec, nm);
        }
    }
}

static void draw(void) {
    int W, H;
    if (SDL_GetRendererOutputSize(g_hr, &W, &H) != 0) return;
    layout(W, H);
    ui_target_push(g_hr, g_hat);
    UiCol bg = ui_color(UC_BG);
    SDL_SetRenderDrawColor(g_hr, bg.r, bg.g, bg.b, 255);
    SDL_RenderClear(g_hr);
    draw_header();
    /* text is batched and drawn at a flush: flush before each layer that covers the list */
    if (g_view == 0) {
        draw_songs();
        ui_text_flush(); draw_dropdown();
        ui_text_flush(); draw_menu();
        ui_text_flush(); draw_ghost();
    } else draw_samples();
    ui_text_flush(); draw_toast();
    ui_text_flush(); draw_ask();
    ui_target_pop();
}

/* what the helper shows, folded into one number: redraw when it changes */
static uint64_t signature(int W, int H) {
    uint64_t h = 1469598103934665603ull;
    #define MIX(v) (h = (h ^ (uint64_t)(v)) * 1099511628211ull)
    MIX(g_ui.sel); MIX(g_lib.n); MIX((uintptr_t)g_lib.e); MIX(g_lib.gen); MIX(atomic_load(&g_lib.done)); MIX(g_view);
    MIX(ui_skin_gen()); MIX(nowplaying_played_count()); MIX(g_top); MIX(g_focus); MIX(g_scroll); MIX(W); MIX(H);
    MIX(g_ver); MIX(crates_count()); MIX(g_toast[0] != 0); MIX(source_pending()); MIX(g_lib.infos);
    for (int k = 0; k < 2; k++) { MIX((uintptr_t)g_eng.deck[k].track); MIX(g_eng.deck[k].load_seq); MIX(deck_key_effective(&g_eng.deck[k])); MIX(g_eng.deck[k].playing); }
    MIX(atomic_load(&g_lib.notes)); MIX(g_set.key_notation);
    for (const char *p = g_filter; *p; p++) MIX(*p);
    if (g_view == 1) { MIX(g_smp_bank); MIX(atomic_load(&g_smp_loaded)); MIX(sampler_ready()); MIX(sampler_playing_mask()); }
    #undef MIX
    return h;
}

void helper_frame(double now) {
    if (!g_hw || !g_vis || (SDL_GetWindowFlags(g_hw) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN))) return;
    int W, H; SDL_GetRendererOutputSize(g_hr, &W, &H);
    uint64_t s = signature(W, H);
    int anim = !atomic_load(&g_lib.done) || (g_view == 1 && !sampler_ready()) || g_toast[0];
    int due = g_dirty || s != g_sig || (anim && now - g_last_draw >= 0.1);
    if (!due || now - g_last_draw < 1.0 / 30) return;
    draw();
    SDL_RenderPresent(g_hr);
    g_sig = signature(W, H);                          /* drawing may have moved the scroll */
    g_dirty = 0; g_last_draw = now;
}

/* every frame, shown or not: new BPMs re-sort a BPM / length sort (the scroll stays) */
void helper_poll(double now) {
    if (!helper_exists() || g_view != 0) return;
    if (g_rows_gen == g_lib.gen) resort(now);
    if (g_rows_rgen != ratings_gen()) {               /* new ratings: new stars, and a rating sort again */
        if (g_set.helper_sort == SORT_RATING && g_rows_gen == g_lib.gen) sort_rows();   /* stale rows: rows_update() sorts them later */
        else g_rows_rgen = ratings_gen();
        touch();
    }
}

/* ---- input --------------------------------------------------------------------------- */
static void menu_close(void) { if (g_menu.open) { g_menu.open = 0; touch(); } }

static void menu_open(int kind, int x, int y, int crate) {
    memset(&g_menu, 0, sizeof g_menu);
    g_menu.open = 1; g_menu.kind = kind; g_menu.crate = crate; g_menu.hover = -1; g_menu.shover = -1;
    g_menu.n = kind == MENU_TRACK ? (open_crate() >= 0 ? MI_REMOVE + 1 : MI_REMOVE) : 2;
    g_menu.row = -1; g_menu.gen = g_lib.gen;
    g_menu.w = kind == MENU_TRACK ? 170 : 120;
    int h = g_menu.n * SRC_H + 4;
    g_menu.x = x + g_menu.w > L.W - 4 ? L.W - 4 - g_menu.w : x;
    g_menu.y = y + h > L.H - 4 ? L.H - 4 - h : y;
    if (g_menu.x < 2) g_menu.x = 2;
    if (g_menu.y < 2) g_menu.y = 2;
    touch();
}
/* kind 1: the crates (Add to crate), 2: the stars (Rate) */
static void sub_open(int kind) {
    g_menu.sub = kind; g_menu.sscroll = 0; g_menu.shover = -1;
    if (kind == 2) g_menu.srows = RATE_ROWS;
    else if (crates_count() == 0) g_menu.srows = 1;
    else {
        int rows = (L.H - 12) / SRC_H; if (rows > crates_count()) rows = crates_count(); if (rows < 1) rows = 1;
        g_menu.srows = rows;
    }
    int want = kind == 2 ? 150 : 200;
    g_menu.sw = want < L.W - 8 ? want : L.W - 8;
    int sh = g_menu.srows * SRC_H + 4;
    g_menu.sx = g_menu.x + g_menu.w - 2;
    if (g_menu.sx + g_menu.sw > L.W - 2) g_menu.sx = g_menu.x - g_menu.sw + 2;   /* no room on the right: on the left */
    if (g_menu.sx < 2) g_menu.sx = 2;
    g_menu.sy = g_menu.y + (kind == 2 ? MI_RATE : MI_CRATE) * SRC_H;   /* beside its item */
    if (g_menu.sy + sh > L.H - 4) g_menu.sy = L.H - 4 - sh;
    if (g_menu.sy < 2) g_menu.sy = 2;
    touch();
}
static int sub_at(int x, int y) {
    if (!g_menu.sub) return -2;
    Box b = { g_menu.sx, g_menu.sy, g_menu.sw, g_menu.srows * SRC_H + 4 };
    if (!in_box(&b, x, y)) return -2;
    if (g_menu.sub == 2) { int r = (y - g_menu.sy - 2) / SRC_H; return r >= 0 && r < RATE_ROWS ? r : -1; }
    int ci = g_menu.sscroll + (y - g_menu.sy - 2) / SRC_H;
    return ci >= 0 && ci < crates_count() ? ci : -1;
}
static int item_at(int x, int y) {
    Box b = { g_menu.x, g_menu.y, g_menu.w, g_menu.n * SRC_H + 4 };
    if (!in_box(&b, x, y)) return -2;
    int k = (y - g_menu.y - 2) / SRC_H;
    return k >= 0 && k < g_menu.n ? k : -1;
}

/* own stars for library entries: one save, a toast */
static void rate_entries(const int *idx, int n, int stars) {
    if (n <= 0) return;
    if (!myrate_writable()) { helper_toast("Own ratings are off: my_ratings.json could not be read"); return; }
    const char **a = malloc(sizeof(char *) * (size_t)n * 2);
    if (!a) return;
    const char **t = a + n;
    for (int k = 0; k < n; k++) { a[k] = g_lib.e[idx[k]].artist; t[k] = g_lib.e[idx[k]].title; }
    int changed = 0, r = myrate_set(a, t, n, stars, &changed);
    free(a);
    int chat = ratings_on();                          /* the column shows the chat's stars: say whose these are */
    const char *ss = stars > 1 ? "s" : "";
    if (r != 0) helper_toast("Own ratings are off: my_ratings.json could not be read");
    else if (!changed) ;                              /* nothing changed: no toast (a failed save toasts by itself) */
    else if (n == 1 && stars) { if (chat) helper_toast("Your rating: %d star%s", stars, ss); else helper_toast("Rated %d star%s", stars, ss); }
    else if (n == 1) helper_toast(chat ? "Your rating cleared" : "Rating cleared");
    else if (stars) { if (chat) helper_toast("Your rating for %d songs: %d star%s", changed, stars, ss); else helper_toast("Rated %d songs: %d star%s", changed, stars, ss); }
    else helper_toast("Cleared the rating of %d songs", changed);
    touch();
}
/* the own rating the picked rows share, -1 when they differ (or none are picked) */
static int picked_own(void) {
    int cap = g_lib.n > 0 ? g_lib.n : 1, *all = malloc(sizeof(int) * cap), s = -1;
    if (!all) return -1;
    int n = picked(all, cap);
    for (int k = 0; k < n; k++) {
        int v = myrate_get(g_lib.e[all[k]].artist, g_lib.e[all[k]].title);
        if (k == 0) s = v; else if (v != s) { s = -1; break; }
    }
    free(all);
    return s;
}
/* the star (1..5) at x in the RATING column, 0 none */
static int star_at(int x) {
    if (!L.show_rate) return 0;
    int step = STAR_H + 2, w = 5 * step - 2;
    if (x < L.rate_x || x >= L.rate_x + w) return 0;  /* exactly the first star to the last: no rating by a near miss */
    int k = (x - L.rate_x) / step + 1;
    return k < 1 ? 1 : k > 5 ? 5 : k;
}

/* a click while the menu is open: an item, or anywhere else closes it */
/* song i to deck k as LOAD_A / LOAD_B do it (a playing deck refuses, a missing file says so) */
static void send_to_deck(int i, int k, const char *how) {
    g_ui.sel = i; if (g_nmark) g_mark_sel = i;        /* marks stay */
    od2_log("helper: %s deck %c: %s", how, 'A' + k, g_lib.e[i].path);
    const Deck *d = &g_eng.deck[k];
    unsigned seq0 = (unsigned)d->load_seq;
    browse_load(k);
    if ((unsigned)d->load_seq != seq0) helper_toast("Deck %c: %s", 'A' + k, g_lib.e[i].title);
    touch();
}

static void menu_click(int x, int y) {
    int ci = sub_at(x, y);
    if (ci >= 0) {
        int cap = g_lib.n > 0 ? g_lib.n : 1, *all = malloc(sizeof(int) * cap);
        if (all) {
            int n = picked(all, cap);
            if (g_menu.sub == 2) rate_entries(all, n, RATE_ROWS - 1 - ci); else add_entries(ci, all, n);
            free(all);
        }
        menu_close(); return;
    }
    if (ci == -1) return;                             /* the crate list's edge */
    int k = item_at(x, y);
    if (k < 0) { menu_close(); return; }
    if (g_menu.kind == MENU_CRATE) {
        int c = g_menu.crate;
        menu_close();
        if (k == 0) edit_start(2, c);
        else { g_ask.open = 1; g_ask.crate = c; touch(); }
        return;
    }
    if (k == MI_CRATE) { if (crates_count()) sub_open(1); return; }
    if (k == MI_RATE) { sub_open(2); return; }
    if (k == MI_SEND_A || k == MI_SEND_B) {           /* the right-clicked song, as LOAD_A / LOAD_B (refusals included) */
        int i = g_menu.row;
        menu_close();
        if (g_menu.gen != g_lib.gen || i < 0 || i >= g_lib.n || g_lib.e[i].kind != LIB_TRACK) { helper_toast("The list changed -- right-click the song again"); return; }
        send_to_deck(i, k - MI_SEND_A, "send to");
        return;
    }
    menu_close();
    remove_picked();
}

static void ask_answer(int yes) {
    int c = g_ask.crate;
    g_ask.open = 0;
    if (yes) delete_crate(c);
    touch();
}

static void key_down(const SDL_Keysym *k, int repeat) {
    SDL_Keycode sym = k->sym;
    int ctrl = (k->mod | SDL_GetModState()) & KMOD_CTRL;
    if (g_ask.open) {                                 /* the delete question takes every key */
        if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) ask_answer(1);
        else if (sym == SDLK_ESCAPE) ask_answer(0);
        return;
    }
    if (g_edit.mode) {                                /* typing a crate's name */
        if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) edit_commit();
        else if (sym == SDLK_ESCAPE) { g_edit.mode = 0; touch(); }
        else if (sym == SDLK_BACKSPACE && g_edit.all) { g_edit.buf[0] = 0; g_edit.all = 0; touch(); }
        else if (sym == SDLK_LEFT || sym == SDLK_RIGHT || sym == SDLK_HOME || sym == SDLK_END) { if (g_edit.all) { g_edit.all = 0; touch(); } }
        else if (sym == SDLK_BACKSPACE) {
            size_t n = strlen(g_edit.buf);
            if (n) { do n--; while (n > 0 && (g_edit.buf[n] & 0xC0) == 0x80); g_edit.buf[n] = 0; touch(); }
        }
        return;
    }
    if (g_menu.open || g_dd_open) {
        if (sym == SDLK_ESCAPE) { g_menu.open = 0; g_dd_open = 0; touch(); return; }
        g_menu.open = 0; g_dd_open = 0; touch();
    }
    if (sym == SDLK_TAB) { helper_set_view(!g_view); return; }
    if (sym == SDLK_F2) { helper_show(0); return; }
    if (sym == SDLK_F3) { if (!repeat && switch_due()) focus_window(g_main, "deck"); return; }   /* Esc stays "clear the search" only */
    if (g_view != 0) return;
    if (ctrl && sym == SDLK_z) { undo(); return; }
    if (g_set.kb_hotkeys && (sym == SDLK_LEFT || sym == SDLK_RIGHT) && (k->mod & KMOD_SHIFT) && !(k->mod & (KMOD_CTRL | KMOD_ALT | KMOD_GUI))) {
        if (!repeat) browse_load(sym == SDLK_RIGHT);   /* Shift+Left / Right: the selected song to deck A / B (as the deck window) */
        return;
    }
    switch (sym) {
    case SDLK_ESCAPE: set_filter(""); break;          /* never quits from here */
    case SDLK_BACKSPACE: {
        size_t n = strlen(g_filter);
        if (!n) { if (!repeat && g_lib.src == LIBSRC_LIST) { source_folders(); touch(); } break; }   /* a crate: back to FOLDERS (a held key only empties the search) */
        do n--; while (n > 0 && (g_filter[n] & 0xC0) == 0x80);   /* one UTF-8 character */
        char f[64]; memcpy(f, g_filter, n); f[n] = 0; set_filter(f);
        break;
    }
    case SDLK_DELETE: if (g_lib.src == LIBSRC_LIST && !g_filter[0] && !repeat) remove_picked(); break;   /* out of the crate; never a file; not while typing a search */
    case SDLK_UP: helper_step(-1); break;
    case SDLK_DOWN: helper_step(+1); break;
    case SDLK_PAGEUP: helper_step(-(L.list_rows > 2 ? L.list_rows - 1 : 1)); break;
    case SDLK_PAGEDOWN: helper_step(L.list_rows > 2 ? L.list_rows - 1 : 1); break;
    case SDLK_HOME: helper_step(-1000000); break;
    case SDLK_END: helper_step(1000000); break;
    case SDLK_RETURN: case SDLK_KP_ENTER: browse_open(); break;
    }
}

static void text_input(const char *t) {
    if ((unsigned char)t[0] < 32 || g_ask.open) return;
    if (g_edit.mode) {
        if (g_edit.all) { g_edit.buf[0] = 0; g_edit.all = 0; }
        size_t n = strlen(g_edit.buf), m = strlen(t);
        if (n + m > CRATE_NAME_MAX) return;
        memcpy(g_edit.buf + n, t, m + 1);
        touch();
        return;
    }
    if (g_view != 0) return;
    size_t n = strlen(g_filter), m = strlen(t);
    if (n + m >= sizeof g_filter) return;
    char f[64]; memcpy(f, g_filter, n); memcpy(f + n, t, m + 1);
    set_filter(f);
}

/* a click on a source row */
static void source_click(int s, int clicks) {
    int nc = crates_count();
    if (s == nc + 1) { edit_start(1, -1); return; }   /* + New crate */
    if (g_edit.mode) { g_edit.mode = 0; touch(); }
    (void)clicks;
    open_source(s);
}

/* a left click on the song list: select, Ctrl toggles a mark, Shift marks a range */
static void list_click(int x, int y, int clicks) {
    rows_update();
    int r = g_scroll + (y - L.list_y) / ROW_H;
    if (r < 0 || r >= g_nrows) return;
    int i = g_rows[r];
    const LibEntry *e = &g_lib.e[i];
    if (!ratings_on() && e->kind == LIB_TRACK && !e->missing) {   /* a star: own rating; no select, load or drag */
        int k = star_at(x);
        if (k > 0) {
            if (clicks < 2) { int cur = myrate_get(e->artist, e->title); rate_entries(&i, 1, cur == k ? 0 : k); }   /* a double click is one */
            return;
        }
    }
    SDL_Keymod mod = SDL_GetModState();
    marks_check();
    if ((mod & KMOD_CTRL) && e->kind == LIB_TRACK) {
        if (!g_nmark && g_ui.sel >= 0 && g_ui.sel < g_lib.n && g_ui.sel != i) mark_set(g_ui.sel, 1);
        mark_set(i, !marked(i));
        g_ui.sel = i; g_mark_sel = i; g_anchor = i;
        touch(); return;
    }
    if ((mod & KMOD_SHIFT) && e->kind == LIB_TRACK) {
        int a = -1;
        int from = g_anchor >= 0 ? g_anchor : g_ui.sel;
        for (int q = 0; q < g_nrows; q++) if (g_rows[q] == from) a = q;
        if (a < 0) a = r;
        if (!(mod & KMOD_CTRL)) { marks_clear(); }
        for (int q = a < r ? a : r; q <= (a < r ? r : a); q++) mark_set(g_rows[q], 1);
        g_anchor = g_rows[a];
        g_ui.sel = i; g_mark_sel = i;
        touch(); return;
    }
    if (marked(i) && g_nmark > 1) {                   /* pressed on a marked row: it may be dragged; a plain click collapses on release */
        g_drag.collapse = i;
        g_ui.sel = i; g_mark_sel = i;
    } else { marks_clear(); g_ui.sel = i; g_anchor = i; g_drag.collapse = -1; }
    touch();
    if (clicks >= 2 && e->kind != LIB_TRACK) browse_open();
    else if (e->kind == LIB_TRACK) { g_drag.pressed = 1; g_drag.x0 = x; g_drag.y0 = y; g_drag.entry = i; g_drag.gen = g_lib.gen; }
}

static void click(int x, int y, int clicks) {
    if (g_ask.open) {                                 /* the delete question */
        int w = L.W - 40 < 340 ? L.W - 40 : 340, h = 118, bx = (L.W - w) / 2, by = (L.H - h) / 2;
        Box del = { bx + w - 190, by + h - 40, 84, 28 }, can = { bx + w - 98, by + h - 40, 84, 28 };
        if (in_box(&del, x, y)) ask_answer(1);
        else if (in_box(&can, x, y)) ask_answer(0);
        return;
    }
    if (g_menu.open) { menu_click(x, y); return; }
    if (g_dd_open) {                                  /* the narrow dropdown */
        int s = dd_at(x, y);
        if (s >= 0) { if (s == crates_count() + 1) edit_start(1, -1); else { g_dd_open = 0; source_click(s, clicks); } touch(); return; }
        if (!(g_edit.mode == 1)) { g_dd_open = 0; touch(); }
        if (in_box(&L.srcline, x, y)) return;
    }
    if (g_edit.mode) {                                /* a click away from the name being typed: keep it if it is good */
        int s = L.narrow ? -1 : src_at(x, y), nc = crates_count();
        int on_field = (g_edit.mode == 1 && s == nc + 1) || (g_edit.mode == 2 && s == g_edit.crate + 1);
        if (!on_field) { if (g_edit.buf[0]) edit_commit(); g_edit.mode = 0; touch(); }
        if (on_field) return;
    }
    if (in_box(&L.tab[0], x, y)) { helper_set_view(0); return; }
    if (in_box(&L.tab[1], x, y)) { helper_set_view(1); return; }
    if (in_box(&L.pin, x, y)) { helper_set_top(!g_top); return; }
    if (g_view == 1) {
        if (in_box(&L.bank, x, y)) { sampler_bank(g_smp_bank + 1); g_dirty = 1; return; }
        for (int s = 0; s < SMP_SLOTS; s++) {
            int c = s % L.pcols, r = s / L.pcols;
            Box b = { L.px + c * (L.pw + L.gap), L.py + r * (L.ph + L.gap), L.pw, L.ph };
            if (in_box(&b, x, y)) { sampler_trigger(s); return; }   /* exactly like SMP_n */
        }
        return;
    }
    if (in_box(&L.collapse, x, y)) {                  /* « / » */
        g_set.helper_sidebar = !g_set.helper_sidebar; g_changed = 1; touch(); return;
    }
    if (L.narrow && in_box(&L.srcline, x, y)) { if (g_dd_open) g_dd_open = 0; else dd_open(); touch(); return; }
    if (L.side_w && in_box(&L.grip, x, y)) { g_drag.resizing = 1; g_drag.x0 = x; g_drag.w0 = L.side_w; return; }
    if (L.side_w && x < L.side_w) { int s = src_at(x, y); if (s >= 0) source_click(s, clicks); return; }
    for (int c = 1; c < NSORT; c++) if (in_box(&L.hdr[c], x, y)) { sort_click(c); return; }
    if (y < L.list_y || y >= L.list_y + L.list_rows * ROW_H || x < L.x0) return;
    list_click(x, y, clicks);
}

static void right_click(int x, int y) {
    g_menu.open = 0; g_dd_open = 0;
    if (g_ask.open || g_view != 0) return;
    if (g_edit.mode) { g_edit.mode = 0; }
    int s = L.narrow ? -1 : src_at(x, y);
    if (s >= 1 && s <= crates_count()) { menu_open(MENU_CRATE, x, y, s - 1); return; }
    if (y < L.list_y || y >= L.list_y + L.list_rows * ROW_H || x < L.x0) { touch(); return; }
    rows_update(); marks_check();
    int r = g_scroll + (y - L.list_y) / ROW_H;
    if (r < 0 || r >= g_nrows) { touch(); return; }
    int i = g_rows[r];
    if (g_lib.e[i].kind != LIB_TRACK) { touch(); return; }
    if (!marked(i)) { marks_clear(); g_ui.sel = i; g_anchor = i; }   /* the menu is for this row (or the marked rows) */
    else { g_ui.sel = i; g_mark_sel = i; }
    menu_open(MENU_TRACK, x, y, -1);
    g_menu.row = i;
}

static void motion(int x, int y) {
    if (g_drag.resizing) {
        int w = g_drag.w0 + (x - g_drag.x0);
        if (w < SIDE_MIN) w = SIDE_MIN;
        if (w > L.W - 250) w = L.W - 250;
        if (w != g_set.helper_sidebar_w) { g_set.helper_sidebar_w = w; g_changed = 1; touch(); }
        return;
    }
    if (g_drag.pressed && !g_drag.dragging && (abs(x - g_drag.x0) > DRAG_PX || abs(y - g_drag.y0) > DRAG_PX)) {
        g_drag.dragging = 1; g_drag.collapse = -1;
    }
    if (g_drag.dragging) {
        g_drag.x = x; g_drag.y = y;
        deck_drop_hover(x < 0 || y < 0 || x >= L.W || y >= L.H);   /* outside: the deck window shows where it would load */
        if (L.narrow && !g_dd_open && in_box(&L.srcline, x, y)) dd_open();   /* the dropdown opens under a drag */
        int s = L.narrow ? dd_at(x, y) : src_at(x, y);
        g_drag.hover = s;
        touch();
        return;
    }
    if (g_menu.open) {                                /* highlight what the mouse is on */
        static int lx;
        int k = item_at(x, y), ci = sub_at(x, y);
        int h = k >= 0 ? k : -1, sh = ci >= 0 ? ci : -1;
        /* on the way to an open list (moving towards its side), crossing another item keeps the list:
         * from Add to crate down / up to its list must not open Rate */
        int owner = g_menu.sub == 1 ? MI_CRATE : g_menu.sub == 2 ? MI_RATE : -1;
        int toward = owner >= 0 && (g_menu.sx > g_menu.x ? x > lx : x < lx);
        lx = x;
        if (g_menu.kind == MENU_TRACK && toward && k >= 0 && k != owner) { k = owner; h = owner; }
        if (g_menu.kind == MENU_TRACK && k == MI_CRATE && g_menu.sub != 1 && crates_count()) sub_open(1);
        if (g_menu.kind == MENU_TRACK && k == MI_RATE && g_menu.sub != 2) sub_open(2);
        if (g_menu.kind == MENU_TRACK && k >= 0 && k != MI_CRATE && k != MI_RATE && g_menu.sub) { g_menu.sub = 0; touch(); }
        if (h != g_menu.hover || sh != g_menu.shover) { g_menu.hover = h; g_menu.shover = sh; touch(); }
        return;
    }
    /* own ratings: the row and star under the mouse (nothing to track while a ratings file is shown) */
    int hv = -1, hs = 0;
    if (g_view == 0 && !ratings_on() && !g_ask.open && x >= L.x0 && y >= L.list_y && y < L.list_y + L.list_rows * ROW_H) {
        rows_update();                                /* (nothing to do unless the list changed) */
        int r = g_scroll + (y - L.list_y) / ROW_H;
        if (r >= 0 && r < g_nrows && g_rows[r] < g_lib.n && g_lib.e[g_rows[r]].kind == LIB_TRACK) {
            hv = g_rows[r];
            if (!g_lib.e[hv].missing) hs = star_at(x);
        }
    }
    if (hv != g_hover || hs != g_hover_star) { g_hover = hv; g_hover_star = hs; touch(); }
}

static void release(int x, int y) {
    if (g_drag.resizing) { g_drag.resizing = 0; touch(); return; }
    if (g_drag.dragging) {
        int s = g_drag.hover;
        int out = x < 0 || y < 0 || x >= L.W || y >= L.H;   /* let go outside this window: on a deck? */
        int k = deck_drop_now();                      /* (also ends the deck window's highlight) */
        if (!out) k = -1;
        if (s >= 1 && s <= crates_count() && !out) {
            int cap = g_lib.n > 0 ? g_lib.n : 1, *all = malloc(sizeof(int) * cap);
            if (all) { int n = picked(all, cap); add_entries(s - 1, all, n); free(all); }
        } else if (k >= 0 && g_drag.gen != g_lib.gen) {   /* the list was replaced under the drag: its row is another song now */
            od2_log("helper: drop on deck %c refused: the list changed during the drag", 'A' + k);
            helper_toast("The list changed -- drag the song again");
        } else if (k >= 0 && g_drag.entry >= 0 && g_drag.entry < g_lib.n && g_lib.e[g_drag.entry].kind == LIB_TRACK)
            send_to_deck(g_drag.entry, k, "dragged to");   /* the song the drag started on (marks stay) */
        if (L.narrow) g_dd_open = 0;
    } else if (g_drag.pressed && g_drag.collapse >= 0) {   /* a plain click on a marked row: just that row */
        marks_clear(); g_ui.sel = g_drag.collapse; g_anchor = g_drag.collapse;
    }
    memset(&g_drag, 0, sizeof g_drag);
    g_drag.collapse = -1; g_drag.hover = -1;
    touch();
}

/* mouse coordinates are in window points; drawing is in pixels */
static void to_pixels(int *x, int *y) {
    if (!g_hw) return;
    int ww, wh, pw, ph;
    SDL_GetWindowSize(g_hw, &ww, &wh); SDL_GetRendererOutputSize(g_hr, &pw, &ph);
    if (ww > 0 && wh > 0) { *x = *x * pw / ww; *y = *y * ph / wh; }
}

static void ensure_layout(void) { if (!L.W) { int W, H; SDL_GetRendererOutputSize(g_hr, &W, &H); layout(W, H); } }

int helper_event(const SDL_Event *e) {
    Uint32 id = helper_window_id();
    if (!id) return 0;
    switch (e->type) {
    case SDL_WINDOWEVENT:
        if (e->window.windowID != id) return 0;
        switch (e->window.event) {
        case SDL_WINDOWEVENT_CLOSE: helper_show(0); break;        /* only hides; the deck window quits */
        case SDL_WINDOWEVENT_MOVED: case SDL_WINDOWEVENT_RESIZED: case SDL_WINDOWEVENT_SIZE_CHANGED:
            store_geometry(); g_dirty = 1; break;
        case SDL_WINDOWEVENT_FOCUS_GAINED: g_focus = 1; g_dirty = 1; break;
        case SDL_WINDOWEVENT_LEAVE: if (g_hover >= 0) { g_hover = -1; g_hover_star = 0; touch(); } break;
        case SDL_WINDOWEVENT_FOCUS_LOST:               /* a drag cannot go on without the mouse */
            g_focus = 0; if (g_drag.dragging || g_drag.resizing) { memset(&g_drag, 0, sizeof g_drag); deck_drop_hover(0); }
            g_dirty = 1; break;
        default: g_dirty = 1; break;                  /* exposed, shown, restored, ... */
        }
        return 1;
    case SDL_KEYDOWN: case SDL_KEYUP:
        if (e->key.windowID != id) return 0;
        if (e->type == SDL_KEYDOWN) key_down(&e->key.keysym, e->key.repeat);
        return 1;
    case SDL_TEXTINPUT:
        if (e->text.windowID != id) return 0;
        text_input(e->text.text);
        return 1;
    case SDL_TEXTEDITING:
        return e->edit.windowID == id;
    case SDL_MOUSEBUTTONDOWN: {
        if (e->button.windowID != id) return 0;
        int x = e->button.x, y = e->button.y; to_pixels(&x, &y);
        ensure_layout();
        if (g_drag.pressed || g_drag.dragging) release(x, y);   /* a release we never saw */
        if (e->button.button == SDL_BUTTON_LEFT) click(x, y, e->button.clicks);
        else if (e->button.button == SDL_BUTTON_RIGHT) right_click(x, y);
        return 1;
    }
    case SDL_MOUSEBUTTONUP: {
        if (e->button.windowID != id) return 0;
        int x = e->button.x, y = e->button.y; to_pixels(&x, &y);
        if (e->button.button == SDL_BUTTON_LEFT && (g_drag.pressed || g_drag.resizing)) release(x, y);
        return 1;
    }
    case SDL_MOUSEMOTION: {
        if (e->motion.windowID != id) return 0;
        int x = e->motion.x, y = e->motion.y; to_pixels(&x, &y);
        ensure_layout();
        motion(x, y);
        return 1;
    }
    case SDL_MOUSEWHEEL: {
        if (e->wheel.windowID != id) return 0;
        if (g_view != 0) return 1;
        int mx = 0, my = 0;
        if (g_test_mx >= 0) { mx = g_test_mx; my = g_test_my; }
        else { SDL_GetMouseState(&mx, &my); to_pixels(&mx, &my); }
        if (g_menu.open && g_menu.sub == 1 && sub_at(mx, my) != -2) {
            g_menu.sscroll -= e->wheel.y; int mxs = crates_count() - g_menu.srows;
            if (g_menu.sscroll > mxs) g_menu.sscroll = mxs;
            if (g_menu.sscroll < 0) g_menu.sscroll = 0;
        }
        else if (g_dd_open && in_box(&L.dd, mx, my)) g_dd_scroll -= e->wheel.y;
        else if (L.side_w && mx < L.side_w && my >= HDR_H) g_side_scroll -= e->wheel.y;   /* clamped when drawn */
        else { g_scroll -= e->wheel.y * 3; if (g_scroll < 0) g_scroll = 0; }
        touch();
        return 1;
    }
    case SDL_DROPBEGIN: case SDL_DROPFILE: case SDL_DROPTEXT: case SDL_DROPCOMPLETE:
        if (e->drop.windowID != id) return 0;
        if (e->type == SDL_DROPBEGIN) { for (int i = 0; i < g_ndrops; i++) free(g_drops[i]); g_ndrops = 0; }
        else if (e->type == SDL_DROPFILE && e->drop.file) drop_add(e->drop.file);
        else if (e->type == SDL_DROPCOMPLETE) drop_complete();
        if (e->drop.file) SDL_free(e->drop.file);     /* the main loop does not see this event */
        return 1;
    }
    return 0;
}

/* ---- tests ------------------------------------------------------------------------------ */
/* the wheel events that follow act as if the mouse were at x, y (-1: where it is) */
void helper_test_mouse(int x, int y) { g_test_mx = x; g_test_my = y; }

int helper_shot(const char *path) {
    if (!g_hr) { od2_log("helper: no helper for hshot"); return -1; }
    draw();
    int W, H; SDL_GetRendererOutputSize(g_hr, &W, &H);
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
    int ok = s && SDL_RenderReadPixels(g_hr, NULL, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch) == 0
             && SDL_SaveBMP(s, path) == 0;
    if (s) SDL_FreeSurface(s);
    SDL_RenderPresent(g_hr);
    g_dirty = 0;
    od2_log(ok ? "helper: shot %s (%dx%d, %s)" : "helper: shot %s failed (%dx%d, %s)", path, W, H, g_view ? "samples" : "songs");
    return ok ? 0 : -1;
}

void helper_log(void) {
    int W = 0, H = 0;
    if (g_hr) SDL_GetRendererOutputSize(g_hr, &W, &H);
    layout(W, H);
    rows_update(); marks_check();
    const char *st = g_ui.sel >= 0 && g_ui.sel < g_lib.n ? g_lib.e[g_ui.sel].title : "-";
    od2_log("hlog: %s, %s view, %dx%d, top %d, filter \"%s\", sel %d (%s), rows %d, scroll %d, columns%s%s%s%s, pads %d cols, bank %d",
            !helper_exists() ? "no helper" : g_vis ? "visible" : "hidden", g_view ? "samples" : "songs", W, H, g_top,
            g_filter, g_ui.sel, st, g_nrows, g_scroll, L.show_bpm ? " bpm" : "", L.show_key ? " key" : "", L.show_time ? " time" : "", L.show_rate ? " rating" : "",
            L.pcols, g_smp_bank + 1);
    od2_log("hlog: source %s \"%s\", sort %s%s, marked %d, sidebar %s (%d px), menu %s%s, dropdown %s, edit %d \"%s\", ask %d",
            g_lib.src == LIBSRC_LIST ? "crate" : "folder", src_key(), SORT_NAMES[g_set.helper_sort < NSORT ? g_set.helper_sort : 0],
            g_set.helper_sort && g_set.helper_sort_desc ? " desc" : "", g_nmark,
            L.narrow ? "dropdown" : L.side_w ? "shown" : "collapsed", L.side_w,
            g_menu.open ? (g_menu.kind == MENU_TRACK ? "track" : "crate") : "closed",
            g_menu.open && g_menu.sub == 1 ? " +crates" : g_menu.open && g_menu.sub == 2 ? " +rate" : "",
            g_dd_open ? "open" : "closed", g_edit.mode, g_edit.buf, g_ask.open);
    {
        int sc = L.narrow ? g_dd_scroll : g_side_scroll, rows = L.narrow ? L.dd_rows : L.side_w ? L.side_rows : 0, a = source_active();
        od2_log("hlog: sources %d, highlighted %d, scroll %d, rows %d: %s", nsources(), a, sc, rows, a >= sc && a < sc + rows ? "in view" : "not in view");
    }
    od2_log("hlog: rating column %s at x %d, first row y %d, row %d px; showing %s; own ratings %d%s; hover %d star %d",
            L.show_rate ? "shown" : "dropped", L.rate_x, L.list_y, ROW_H, ratings_on() ? "the ratings file" : "own",
            myrate_count(), myrate_writable() ? "" : " (read-only this run)", g_hover, g_hover_star);
    for (int k = 0; k < 2; k++) od2_log("hlog: deck %c: %s", 'A' + k, g_eng.deck[k].track ? g_eng.deck[k].track->path : "(empty)");
    if (g_view == 0) {
        if (g_lib.mu) SDL_LockMutex(g_lib.mu);
        for (int r = 0; r < L.list_rows && g_scroll + r < g_nrows; r++) {
            int i = g_rows[g_scroll + r];
            const LibEntry *e = &g_lib.e[i];
            char deck[3] = "  ";
            for (int k = 0; k < 2; k++) if (g_eng.deck[k].track && path_same(g_eng.deck[k].track->path, e->path)) deck[k] = (char)('A' + k);
            char bpm[16];
            if (e->kind != LIB_TRACK) bpm[0] = 0;
            else if (e->missing) snprintf(bpm, sizeof bpm, "missing");
            else if (e->state == 1) snprintf(bpm, sizeof bpm, "%.2f", e->bpm);
            else snprintf(bpm, sizeof bpm, "%s", e->state == 0 ? "..." : "-");
            char rate[48] = ""; Rating rt;
            if (e->kind == LIB_TRACK) {
                int mine = myrate_get(e->artist, e->title);
                if (rating_shown(e->artist, e->title, &rt) && rt.votes > 0) snprintf(rate, sizeof rate, " | shown %.1f%s", rt.halves / 2.0, rt.mine ? " own" : " file");
                else snprintf(rate, sizeof rate, " | shown -");
                if (mine) snprintf(rate + strlen(rate), sizeof rate - strlen(rate), " | mine %d", mine);
            }
            od2_log("hlog:  %c%c%s %c %-6s %s | %s | %s | %s | %.0f s%s", i == g_ui.sel ? '>' : ' ', marked(i) ? '+' : ' ', deck,
                    e->kind == LIB_TRACK && nowplaying_was_played(e->path) ? '*' : ' ',
                    e->kind == LIB_UP ? "UP" : e->kind == LIB_DIR ? "FOLDER" : "TRACK", e->artist, e->title,
                    bpm, entry_key(e), e->duration, rate);
        }
        if (g_lib.mu) SDL_UnlockMutex(g_lib.mu);
    } else {
        uint64_t m = sampler_playing_mask();
        for (int s = 0; s < SMP_SLOTS; s++) {
            const char *f = sampler_slot_name(g_smp_bank, s); char nm[96];
            if (!f) continue;
            pad_name(f, nm, sizeof nm);
            od2_log("hlog:  pad %2d %s%s", s + 1, nm, m >> (g_smp_bank * SMP_SLOTS + s) & 1 ? "  (playing)" : "");
        }
    }
}
