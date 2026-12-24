/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* Song ratings: stars in the library, read from a JSON file another program
 * writes (a stream bot's vote command, for example). Redwave only reads it.
 * Also the user's own ratings (below, "own ratings"), which Redwave writes to
 * files of its own and never mixes with that one.
 *
 * settings.conf: ratings_file = <path>; empty (the default) = off, no column.
 * The file, UTF-8 JSON, one object of objects:
 *   { "Artist - Title": { "artist": "Artist", "title": "Title",
 *                         "avg": 4.67, "votes": 3, "certified": true }, ... }
 * avg 0..5 (shown rounded to the nearest half star), votes >= 0 (0 = no stars),
 * certified optional. Other fields are skipped. A song matches a library track
 * by artist + title, then by the key against "artist - title" (and, for a track
 * without an artist, against its title), in the library search's fold (any
 * case, Latin-1 accents ignored).
 *
 * Main thread only: ratings_poll() looks at the file's stamp every 5 s and, if
 * it changed, reads it whole (shared and only for the read; a writer's tmp + replace
 * should retry if it fails in that moment), parses it into a new table and swaps that in; the library list, the
 * helper window and its sort look up on the same thread. The library worker
 * and the audio thread never touch it. Bad input (broken JSON, over 4 MB, an
 * unreadable file) keeps the last good table; a missing file empties it. */
#include "od2.h"
#include "plat.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RT_MAX_BYTES (4L << 20)
#define RT_MAX_STR   512
#define RT_MAX_DEPTH 64
#define RT_CHECK_SEC 5.0

typedef struct { char *artist, *title, *key; float avg; int votes, cert; double t; } REnt;   /* t: own ratings only */
typedef struct { REnt *e; int n, ecap, cap; int *s1, *s2; uint64_t *h1, *h2; } RTab;

static RTab   *g_rt;
static char    g_file[1024];
static uint64_t g_stamp = ~0ull;
static double  g_next = -1;
static int     g_gen, g_missing_logged, g_lib_gen = -1, g_lib_done = -1;

/* ---- folded hashing ---------------------------------------------------------------- */
#define SEP_CP 0x110000u                              /* between artist and title: no real code point */
static uint64_t hcp(uint64_t h, unsigned c) { h ^= c; h *= 1099511628211ULL; return h; }
static uint64_t hstr(uint64_t h, const char *s) { unsigned c; while ((c = fold_next(&s)) != 0) h = hcp(h, c); return h; }
static uint64_t hfix(uint64_t h) { return h ? h : 1; }
static uint64_t h_at(const char *a, const char *t) { return hfix(hstr(hcp(hstr(1469598103934665603ULL, a), SEP_CP), t)); }
static uint64_t h_key3(const char *a, const char *sep, const char *t) {
    return hfix(hstr(hstr(hstr(1469598103934665603ULL, a), sep), t));
}
/* s equals a + sep + b, folded */
static int eq_key3(const char *s, const char *a, const char *sep, const char *b) {
    const char *p[3] = { a, sep, b }; int k = 0;
    for (;;) {
        unsigned y = 0;
        while (k < 3 && (y = fold_next(&p[k])) == 0) k++;
        unsigned x = fold_next(&s);
        if (k == 3) return x == 0;
        if (x != y) return 0;
    }
}

