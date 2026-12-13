/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* The browser's song list (g_lib): a folder, or a list of paths (a crate).
 *
 * A folder: the first entry is the parent folder (LIB_UP), then the
 * sub-folders (LIB_DIR), then the tracks (LIB_TRACK); browsing goes anywhere
 * on the storage, and on Windows the top of the tree ("") lists the drives.
 * A list: only tracks, from anywhere; files that are not on disk stay in the
 * list, marked missing (never loaded, never analysed).
 *
 * Opening a source touches no track file: the list shows at once with names
 * from the file names (or a crate's #EXTINF); a background worker then reads
 * tags, the cache and whether each file is there, and analyses the tracks
 * that have no cache yet (paused while a deck is loading). Results are kept per path, so a track shows the same BPM in every
 * folder or crate it appears in.
 *
 * Threads (see Library in od2.h): only the UI thread changes g_lib.e / g_lib.n,
 * always with the worker stopped and joined, and swaps them in under g_lib.mu;
 * track loaders write results through library_note() under that lock. */
#define _GNU_SOURCE
#include "od2.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <sys/stat.h>
#include "plat.h"

Library g_lib;
_Atomic int g_loaders;

/* ---- small string helpers (shared) ----------------------------------------------- */
void str_copy(char *dst, size_t n, const char *src) {
    if (!n) return;
    size_t l = strlen(src);
    if (l >= n) {                                     /* cut, but never inside a UTF-8 character */
        l = n - 1;
        while (l > 0 && ((unsigned char)src[l] & 0xC0) == 0x80) l--;
    }
    memcpy(dst, src, l); dst[l] = 0;
}

void path_norm(char *p) {
#if defined(_WIN32)
    for (; *p; p++) if (*p == '\\') *p = '/';
#else
    (void)p;
#endif
}

int path_same(const char *a, const char *b) {
    for (;; a++, b++) {
        unsigned char x = (unsigned char)*a, y = (unsigned char)*b;
        if (x == '\\') x = '/';
        if (y == '\\') y = '/';
#if defined(_WIN32)
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
#endif
        if (x != y) return 0;
        if (!x) return 1;
    }
}

/* ---- building a list ------------------------------------------------------------- */
typedef struct { LibEntry *e; int n, cap, ntracks, ndirs, nmissing; } Build;

static LibEntry *add(Build *b, const char *path, const char *rel, int kind) {
    if (b->n == b->cap) {
        int cap = b->cap ? b->cap * 2 : 64;
        LibEntry *p = realloc(b->e, sizeof(LibEntry) * cap);
        if (!p) return NULL;
        b->e = p; b->cap = cap;
    }
    LibEntry *e = &b->e[b->n++];
    memset(e, 0, sizeof *e);
    str_copy(e->path, sizeof e->path, path);
    str_copy(e->rel, sizeof e->rel, rel);
    e->kind = kind;
    if (kind == LIB_TRACK) b->ntracks++; else if (kind == LIB_DIR) b->ndirs++;
    return e;
}

/* the folder above dir; "" when dir is the top ("/" -- or a drive on Windows,
 * whose parent is the drive list "") */
void library_parent(const char *dir, char *out, size_t n) {
    char p[1024]; str_copy(p, sizeof p, dir);
    size_t l = strlen(p);
    while (l > 1 && (p[l - 1] == '/' || p[l - 1] == '\\')) p[--l] = 0;          /* trailing slashes */
    if (!l || !strcmp(p, "/") || (l == 2 && p[1] == ':')) { out[0] = 0; return; }   /* "/" or "C:" */
    char *a = strrchr(p, '/'), *b = strrchr(p, '\\'), *s = a > b ? a : b;
    if (!s) { out[0] = 0; return; }
    if (s == p) snprintf(out, n, "/");                                         /* "/music" -> "/" */
    else if (s == p + 2 && p[1] == ':') { s[1] = 0; str_copy(out, n, p); }    /* "C:/Music" -> "C:/" */
    else { *s = 0; str_copy(out, n, p); }
}

static void scan(Build *b, const char *dir) {
    char up[1024]; library_parent(dir, up, sizeof up);
    char dl[26][8];
    if (dir[0] && up[0]) {                             /* the parent folder */
        LibEntry *e = add(b, up, "..", LIB_UP);
        if (e) { str_copy(e->title, sizeof e->title, "UP A FOLDER"); str_copy(e->artist, sizeof e->artist, up); }
    } else if (dir[0] && plat_drives(dl, 26) > 0) {    /* Windows, at a drive's top: all drives */
        LibEntry *e = add(b, "", "..", LIB_UP);
        if (e) str_copy(e->title, sizeof e->title, "ALL DRIVES");
    }
    if (!dir[0]) {                                     /* Windows: the drive list */
        int nd = plat_drives(dl, 26);
        for (int i = 0; i < nd; i++) {
            LibEntry *e = add(b, dl[i], dl[i], LIB_DIR);
            if (e) { str_copy(e->title, sizeof e->title, dl[i]); str_copy(e->artist, sizeof e->artist, "drive"); }
        }
        return;
    }
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    size_t dlen = strlen(dir); int slash = dlen && (dir[dlen - 1] == '/' || dir[dlen - 1] == '\\');
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.' || de->d_name[0] == '$') continue;               /* hidden, system */
        char p[1024];
        snprintf(p, sizeof p, "%s%s%s", dir, slash ? "" : "/", de->d_name);
        struct stat st;
        if (stat(p, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            LibEntry *e = add(b, p, de->d_name, LIB_DIR);
            if (e) { str_copy(e->title, sizeof e->title, de->d_name); str_copy(e->artist, sizeof e->artist, "folder"); }
        } else if (S_ISREG(st.st_mode) && st.st_size > 1024 && is_audio_file(de->d_name)) add(b, p, de->d_name, LIB_TRACK);
    }
    closedir(d);
}

static int cmp_entry(const void *a, const void *b) {    /* parent, folders, tracks; by name */
    const LibEntry *x = a, *y = b;
    int kx = x->kind == LIB_UP ? 0 : x->kind == LIB_DIR ? 1 : 2, ky = y->kind == LIB_UP ? 0 : y->kind == LIB_DIR ? 1 : 2;
    if (kx != ky) return kx - ky;
    return strcasecmp(x->rel, y->rel);
}

/* the same fold as the helper's search: case- and accent-insensitive for Latin letters */
static unsigned utf8_cp(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p++;
    if (c >= 0xF0 && c < 0xF8 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        c = (c & 7) << 18 | (p[0] & 63) << 12 | (p[1] & 63) << 6 | (p[2] & 63); p += 3;
    } else if (c >= 0xE0 && c < 0xF0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80) {
        c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2;
    } else if (c >= 0xC0 && c < 0xE0 && (p[0] & 0xC0) == 0x80) {
        c = (c & 31) << 6 | (p[0] & 63); p += 1;
    }
    *s = (const char *)p;
    return c;
}
unsigned fold_cp(unsigned c) {
    /* U+00C0..U+00FF; '*' and '/' (the multiply and divide signs) stay themselves */
    static const char L1[65] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts" "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xFF && c != 0xD7 && c != 0xF7) return (unsigned char)L1[c - 0xC0];
    return c;
}
unsigned fold_next(const char **s) { return fold_cp(utf8_cp(s)); }
int fold_cmp(const char *a, const char *b) {
    while (*a && *b) {
        unsigned x = fold_next(&a), y = fold_next(&b);
        if (x != y) return x < y ? -1 : 1;
    }
    return *a ? 1 : *b ? -1 : 0;
}

