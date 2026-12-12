/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* Song ratings: stars in the library, read from a JSON file another program
 * writes (a stream bot's vote command, for example). Redwave only reads it.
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

#define RT_MAX_BYTES (4L << 20)
#define RT_MAX_STR   512
#define RT_MAX_DEPTH 64
#define RT_CHECK_SEC 5.0

typedef struct { char *artist, *title, *key; float avg; int votes, cert; } REnt;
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
    e->avg = (float)avg; e->votes = (int)votes; e->cert = cert;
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

/* parse a whole file; NULL (and *where = the byte) if it is not this JSON shape */
static RTab *rt_parse(const char *buf, long len, long *where) {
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
            double avg = 0, votes = 0; int cert = 0;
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
                else if (!jskip(&j, 2)) goto bad;     /* anything else, or a field of another type */
                jws(&j);
                if (j.p < j.end && *j.p == ',') { j.p++; continue; }
                if (j.p < j.end && *j.p == '}') { j.p++; break; }
                jfail(&j); goto bad;
            }
            if (!rt_add(t, key, artist, title, avg, votes, cert)) { jfail(&j); goto bad; }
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
        out->avg = e->avg; out->votes = e->votes; out->certified = e->cert;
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
                RTab *t = buf ? rt_parse(buf, len, &where) : NULL;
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