/* ---- JSON (just enough for this shape; never trusts the input) ---------------------- */
typedef struct { const char *p, *end; int err; } J;
static void jws(J *j) { while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r')) j->p++; }
static int jfail(J *j) { if (!j->err) j->err = 1; return 0; }

static int put_cp(char *o, int *n, int cap, unsigned c) {   /* whole characters only: a cut name stays valid UTF-8 */
    char b[4]; int l;
    if (c < 0x80) { b[0] = (char)c; l = 1; }
    else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); l = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63)); b[2] = (char)(0x80 | (c & 63)); l = 3; }
    else { b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 63)); b[2] = (char)(0x80 | (c >> 6 & 63)); b[3] = (char)(0x80 | (c & 63)); l = 4; }
    if (*n + l >= cap) return 0;
    memcpy(o + *n, b, (size_t)l); *n += l;
    return 1;
}
static int hex4(J *j, unsigned *v) {
    if (j->end - j->p < 4) return 0;
    unsigned x = 0;
    for (int i = 0; i < 4; i++) {
        char c = j->p[i]; x <<= 4;
        if (c >= '0' && c <= '9') x |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') x |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') x |= (unsigned)(c - 'A' + 10);
        else return 0;
    }
    j->p += 4; *v = x;
    return 1;
}
/* a string into o (cap bytes with the 0; longer ones are cut, the rest is still read); o may be NULL */
static int jstr(J *j, char *o, int cap) {
    int n = 0, full = 0;
    if (j->p >= j->end || *j->p != '"') return jfail(j);
    j->p++;
    while (j->p < j->end) {
        unsigned char c = (unsigned char)*j->p;
        if (c == '"') { j->p++; if (o) o[n] = 0; return 1; }
        unsigned cp;
        if (c == '\\') {
            if (j->end - j->p < 2) return jfail(j);
            char e = j->p[1]; j->p += 2;
            switch (e) {
            case '"': cp = '"'; break;   case '\\': cp = '\\'; break; case '/': cp = '/'; break;
            case 'b': cp = 8; break;     case 'f': cp = 12; break;    case 'n': cp = 10; break;
            case 'r': cp = 13; break;    case 't': cp = 9; break;
            case 'u':
                if (!hex4(j, &cp)) return jfail(j);
                if (cp >= 0xD800 && cp < 0xDC00) {            /* a surrogate pair, or U+FFFD */
                    unsigned lo;
                    if (j->end - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u') {
                        const char *save = j->p; j->p += 2;
                        if (hex4(j, &lo) && lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else { j->p = save; cp = 0xFFFD; }
                    } else cp = 0xFFFD;
                } else if (cp >= 0xDC00 && cp < 0xE000) cp = 0xFFFD;
                if (cp == 0) cp = 0xFFFD;                    /* no 0 inside a name */
                break;
            default: return jfail(j);
            }
            if (o && !full && !put_cp(o, &n, cap, cp)) full = 1;
            continue;
        }
        /* raw bytes: one UTF-8 sequence at a time (invalid bytes become U+FFFD) */
        int l = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        int ok = l > 0 && j->end - j->p >= l;
        for (int i = 1; ok && i < l; i++) if (((unsigned char)j->p[i] & 0xC0) != 0x80) ok = 0;
        if (!ok) { j->p++; if (o && !full && !put_cp(o, &n, cap, 0xFFFD)) full = 1; continue; }
        if (o && !full) {
            if (n + l >= cap) full = 1;
            else { memcpy(o + n, j->p, (size_t)l); n += l; }
        }
        j->p += l;
    }
    return jfail(j);                                  /* no closing quote */
}
static int jnum(J *j, double *v) {
    char b[64]; int n = 0;
    while (j->p < j->end && n < 63 && strchr("+-0123456789.eE", *j->p) && *j->p) b[n++] = *j->p++;
    if (n == 0 || n == 63) return jfail(j);
    b[n] = 0;
    char *e; double x = strtod(b, &e);
    if (*e) return jfail(j);
    *v = x;
    return 1;
}
static int jlit(J *j, const char *w) {
    size_t l = strlen(w);
    if ((size_t)(j->end - j->p) < l || memcmp(j->p, w, l)) return jfail(j);
    j->p += l;
    return 1;
}
static int jskip(J *j, int depth) {
    if (depth > RT_MAX_DEPTH) return jfail(j);
    jws(j);
    if (j->p >= j->end) return jfail(j);
    char c = *j->p;
    if (c == '"') return jstr(j, NULL, 0);
    if (c == 't') return jlit(j, "true");
    if (c == 'f') return jlit(j, "false");
    if (c == 'n') return jlit(j, "null");
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        j->p++; jws(j);
        if (j->p < j->end && *j->p == close) { j->p++; return 1; }
        for (;;) {
            if (c == '{') { jws(j); if (!jstr(j, NULL, 0)) return 0; jws(j); if (j->p >= j->end || *j->p != ':') return jfail(j); j->p++; }
            if (!jskip(j, depth + 1)) return 0;
            jws(j);
            if (j->p < j->end && *j->p == ',') { j->p++; continue; }
            if (j->p < j->end && *j->p == close) { j->p++; return 1; }
            return jfail(j);
        }
    }
    double d; return jnum(j, &d);
}