/* a list's own order (it has none: crates are pools): artist, title, file name */
static int cmp_list(const void *a, const void *b) {
    const LibEntry *x = a, *y = b;
    int c = fold_cmp(x->artist, y->artist);
    if (!c) c = fold_cmp(x->title, y->title);
    if (!c) c = fold_cmp(x->rel, y->rel);
    return c ? c : strcmp(x->path, y->path);
}

static const char *base_name(const char *p) {
    const char *a = strrchr(p, '/'), *b = strrchr(p, '\\'), *s = a > b ? a : b;
    return s ? s + 1 : p;
}

/* ---- path hashes (separator- and, on Windows, case-insensitive like path_same) ---- */
static uint64_t path_hash(const char *p) {
    uint64_t h = 1469598103934665603ULL;
    for (; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\\') c = '/';
#if defined(_WIN32)
        if (c >= 'A' && c <= 'Z') c += 32;
#endif
        h ^= c; h *= 1099511628211ULL;
    }
    return h ? h : 1;
}
/* an open-addressing set of entries; slot value = index + 1 */
typedef struct { uint64_t *h; int *v; int cap; } PathSet;
static int ps_init(PathSet *s, int n) {
    s->cap = 64; while (s->cap < n * 2 + 16) s->cap *= 2;
    s->h = calloc(s->cap, sizeof *s->h); s->v = calloc(s->cap, sizeof *s->v);
    return s->h && s->v;
}
static void ps_free(PathSet *s) { free(s->h); free(s->v); s->h = NULL; s->v = NULL; }
/* the index stored for path (paths[] gives each stored index's path), or -1; add: store idx if absent */
static int ps_find_add(PathSet *s, const char *path, const char *(*pathof)(int, void *), void *ctx, int add_idx) {
    uint64_t h = path_hash(path);
    for (int k = (int)(h & (uint64_t)(s->cap - 1));; k = (k + 1) & (s->cap - 1)) {
        if (!s->v[k]) { if (add_idx >= 0) { s->h[k] = h; s->v[k] = add_idx + 1; } return -1; }
        if (s->h[k] == h && path_same(pathof(s->v[k] - 1, ctx), path)) return s->v[k] - 1;
    }
}

/* one entry of a list source: no file access at all (the worker checks the file) */
static int add_item(Build *b, const CrateItem *it) {
    char p[1024]; str_copy(p, sizeof p, it->path); path_norm(p);
    LibEntry *e = add(b, p, base_name(p), LIB_TRACK);
    if (!e) return -1;
    if (it->title && it->title[0]) {                   /* #EXTINF (Mixxx filled them in) */
        str_copy(e->title, sizeof e->title, it->title);
        str_copy(e->artist, sizeof e->artist, it->artist ? it->artist : "");
        e->named = 1;
    } else tags_from_filename(p, e->title, sizeof e->title, e->artist, sizeof e->artist);
    songs_apply(p, e->title, sizeof e->title, e->artist, sizeof e->artist);   /* songs.tsv first (the worker's tags get it too) */
    if (it->secs > 0) e->duration = it->secs;         /* until the cache or the analysis has its own */
    return 0;
}

/* ---- what the worker read, waiting for the UI thread -------------------------------- */
typedef struct {
    int idx, gen, missing, cached, user_grid, key_id, key_src;
    double bpm, duration;
    char title[256], artist[256], key[16];
} Info;
static Info *g_q; static int g_qn, g_qcap;           /* under g_lib.mu */

static void queue_info(const Info *in) {
    SDL_LockMutex(g_lib.mu);
    if (g_qn == g_qcap) {
        int cap = g_qcap ? g_qcap * 2 : 256;
        Info *q = realloc(g_q, sizeof(Info) * cap);
        if (!q) { SDL_UnlockMutex(g_lib.mu); return; }
        g_q = q; g_qcap = cap;
    }
    g_q[g_qn++] = *in;
    SDL_UnlockMutex(g_lib.mu);
}