/* ---- the table ---------------------------------------------------------------------- */
static void rt_free(RTab *t) {
    if (!t) return;
    for (int i = 0; i < t->n; i++) { free(t->e[i].artist); free(t->e[i].title); free(t->e[i].key); }
    free(t->e); free(t->s1); free(t->s2); free(t->h1); free(t->h2); free(t);
}
static int rt_add(RTab *t, const char *key, const char *artist, const char *title, double avg, double votes, int cert) {
    if (t->n == t->ecap) {
        int nc = t->ecap ? t->ecap * 2 : 512;
        REnt *ne = realloc(t->e, sizeof *ne * (size_t)nc);
        if (!ne) return 0;
        t->e = ne; t->ecap = nc;
    }
    if (!isfinite(avg) || avg < 0) avg = 0;
    if (avg > 5) avg = 5;
    if (!isfinite(votes) || votes < 0) votes = votes > 0 ? 1e9 : 0;
    if (votes > 1e9) votes = 1e9;
    REnt *e = &t->e[t->n];
    e->key = strdup(key); e->artist = strdup(artist); e->title = strdup(title);
    if (!e->key || !e->artist || !e->title) { free(e->key); free(e->artist); free(e->title); return 0; }
    e->avg = (float)avg; e->votes = (int)votes; e->cert = cert; e->t = 0;
    t->n++;
    return 1;
}
static void rt_index(RTab *t) {
    int cap = 64; while (cap < t->n * 2 + 16) cap *= 2;
    t->cap = cap;
    t->s1 = malloc(sizeof(int) * (size_t)cap); t->s2 = malloc(sizeof(int) * (size_t)cap);
    t->h1 = malloc(sizeof(uint64_t) * (size_t)cap); t->h2 = malloc(sizeof(uint64_t) * (size_t)cap);
    if (!t->s1 || !t->s2 || !t->h1 || !t->h2) { t->cap = 0; return; }
    for (int k = 0; k < cap; k++) t->s1[k] = t->s2[k] = -1;
    for (int i = 0; i < t->n; i++) {                  /* a repeat: the first wins */
        const REnt *e = &t->e[i];
        if (e->artist[0] && e->title[0]) {
            uint64_t h = h_at(e->artist, e->title);
            for (int k = (int)(h & (uint64_t)(cap - 1));; k = (k + 1) & (cap - 1)) {
                int o = t->s1[k];
                if (o < 0) { t->s1[k] = i; t->h1[k] = h; break; }
                if (t->h1[k] == h && !fold_cmp(t->e[o].artist, e->artist) && !fold_cmp(t->e[o].title, e->title)) break;
            }
        }
        if (e->key[0]) {
            uint64_t h = h_key3(e->key, "", "");
            for (int k = (int)(h & (uint64_t)(cap - 1));; k = (k + 1) & (cap - 1)) {
                int o = t->s2[k];
                if (o < 0) { t->s2[k] = i; t->h2[k] = h; break; }
                if (t->h2[k] == h && !fold_cmp(t->e[o].key, e->key)) break;
            }
        }
    }
}

/* parse a whole file; NULL (and *where = the byte) if it is not this JSON shape.
 * mine: own ratings (my_ratings.json): "stars" 1..5 (0 = a dated clear) and "time" instead of avg / votes */
static RTab *rt_parse(const char *buf, long len, long *where, int mine) {
    J j = { buf, buf + len, 0 };
    if (len >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) j.p += 3;
    RTab *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    static char key[RT_MAX_STR], artist[RT_MAX_STR], title[RT_MAX_STR], field[64];
    jws(&j);
    if (j.p >= j.end || *j.p != '{') { jfail(&j); goto bad; }
    j.p++; jws(&j);
    if (j.p < j.end && *j.p == '}') j.p++;
    else for (;;) {
        jws(&j);
        if (!jstr(&j, key, sizeof key)) goto bad;
        jws(&j);
        if (j.p >= j.end || *j.p != ':') { jfail(&j); goto bad; }
        j.p++; jws(&j);
        if (j.p < j.end && *j.p == '{') {             /* a song */
            artist[0] = title[0] = 0;
            double avg = 0, votes = 0, stars = -1, when = 0; int cert = 0;
            j.p++; jws(&j);
            if (j.p < j.end && *j.p == '}') j.p++;
            else for (;;) {
                jws(&j);
                if (!jstr(&j, field, sizeof field)) goto bad;
                jws(&j);
                if (j.p >= j.end || *j.p != ':') { jfail(&j); goto bad; }
                j.p++; jws(&j);
                char c = j.p < j.end ? *j.p : 0;
                int num = c == '-' || (c >= '0' && c <= '9');
                if (!strcmp(field, "artist") && c == '"') { if (!jstr(&j, artist, sizeof artist)) goto bad; }
                else if (!strcmp(field, "title") && c == '"') { if (!jstr(&j, title, sizeof title)) goto bad; }
                else if (!strcmp(field, "avg") && num) { if (!jnum(&j, &avg)) goto bad; }
                else if (!strcmp(field, "votes") && num) { if (!jnum(&j, &votes)) goto bad; }
                else if (!strcmp(field, "certified") && c == 't') { if (!jlit(&j, "true")) goto bad; cert = 1; }
                else if (mine && !strcmp(field, "stars") && num) { if (!jnum(&j, &stars)) goto bad; }
                else if (mine && !strcmp(field, "time") && num) { if (!jnum(&j, &when)) goto bad; }
                else if (!jskip(&j, 2)) goto bad;     /* anything else, or a field of another type */
                jws(&j);
                if (j.p < j.end && *j.p == ',') { j.p++; continue; }
                if (j.p < j.end && *j.p == '}') { j.p++; break; }
                jfail(&j); goto bad;
            }
            if (mine) {                               /* own: whole stars 1..5, 0 = cleared at "time"; anything else is no rating */
                int s = isfinite(stars) ? (int)floor(stars + 0.5) : -1;
                if (s >= 0 && s <= 5 && (artist[0] || title[0])) {
                    if (!rt_add(t, key, artist, title, s, 1, 0)) { jfail(&j); goto bad; }
                    t->e[t->n - 1].t = isfinite(when) && when > 0 ? when : 0;
                }
            } else if (!rt_add(t, key, artist, title, avg, votes, cert)) { jfail(&j); goto bad; }
        } else if (!jskip(&j, 1)) goto bad;           /* not a song: skipped */
        jws(&j);
        if (j.p < j.end && *j.p == ',') { j.p++; continue; }
        if (j.p < j.end && *j.p == '}') { j.p++; break; }
        jfail(&j); goto bad;
    }
    jws(&j);
    if (j.p != j.end) { jfail(&j); goto bad; }       /* something after the object */
    rt_index(t);
    if (!t->cap && t->n) { rt_free(t); return NULL; }
    return t;
bad:
    *where = (long)(j.p - buf);
    rt_free(t);
    return NULL;
}