int library_poll(void) {
    if (!g_lib.mu) return 0;
    SDL_LockMutex(g_lib.mu);
    int any = 0;
    for (int k = 0; k < g_qn; k++) {
        const Info *in = &g_q[k];
        if (in->gen != g_lib.gen || in->idx < 0 || in->idx >= g_lib.n) continue;
        LibEntry *e = &g_lib.e[in->idx];
        e->info = 1; any = 1;
        if (in->missing) {
            if (!e->missing) { e->missing = 1; e->state = -1; g_lib.nmissing++; }
            continue;
        }
        if (!e->named) {
            str_copy(e->title, sizeof e->title, in->title);
            str_copy(e->artist, sizeof e->artist, in->artist);
        }
        str_copy(e->key, sizeof e->key, in->key);
        if (in->key_id) { e->key_id = in->key_id; e->key_src = in->key_src; }   /* a key a loader found meanwhile stays otherwise */
        if (in->cached && e->state == 0) {            /* a loader's newer result stays */
            e->bpm = in->bpm; e->duration = in->duration; e->user_grid = in->user_grid;
            e->state = in->bpm > 0 ? 1 : -1;
        }
    }
    g_qn = 0;
    if (any) { atomic_fetch_add(&g_lib.notes, 1); g_lib.infos++; }
    SDL_UnlockMutex(g_lib.mu);
    return any;
}

/* ---- the worker -------------------------------------------------------------------- */
void library_note(const char *path, const AnalysisResult *r) {
    if (!g_lib.mu) return;
    SDL_LockMutex(g_lib.mu);
    for (int i = 0; i < g_lib.n; i++) {
        if (path_same(g_lib.e[i].path, path)) {
            g_lib.e[i].bpm = r->bpm; g_lib.e[i].duration = r->duration;
            g_lib.e[i].state = r->bpm > 0 ? 1 : -1;
            g_lib.e[i].user_grid = r->user_grid;
            if (r->key_done && r->key && (g_lib.e[i].key_src == KEYSRC_NONE || g_lib.e[i].key_src == KEYSRC_DETECTED)) {
                g_lib.e[i].key_id = r->key; g_lib.e[i].key_src = KEYSRC_DETECTED;
            }
        }
    }
    atomic_fetch_add(&g_lib.notes, 1);
    SDL_UnlockMutex(g_lib.mu);
}

/* a key found by a loader or the worker: only where no tag / Mixxx key is known */
void library_note_key(const char *path, int key, int src) {
    if (!g_lib.mu || key < 1 || key > 24) return;
    SDL_LockMutex(g_lib.mu);
    for (int i = 0; i < g_lib.n; i++)
        if (path_same(g_lib.e[i].path, path) && (g_lib.e[i].key_src == KEYSRC_NONE || g_lib.e[i].key_src >= src)) {
            g_lib.e[i].key_id = key; g_lib.e[i].key_src = src;
        }
    atomic_fetch_add(&g_lib.notes, 1);
    SDL_UnlockMutex(g_lib.mu);
}

void library_set_grid(const char *path, double bpm, int user_grid) {
    if (!g_lib.mu) return;
    SDL_LockMutex(g_lib.mu);
    for (int i = 0; i < g_lib.n; i++)
        if (path_same(g_lib.e[i].path, path)) {
            g_lib.e[i].bpm = bpm; g_lib.e[i].user_grid = user_grid;
            if (bpm > 0) g_lib.e[i].state = 1;
        }
    atomic_fetch_add(&g_lib.notes, 1);
    SDL_UnlockMutex(g_lib.mu);
}

static int wait_loaders(void) {                       /* 0 when stopped */
    while ((atomic_load(&g_loaders) > 0 || atomic_load(&g_lib.pause)) && !atomic_load(&g_lib.stop)) SDL_Delay(100);
    return !atomic_load(&g_lib.stop);
}

/* g_lib.e and g_lib.n never change while this runs (see the top).
 * First pass: tags, cache and "is it there" for every track (cheap; the list is
 * already on screen). Second pass: analyse what has no cache yet (with key
 * detection when the track has neither a tag key nor a Mixxx key). Third
 * pass: the key alone for tracks analysed before key detection existed
 * (their cache has no key) that have no tag / Mixxx key either. */
enum { NEED_NONE, NEED_ANALYSE_KEY, NEED_ANALYSE, NEED_KEY };

/* Redwave: files the worker could not decode in this session (path + file
 * stamp), so opening the folder again does not try them again; a changed file
 * (new stamp) is tried. A missing decoder is not remembered: once the Web
 * Media Extensions are installed, the next listing tries again. Only the worker touches it, and one worker runs at a
 * time (library_close() waits for it). A ring: the oldest go first. */
enum { FAILED_MAX = 4096 };
static uint64_t g_failed[FAILED_MAX];
static int g_nfailed, g_failed_at;
static uint64_t failed_key(const char *path) {
    uint64_t h = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) { h ^= *p; h *= 1099511628211ULL; }
    h ^= plat_file_stamp(path) * 0x9E3779B97F4A7C15ULL;
    return h ? h : 1;
}
static int failed_known(uint64_t k) {
    for (int i = 0; i < g_nfailed; i++) if (g_failed[i] == k) return 1;
    return 0;
}
static void failed_add(uint64_t k) {
    g_failed[g_failed_at] = k;
    g_failed_at = (g_failed_at + 1) % FAILED_MAX;
    if (g_nfailed < FAILED_MAX) g_nfailed++;
}
static int worker(void *p) {
    (void)p;
    plat_lower_thread(15);
    int n = g_lib.n, gen = g_lib.gen;
    unsigned char *need = calloc(n ? n : 1, 1);
    double t0 = now_seconds(); int nread = 0, nmiss = 0, ncached = 0;
    Info *in = malloc(sizeof *in);
    if (!need || !in) { free(need); free(in); atomic_store(&g_lib.done, 1); return 0; }
    for (int i = 0; i < n && !atomic_load(&g_lib.stop); i++) {
        const LibEntry *e = &g_lib.e[i];
        if (e->kind != LIB_TRACK) continue;
        SDL_LockMutex(g_lib.mu);
        int done = e->info, st = e->state, miss = e->missing, kid = e->key_id;
        SDL_UnlockMutex(g_lib.mu);
        if (done) {                                   /* read by an earlier run (the list was restarted) */
            if (miss || st < 0) need[i] = NEED_NONE;
            else if (st == 0) need[i] = kid ? NEED_ANALYSE : NEED_ANALYSE_KEY;
            else need[i] = kid ? NEED_NONE : NEED_KEY;   /* analysed, no key yet: its key pass may have been cut short */
            continue;
        }
        if (!(i & 15) && !wait_loaders()) break;      /* a deck loading has the disk first */
        memset(in, 0, sizeof *in); in->idx = i; in->gen = gen;
        struct stat sb;
        if (stat(e->path, &sb) != 0 || !S_ISREG(sb.st_mode)) in->missing = 1;   /* an unplugged drive, a moved file */
        else {
            read_tags(e->path, in->title, sizeof in->title, in->artist, sizeof in->artist, in->key, sizeof in->key);
            songs_apply(e->path, in->title, sizeof in->title, in->artist, sizeof in->artist);   /* songs.tsv first */
            AnalysisResult r;
            int cached = cache_load_info(g_lib.cache, e->path, &r) == 0;
            in->key_id = key_resolve(in->key, e->path, cached && r.key_done ? r.key : 0, &in->key_src);
            if (cached) {
                in->cached = 1; in->bpm = r.bpm; in->duration = r.duration; in->user_grid = r.user_grid;
                if (!in->key_id && !r.key_done) need[i] = NEED_KEY;
            } else need[i] = in->key_id ? NEED_ANALYSE : NEED_ANALYSE_KEY;
        }
        queue_info(in);
        nread++; nmiss += in->missing; ncached += in->cached;
    }
    free(in);
    if (nread) od2_log("library: tags of %d tracks read in %.2f s (%d already analysed, %d missing)%s", nread, now_seconds() - t0, ncached, nmiss,
                       atomic_load(&g_lib.stop) ? ", stopped" : "");
    for (int i = 0; i < n && !atomic_load(&g_lib.stop); i++) {
        if (need[i] != NEED_ANALYSE && need[i] != NEED_ANALYSE_KEY) continue;
        SDL_LockMutex(g_lib.mu);
        int st = g_lib.e[i].state;                    /* a deck may have analysed it meanwhile */
        SDL_UnlockMutex(g_lib.mu);
        if (st != 0) continue;
        if (!wait_loaders()) break;
        double t0 = now_seconds();
        uint64_t fk = failed_key(g_lib.e[i].path);
        Decoder *dec = failed_known(fk) ? NULL : decoder_open(g_lib.e[i].path, g_lib.rate);
        if (!dec) {
            if (!failed_known(fk)) {
                const char *why = decoder_error();
                od2_log("library: cannot decode %s%s%s%s", g_lib.e[i].rel, why[0] ? " (" : "", why, why[0] ? ")" : "");
                if (!strstr(why, "decoder") && !strstr(why, "Media Foundation")) failed_add(fk);   /* not "no decoder": installable */
            }
            SDL_LockMutex(g_lib.mu); g_lib.e[i].state = -1; atomic_fetch_add(&g_lib.notes, 1); SDL_UnlockMutex(g_lib.mu);
            continue;
        }
        Analyzer *an = analyzer_new(g_lib.rate, NULL);
        if (need[i] == NEED_ANALYSE_KEY) analyzer_want_key(an, 1);
        int16_t buf[4096 * 2];
        int k, aborted = 0;
        while ((k = decoder_read(dec, buf, 4096)) > 0) {
            analyzer_feed(an, buf, k);
            if (atomic_load(&g_lib.stop)) { aborted = 1; break; }
            /* yield to a deck that started loading */
            while (atomic_load(&g_loaders) > 0 && !atomic_load(&g_lib.stop)) SDL_Delay(100);
        }
        decoder_close(dec);
        if (!aborted) {
            AnalysisResult r;
            int ok = analyzer_finish(an, &r) == 0;
            if (ok) cache_save(g_lib.cache, g_lib.e[i].path, &r);
            if (!ok) r.bpm = 0;
            library_note(g_lib.e[i].path, &r);
            char kb[8] = ""; if (r.key_done) key_text_in(r.key, KEYN_CAMELOT, kb, sizeof kb);
            od2_log("library: %s -> %.2f BPM%s%s%s (%.1f s)", g_lib.e[i].rel, r.bpm, r.key_done ? ", key " : "",
                    r.key_done ? (r.key ? kb : "none") : "", "", now_seconds() - t0);
            free(r.wave);
        }
        analyzer_free(an);
    }
    for (int i = 0; i < n && !atomic_load(&g_lib.stop); i++) {   /* the key alone (old caches) */
        if (need[i] != NEED_KEY) continue;
        SDL_LockMutex(g_lib.mu);
        int have = g_lib.e[i].key_id;                 /* a deck may have found it meanwhile */
        SDL_UnlockMutex(g_lib.mu);
        if (have) continue;
        AnalysisResult ci;                            /* already detected (no key found, e.g. drums): nothing to do */
        if (cache_load_info(g_lib.cache, g_lib.e[i].path, &ci) == 0 && ci.key_done) continue;
        if (!wait_loaders()) break;
        double t0 = now_seconds(), kms = 0;
        Decoder *dec = decoder_open(g_lib.e[i].path, g_lib.rate);
        if (!dec) continue;
        KeyDet *kd = keydet_new(g_lib.rate);
        int16_t buf[4096 * 2];
        int k, aborted = !kd;
        while (kd && (k = decoder_read(dec, buf, 4096)) > 0) {
            double k0 = now_seconds(); keydet_feed(kd, buf, k); kms += now_seconds() - k0;
            if (atomic_load(&g_lib.stop)) { aborted = 1; break; }
            while (atomic_load(&g_loaders) > 0 && !atomic_load(&g_lib.stop)) SDL_Delay(100);
        }
        decoder_close(dec);
        if (!aborted) {
            double conf, k0 = now_seconds();
            int key = keydet_finish(kd, &conf);
            kms += now_seconds() - k0;
            cache_set_key(g_lib.cache, g_lib.e[i].path, key);
            library_note_key(g_lib.e[i].path, key, KEYSRC_DETECTED);
            char kb[8]; key_text_in(key, KEYN_CAMELOT, kb, sizeof kb);
            od2_log("library: %s -> key %s (key only: %.1f s, detection %.0f ms)", g_lib.e[i].rel, key ? kb : "none", now_seconds() - t0, kms * 1000);
        }
        keydet_free(kd);
    }
    free(need);
    atomic_store(&g_lib.done, 1);
    return 0;
}