static const REnt *rt_find(const RTab *t, const char *artist, const char *title) {
    if (!t || !t->cap || !title) return NULL;
    if (!artist) artist = "";
    int m = t->cap - 1;
    if (artist[0] && title[0]) {
        uint64_t h = h_at(artist, title);
        for (int k = (int)(h & (uint64_t)m); t->s1[k] >= 0; k = (k + 1) & m) {
            const REnt *e = &t->e[t->s1[k]];
            if (t->h1[k] == h && !fold_cmp(e->artist, artist) && !fold_cmp(e->title, title)) return e;
        }
    }
    const char *sep = artist[0] ? " - " : "";           /* no artist: the title may be "Artist - Title" */
    if (!title[0] && !artist[0]) return NULL;
    uint64_t h = h_key3(artist, sep, title);
    for (int k = (int)(h & (uint64_t)m); t->s2[k] >= 0; k = (k + 1) & m) {
        const REnt *e = &t->e[t->s2[k]];
        if (t->h2[k] == h && eq_key3(e->key, artist, sep, title)) return e;
    }
    return NULL;
}

/* ---- public ------------------------------------------------------------------------- */
void ratings_set_file(const char *path) {
    str_copy(g_file, sizeof g_file, path ? path : "");
    const char *base = g_file;                        /* Redwave's own file is never read as the chat's */
    for (const char *p = g_file; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    if (base[0] && !SDL_strcasecmp(base, "my_ratings.json")) {
        od2_log("ratings: ratings_file = %s refused: that is Redwave's own ratings file (no chat ratings shown)", g_file);
        ui_toast("ratings_file can't be my_ratings.json -- chat ratings are off");
        g_file[0] = 0;
    }
    rt_free(g_rt); g_rt = NULL;
    g_stamp = ~0ull; g_next = -1; g_missing_logged = 0; g_gen++;   /* (never a real stamp: the first poll always looks) */
    g_lib_gen = -1; g_lib_done = -1;
}

int ratings_on(void) { return g_file[0] != 0; }
int ratings_gen(void) { return g_gen; }
int ratings_count(void) { return g_rt ? g_rt->n : 0; }

int ratings_find(const char *artist, const char *title, Rating *out) {
    const REnt *e = rt_find(g_rt, artist, title);
    if (!e) return 0;
    if (out) {
        out->avg = e->avg; out->votes = e->votes; out->certified = e->cert; out->mine = 0;
        int h = (int)floorf(e->avg * 2 + 0.5f);
        out->halves = e->votes <= 0 ? 0 : h < 0 ? 0 : h > 10 ? 10 : h;
    }
    return 1;
}

int ratings_matched(void) {
    int m = 0;
    for (int i = 0; i < g_lib.n; i++) {
        const LibEntry *e = &g_lib.e[i];
        if (e->kind == LIB_TRACK && rt_find(g_rt, e->artist, e->title)) m++;
    }
    return m;
}

static void log_counts(double t0, const char *why) {
    int m = ratings_matched();
    od2_log("ratings: %d loaded, %d matched library tracks (%.1f ms%s)", ratings_count(), m, (now_seconds() - t0) * 1000, why);
}

int ratings_poll(double now) {
    if (!g_file[0]) return 0;
    int changed = 0;
    if (g_next < 0 || now >= g_next || now < g_next - 2 * RT_CHECK_SEC) {
        g_next = now + RT_CHECK_SEC;
        uint64_t st = plat_file_stamp(g_file);
        if (st != g_stamp) {
            double t0 = now_seconds();
            g_stamp = st;
            if (!st) {
                if (!g_missing_logged) od2_log("ratings: %s not found (no stars until it is there)", g_file);
                g_missing_logged = 1;
                if (g_rt) { rt_free(g_rt); g_rt = NULL; g_gen++; changed = 1; }
            } else {
                g_missing_logged = 0;
                long len = 0, where = 0;
                char *buf = plat_read_shared(g_file, RT_MAX_BYTES, &len);
                RTab *t = buf ? rt_parse(buf, len, &where, 0) : NULL;
                free(buf);
                if (t) {
                    RTab *old = g_rt; g_rt = t; rt_free(old);   /* one pointer swap: the next lookup sees the whole new table */
                    g_gen++; changed = 1;
                    log_counts(t0, "");
                    g_lib_gen = g_lib.gen; g_lib_done = atomic_load(&g_lib.done);
                } else if (len == -2) od2_log("ratings: %s is over %ld MB, not read (keeping %d)", g_file, RT_MAX_BYTES >> 20, ratings_count());
                else if (!buf) { od2_log("ratings: cannot read %s (keeping %d, trying again)", g_file, ratings_count()); g_stamp = ~0ull; }
                else od2_log("ratings: %s is not ratings JSON (at byte %ld of %ld), keeping %d", g_file, where, len, ratings_count());
            }
        }
    }
    /* the library changed (another folder, a crate, the worker done naming): the count again, once */
    int done = atomic_load(&g_lib.done);
    if (g_rt && (g_lib_gen != g_lib.gen || g_lib_done != done)) {
        g_lib_gen = g_lib.gen; g_lib_done = done;
        log_counts(now_seconds(), ", library changed");
    }
    return changed;
}

/* ---- own ratings ------------------------------------------------------------------- */
/* The user's own stars, given in the library window (a click on the RATING column,
 * or right-click > Rate). The table lives on the main thread; only the writing of the
 * files runs on a short-lived writer thread, from a copy.
 *
 * <data>/my_ratings.json, written by Redwave only (a temporary file, flushed to the
 * disk, then put in place of the old one: a crash or a full disk leaves the old file):
 *   { "_format": "...",
 *     "Artist - Title": { "artist": "Artist", "title": "Title", "stars": 4, "time": 1797000000 }, ... }
 * stars 1..5, or 0 = cleared at that time (kept, so that two Redwaves on one data
 * folder merge a clear too); time = the latest change (unix seconds). The key and the
 * matching are the same as for the ratings file (artist + title in the fold, then
 * "artist - title").
 * Saving: a change marks the table dirty; MY_SAVE_DELAY later (clicks in a row become
 * one save) myrate_poll() re-reads the file if another program changed it since our
 * last load or save and merges it by song (the newer time wins, clears included),
 * copies the table and hands the copy to the writer. A file that is not this JSON is
 * moved aside at start to my_ratings.json.<date-time>.bad; a file that is there but
 * cannot be read is never replaced in that run. A save that fails keeps the ratings in
 * memory and is tried again with the next change and at quit (what never got saved is
 * lost then).
 *
 * <data>/ratings_history.jsonl gets one line per change once the save that holds it
 * worked, so a recap can say "rated this month":
 *   {"time":1797000000,"artist":"A","title":"T","stars":4}   (0 = cleared) */
#define MY_MAX_BYTES (32L << 20)
#define MY_SAVE_DELAY 0.4
typedef struct { char *key, *artist, *title; int stars; long long t; } MyRow;   /* a copy for the writer, or a history line */
typedef struct {
    MyRow *rows; int n;               /* the table */
    MyRow *hist; int nh;              /* history lines: appended once the table is saved */
    char file[1100], hist_file[1100];
    int result, hist_ok;              /* 0 saved; history appended */
    uint64_t stamp;                   /* the file's stamp right after our save */
    double ms;
    SDL_atomic_t done;
} MyJob;
static RTab   *g_my;
static char    g_my_file[1100], g_my_hist[1100];
static int     g_my_nosave, g_my_dirty, g_my_failing, g_my_live;
static double  g_my_due = -1;          /* the save is due at this poll time (-1: at the next poll + delay) */
static uint64_t g_my_stamp;            /* the file as we last read or wrote it */
static MyRow  *g_my_pend; static int g_my_npend, g_my_cpend;   /* history lines not saved yet */
static MyJob  *g_my_job; static SDL_Thread *g_my_thr;
static int     g_my_quitting;

static void my_reindex(void) {
    free(g_my->s1); free(g_my->s2); free(g_my->h1); free(g_my->h2);
    g_my->s1 = g_my->s2 = NULL; g_my->h1 = g_my->h2 = NULL;
    rt_index(g_my);
}
static int my_stars(const REnt *e) { return (int)(e->avg + 0.5f); }
static void my_count(void) { g_my_live = 0; if (g_my) for (int i = 0; i < g_my->n; i++) if (my_stars(&g_my->e[i]) > 0) g_my_live++; }

void myrate_load(const char *data_dir) {
    snprintf(g_my_file, sizeof g_my_file, "%s/my_ratings.json", data_dir);
    snprintf(g_my_hist, sizeof g_my_hist, "%s/ratings_history.jsonl", data_dir);
    rt_free(g_my); g_my = NULL; g_my_nosave = 0; g_my_dirty = 0; g_my_stamp = 0;
    double t0 = now_seconds();
    uint64_t st = plat_file_stamp(g_my_file);
    if (st) {
        long len = 0, where = 0;
        char *buf = plat_read_shared(g_my_file, MY_MAX_BYTES, &len);
        if (!buf) {
            od2_log("ratings: cannot read %s%s: own ratings are off this run (the file is kept as it is)",
                    g_my_file, len == -2 ? " (too big)" : "");
            g_my_nosave = 1;
        } else {
            g_my = rt_parse(buf, len, &where, 1);
            free(buf);
            if (g_my) g_my_stamp = st;
            else {
                char bad[1200], ts[32]; time_t now = time(NULL); struct tm *lt = localtime(&now);
                if (!lt || !strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", lt)) snprintf(ts, sizeof ts, "%lld", (long long)now);
                snprintf(bad, sizeof bad, "%s.%s.bad", g_my_file, ts);
                if (plat_move_file(g_my_file, bad) == 0) {
                    od2_log("ratings: %s is damaged (at byte %ld of %ld): kept as %s, own ratings start empty", g_my_file, where, len, bad);
                    ui_toast("my_ratings.json was damaged: kept as my_ratings.json.%s.bad", ts);
                } else {
                    od2_log("ratings: %s is damaged and cannot be moved aside: own ratings are off this run", g_my_file);
                    g_my_nosave = 1;
                }
            }
        }
    }
    if (!g_my && (g_my = calloc(1, sizeof *g_my)) != NULL) rt_index(g_my);
    my_count();
    od2_log("ratings: %d own ratings%s (%.1f ms)", g_my_live, g_my_nosave ? " (read-only this run)" : "", (now_seconds() - t0) * 1000);
    g_gen++;
}

int myrate_count(void) { return g_my_live; }

int myrate_get(const char *artist, const char *title) {
    const REnt *e = rt_find(g_my, artist, title);
    return e ? my_stars(e) : 0;
}

static void rows_free(MyRow *r, int n) {
    for (int i = 0; i < n; i++) { free(r[i].key); free(r[i].artist); free(r[i].title); }
    free(r);
}

/* the writer: the table to a temporary file, flushed, put in place; then the history lines (one open) */
static int my_write(void *arg) {
    MyJob *j = arg;
    double t0 = now_seconds();
    char tmp[1200]; snprintf(tmp, sizeof tmp, "%s.tmp", j->file);
    j->result = -1;
    FILE *f = fopen(tmp, "wb");
    if (f) {
        fputs("{\n  \"_format\": \"Redwave my_ratings 1: your own stars (1-5, 0 = cleared) and when you gave them. Redwave writes this file.\"", f);
        for (int i = 0; i < j->n; i++) {
            const MyRow *e = &j->rows[i];
            fputs(",\n  ", f); json_str(f, e->key);
            fputs(": {\"artist\": ", f); json_str(f, e->artist);
            fputs(", \"title\": ", f); json_str(f, e->title);
            fprintf(f, ", \"stars\": %d, \"time\": %lld}", e->stars, e->t);
        }
        fputs("\n}\n", f);
        int ok = !ferror(f) && plat_sync_file(f) == 0;    /* on the disk before it replaces the old file */
        if (fclose(f) != 0) ok = 0;
        if (ok && plat_replace_file(tmp, j->file) == 0) { j->result = 0; j->stamp = plat_file_stamp(j->file); }
        else remove(tmp);
    }
    j->hist_ok = 1;
    if (j->result == 0 && j->nh) {
        FILE *h = fopen(j->hist_file, "ab");
        if (!h) j->hist_ok = 0;
        else {
            for (int i = 0; i < j->nh; i++) {
                fprintf(h, "{\"time\":%lld,\"artist\":", j->hist[i].t); json_str(h, j->hist[i].artist);
                fputs(",\"title\":", h); json_str(h, j->hist[i].title);
                fprintf(h, ",\"stars\":%d}\n", j->hist[i].stars);
            }
            if (fclose(h) != 0) j->hist_ok = 0;
        }
    }
    j->ms = (now_seconds() - t0) * 1000;
    SDL_AtomicSet(&j->done, 1);
    return 0;
}

/* another program (a second Redwave on this data folder) saved since our last load / save:
 * take its newer songs, its newer clears too */
static void my_merge_disk(void) {
    uint64_t st = plat_file_stamp(g_my_file);
    if (!st || st == g_my_stamp) return;
    long len = 0, where = 0;
    char *buf = plat_read_shared(g_my_file, MY_MAX_BYTES, &len);
    RTab *d = buf ? rt_parse(buf, len, &where, 1) : NULL;
    free(buf);
    if (!d) { od2_log("ratings: %s changed but cannot be read now (not merged; ours replaces it)", g_my_file); return; }
    int took = 0, n0 = g_my->n;
    for (int i = 0; i < d->n; i++) {
        const REnt *e = &d->e[i];
        const REnt *f = rt_find(g_my, e->artist, e->title);   /* the index is from before: new ones go at the end */
        if (f && f - g_my->e < n0) {
            REnt *m = &g_my->e[f - g_my->e];
            if (e->t > m->t) { m->avg = e->avg; m->t = e->t; took++; }
        } else if (!f && rt_add(g_my, e->key, e->artist, e->title, e->avg, 1, 0)) { g_my->e[g_my->n - 1].t = e->t; took++; }
    }
    rt_free(d);
    if (g_my->n != n0) my_reindex();
    g_my_stamp = st;
    if (took) { my_count(); g_gen++; }
    od2_log("ratings: %s was changed by another program: %d song%s merged", g_my_file, took, took == 1 ? "" : "s");
}

static void my_job_finish(void) {
    MyJob *j = g_my_job;
    if (g_my_thr) SDL_WaitThread(g_my_thr, NULL);
    g_my_thr = NULL; g_my_job = NULL;
    if (j->ms > 20) od2_log("ratings: writing %d own ratings took %.0f ms (%s)", j->n, j->ms, g_my_quitting ? "at quit" : "writer thread");
    if (j->result == 0) {
        g_my_stamp = j->stamp;
        if (g_my_failing) od2_log("ratings: %s saved again", g_my_file);
        g_my_failing = 0;
        if (!j->hist_ok) od2_log("ratings: cannot append %s (%d line%s)", j->hist_file, j->nh, j->nh == 1 ? "" : "s");
        rows_free(j->hist, j->nh);
    } else {
        /* not saved: its history lines go back in front of the newer ones */
        MyRow *m = malloc(sizeof *m * (size_t)(j->nh + g_my_npend + 1));
        if (m) {
            memcpy(m, j->hist, sizeof *m * (size_t)j->nh);
            if (g_my_npend) memcpy(m + j->nh, g_my_pend, sizeof *m * (size_t)g_my_npend);
            free(g_my_pend); free(j->hist); g_my_pend = m; g_my_npend += j->nh; g_my_cpend = g_my_npend + 1;
        } else rows_free(j->hist, j->nh);
        g_my_dirty = 1; g_my_due = 1e300;            /* again with the next change, or at quit */
        if (!g_my_failing) {
            od2_log("ratings: cannot save %s (kept until it works: the next change and at quit try again)", g_my_file);
            helper_toast("Could not save your rating (is my_ratings.json read-only?) -- kept for now");
        }
        g_my_failing = 1;
    }
    rows_free(j->rows, j->n);
    free(j);
}

/* the dirty table, merged and copied, to the writer (wait: in this thread, at quit) */
static void my_job_start(int wait) {
    if (!g_my || g_my_nosave || g_my_job) return;
    double t0 = now_seconds();
    my_merge_disk();
    MyJob *j = calloc(1, sizeof *j);
    MyRow *rows = j ? calloc((size_t)g_my->n + 1, sizeof *rows) : NULL;
    if (!rows) { free(j); return; }
    for (int i = 0; i < g_my->n; i++) {
        const REnt *e = &g_my->e[i];
        rows[i] = (MyRow){ strdup(e->key), strdup(e->artist), strdup(e->title), my_stars(e), (long long)e->t };
        if (!rows[i].key || !rows[i].artist || !rows[i].title) { rows_free(rows, i + 1); free(j); return; }
    }
    j->rows = rows; j->n = g_my->n;
    j->hist = g_my_pend; j->nh = g_my_npend; g_my_pend = NULL; g_my_npend = g_my_cpend = 0;
    str_copy(j->file, sizeof j->file, g_my_file); str_copy(j->hist_file, sizeof j->hist_file, g_my_hist);
    g_my_dirty = 0; g_my_due = -1;
    g_my_job = j;
    if (j->n >= 1000) od2_log("ratings: %d own ratings handed to the writer (%.1f ms on this thread)", j->n, (now_seconds() - t0) * 1000);
    g_my_thr = wait ? NULL : SDL_CreateThread(my_write, "myrate", j);
    if (!g_my_thr) { my_write(j); my_job_finish(); }   /* at quit, or no thread: here */
}

/* main loop (and the test loop): finished writes, and the save that is due */
void myrate_poll(double now) {
    if (g_my_job && SDL_AtomicGet(&g_my_job->done)) my_job_finish();
    if (!g_my_dirty || g_my_job) return;
    if (g_my_due < 0) { g_my_due = now + MY_SAVE_DELAY; return; }
    if (now >= g_my_due) my_job_start(0);
}

static void my_pend(const char *a, const char *t, int stars, long long when) {
    if (g_my_npend == g_my_cpend) {
        int nc = g_my_cpend ? g_my_cpend * 2 : 64;
        MyRow *m = realloc(g_my_pend, sizeof *m * (size_t)nc);
        if (!m) return;
        g_my_pend = m; g_my_cpend = nc;
    }
    MyRow r = { NULL, strdup(a), strdup(t), stars, when };
    if (!r.artist || !r.title) { free(r.artist); free(r.title); return; }
    g_my_pend[g_my_npend++] = r;
}

/* n songs to `stars` (0 clears). *changed (may be NULL): how many really changed.
 * 0 done (saved a moment later by myrate_poll), -1 own ratings are off this run */
int myrate_set(const char *const *artist, const char *const *title, int n, int stars, int *changed) {
    int ch = 0;
    if (changed) *changed = 0;
    if (!g_my || g_my_nosave) return -1;
    if (stars < 0) stars = 0;
    if (stars > 5) stars = 5;
    long long now = (long long)time(NULL);
    int n0 = g_my->n, added = 0;
    for (int k = 0; k < n; k++) {
        const char *a = artist[k] ? artist[k] : "", *t = title[k] ? title[k] : "";
        if (!a[0] && !t[0]) continue;
        const REnt *f = rt_find(g_my, a, t);          /* the index is from before this call: songs added below are not in it */
        if (f && f - g_my->e < n0) {
            REnt *e = &g_my->e[f - g_my->e];
            if (my_stars(e) == stars) continue;
            e->avg = (float)stars; e->t = (double)now;   /* 0: a dated clear */
        } else {
            if (!stars) continue;
            char key[RT_MAX_STR * 2 + 4];
            if (a[0]) snprintf(key, sizeof key, "%s - %s", a, t); else snprintf(key, sizeof key, "%s", t);
            if (!rt_add(g_my, key, a, t, stars, 1, 0)) continue;
            g_my->e[g_my->n - 1].t = (double)now;
            added++;
        }
        ch++;
        my_pend(a, t, stars, now);
    }
    if (!ch) return 0;
    if (added) my_reindex();
    if (added > 1) {                                  /* the same song twice in one call: the first stays */
        int gone = 0;
        for (int i = g_my->n - 1; i >= n0; i--) {
            const REnt *f = rt_find(g_my, g_my->e[i].artist, g_my->e[i].title);
            if (f && f != &g_my->e[i]) {
                REnt *e = g_my->e;
                free(e[i].artist); free(e[i].title); free(e[i].key);
                memmove(&e[i], &e[i + 1], sizeof *e * (size_t)(g_my->n - i - 1));
                g_my->n--; gone++;
            }
        }
        if (gone) my_reindex();
    }
    my_count();
    g_gen++;
    if (changed) *changed = ch;
    g_my_dirty = 1;
    if (g_my_due > 1e299) g_my_due = -1;             /* after a failed save: this change tries again */
    return 0;
}

/* at quit: the write in flight, then what is still unsaved (it waits here) */
void myrate_close(void) {
    g_my_quitting = 1;
    if (g_my_job) my_job_finish();                    /* waits for the writer */
    if (g_my_dirty) {
        my_job_start(1);
        if (g_my_dirty) od2_log("ratings: %s could not be saved: the latest own ratings are lost", g_my_file);
    }
    rt_free(g_my); g_my = NULL; g_my_dirty = 0; g_my_live = 0;
    rows_free(g_my_pend, g_my_npend); g_my_pend = NULL; g_my_npend = g_my_cpend = 0;
    g_my_quitting = 0;
}

int myrate_writable(void) { return g_my && !g_my_nosave; }

/* what the library's RATING column shows: the ratings file's stars when it is set (its
 * songs only), else the user's own */
int rating_shown(const char *artist, const char *title, Rating *out) {
    if (ratings_on()) return ratings_find(artist, title, out);
    int s = myrate_get(artist, title);
    if (!s) return 0;
    if (out) { out->avg = (float)s; out->votes = 1; out->certified = 0; out->halves = 2 * s; out->mine = 1; }
    return 1;
}