static void start_worker(void) {
    atomic_store(&g_lib.stop, 0); atomic_store(&g_lib.done, 0); atomic_store(&g_lib.pause, 0);
    g_lib.worker = SDL_CreateThread(worker, "od2-library", NULL);
    if (!g_lib.worker) atomic_store(&g_lib.done, 1);
}

/* stops and joins the worker; what it had read is applied first (indexes still valid) */
void library_close(void) {
    atomic_store(&g_lib.stop, 1);
    if (g_lib.worker) SDL_WaitThread(g_lib.worker, NULL);
    g_lib.worker = NULL;
    library_poll();
}

int library_wait(int ms) {
    for (int t = 0; t < ms && !atomic_load(&g_lib.done); t += 20) { library_poll(); SDL_Delay(20); }
    library_poll();
    return atomic_load(&g_lib.done);
}

/* the new list goes in under the lock (track loaders may be in library_note) */
static void install(Build *b, int src) {
    SDL_LockMutex(g_lib.mu);
    LibEntry *old = g_lib.e;
    g_lib.e = b->e; g_lib.n = b->n;
    g_lib.ntracks = b->ntracks; g_lib.ndirs = b->ndirs; g_lib.nmissing = b->nmissing;
    g_lib.src = src;
    g_lib.gen++;
    g_qn = 0;
    atomic_fetch_add(&g_lib.notes, 1);
    SDL_UnlockMutex(g_lib.mu);
    free(old);
}

static void init_once(const char *cache, int rate) {
    if (cache != g_lib.cache) str_copy(g_lib.cache, sizeof g_lib.cache, cache);
    g_lib.rate = rate;
    if (!g_lib.mu) g_lib.mu = SDL_CreateMutex();      /* kept for the whole run: loaders may hold it */
}

void library_open(const char *root, const char *cache, int rate) {
    init_once(cache, rate);
    library_close();
    char dir[1024]; str_copy(dir, sizeof dir, root);   /* root may point into g_lib */
    double t0 = now_seconds();
    Build b = { 0 };
    scan(&b, dir);
    if (b.n) qsort(b.e, b.n, sizeof(LibEntry), cmp_entry);
    for (int i = 0; i < b.n; i++)                      /* tags and the cache come from the worker */
        if (b.e[i].kind == LIB_TRACK) {
            tags_from_filename(b.e[i].path, b.e[i].title, sizeof b.e[i].title, b.e[i].artist, sizeof b.e[i].artist);
            songs_apply(b.e[i].path, b.e[i].title, sizeof b.e[i].title, b.e[i].artist, sizeof b.e[i].artist);   /* songs.tsv first */
        }
    str_copy(g_lib.root, sizeof g_lib.root, dir);
    g_lib.src_name[0] = 0;
    install(&b, LIBSRC_FOLDER);
    od2_log("library: %s: %d folders, %d tracks (listed in %.0f ms)", dir[0] ? dir : "(drives)", g_lib.ndirs, g_lib.ntracks, (now_seconds() - t0) * 1000);
    start_worker();
}

/* Browse another folder (the browser, or a folder dropped on the window). */
void library_reopen(const char *root) { library_open(root, g_lib.cache, g_lib.rate); }

/* a crate: its tracks wherever they are; g_lib.root stays the folder to go back to */
void library_open_list(const char *name, const CrateItem *it, int n) {
    library_close();
    double t0 = now_seconds();
    Build b = { 0 };
    for (int i = 0; i < n; i++) add_item(&b, &it[i]);
    if (b.n) qsort(b.e, b.n, sizeof(LibEntry), cmp_list);
    str_copy(g_lib.src_name, sizeof g_lib.src_name, name);
    install(&b, LIBSRC_LIST);
    od2_log("library: crate %s: %d tracks (listed in %.0f ms)", name, g_lib.ntracks, (now_seconds() - t0) * 1000);
    start_worker();
}

int library_find(const char *path) {
    for (int i = 0; i < g_lib.n; i++) if (path_same(g_lib.e[i].path, path)) return i;
    return -1;
}

static const char *lib_path(int i, void *ctx) { return ((LibEntry *)ctx)[i].path; }

/* the open list gained tracks: the new ones (not read yet) go in with the old */
void library_list_add(const CrateItem *it, int n) {
    if (g_lib.src != LIBSRC_LIST || n <= 0) return;
    library_close();
    int tot = g_lib.n + n;
    LibEntry *ne = malloc(sizeof(LibEntry) * (tot ? tot : 1));
    PathSet ps;
    if (!ne || !ps_init(&ps, tot)) { free(ne); ps_free(&ps); start_worker(); return; }
    if (g_lib.n > 0) memcpy(ne, g_lib.e, sizeof(LibEntry) * (size_t)g_lib.n);    /* the worker is stopped: nothing writes e */
    for (int i = 0; i < g_lib.n; i++) ps_find_add(&ps, ne[i].path, lib_path, ne, i);
    Build b = { 0 };
    for (int i = 0; i < n; i++) {
        char p[1024]; str_copy(p, sizeof p, it[i].path); path_norm(p);
        if (ps_find_add(&ps, p, lib_path, ne, -1) >= 0) continue;
        int was = b.n;
        if (add_item(&b, &it[i]) == 0 && b.n > was) {
            ne[g_lib.n + was] = b.e[was];
            ps_find_add(&ps, p, lib_path, ne, g_lib.n + was);
        }
    }
    ps_free(&ps);
    int added = b.n;
    if (added) {
        tot = g_lib.n + added;
        qsort(ne, tot, sizeof(LibEntry), cmp_list);
        SDL_LockMutex(g_lib.mu);                      /* loaders may be in library_note */
        LibEntry *old = g_lib.e;
        g_lib.e = ne; g_lib.n = tot;
        g_lib.ntracks += b.ntracks;
        g_lib.gen++; g_qn = 0;
        atomic_fetch_add(&g_lib.notes, 1);
        SDL_UnlockMutex(g_lib.mu);
        free(old);
    } else free(ne);
    od2_log("library: crate %s: +%d tracks", g_lib.src_name, added);
    free(b.e);
    start_worker();
}

static const char *str_at(int i, void *ctx) { return ((const char *const *)ctx)[i]; }

void library_list_remove(const char *const *paths, int n) {
    if (g_lib.src != LIBSRC_LIST || n <= 0) return;
    library_close();
    PathSet ps;
    if (!ps_init(&ps, n)) { ps_free(&ps); start_worker(); return; }
    for (int k = 0; k < n; k++) ps_find_add(&ps, paths[k], str_at, (void *)paths, k);
    SDL_LockMutex(g_lib.mu);
    int w = 0, removed = 0;
    for (int i = 0; i < g_lib.n; i++) {
        if (ps_find_add(&ps, g_lib.e[i].path, str_at, (void *)paths, -1) >= 0) {
            removed++; g_lib.ntracks--; if (g_lib.e[i].missing) g_lib.nmissing--; continue;
        }
        if (w != i) g_lib.e[w] = g_lib.e[i];
        w++;
    }
    g_lib.n = w;
    g_lib.gen++; g_qn = 0;
    atomic_fetch_add(&g_lib.notes, 1);
    SDL_UnlockMutex(g_lib.mu);
    ps_free(&ps);
    od2_log("library: crate %s: -%d tracks", g_lib.src_name, removed);
    start_worker();
}
