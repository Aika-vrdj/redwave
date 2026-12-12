/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* The songs database: clean artist / title names per file, kept apart from the
 * files' own tags (the files are never changed).
 *
 * <data>/songs.tsv, UTF-8, one song per line, written by
 * tools/import_mixxx_songs.py (or by hand):
 *   # Redwave songs v1 (path<TAB>artist<TAB>title)
 *   C:/Music/x/track.mp3<TAB>Artist<TAB>Title
 * Paths match like everywhere else in the app: \ and / are the same and, on
 * Windows, case does not count. An empty artist or title means "no override"
 * for that field. Lines starting with # are comments; a line without exactly
 * three fields (or with an empty path) is skipped and counted.
 *
 * Precedence of a track's artist / title: songs.tsv, then a crate's #EXTINF,
 * then the file's tags, then the file name. Loaded once at start and only read
 * afterwards, so any thread may look up. This version never writes the file. */
#include "od2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t h; const char *path, *artist, *title; } SEnt;
static SEnt *g_st; static int g_scap, g_sn;

static uint64_t spath_hash(const char *p) {             /* like library.c: separators and (Windows) case folded */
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

void songs_load(const char *data_dir) {
    char fn[1200]; snprintf(fn, sizeof fn, "%s/songs.tsv", data_dir);
    FILE *f = fopen(fn, "rb");
    if (!f) return;
    double t0 = now_seconds();
    char line[4096]; int bad = 0, n = 0, first = 1;
    char **rows = NULL; int rcap = 0;
    while (fgets(line, sizeof line, f)) {
        size_t ll = strlen(line);
        if (ll == sizeof line - 1 && line[ll - 1] != '\n') {   /* over-long line: drop the rest of it */
            int ch; while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            bad++; first = 0; continue;
        }
        char *s = line;
        if (first && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s += 3;   /* UTF-8 BOM */
        first = 0;
        s[strcspn(s, "\r\n")] = 0;
        if (!s[0] || s[0] == '#') continue;
        char *t1 = strchr(s, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2 || strchr(t2 + 1, '\t') || t1 == s) { bad++; continue; }
        if (n == rcap) {
            int nc = rcap ? rcap * 2 : 1024;
            char **nr = realloc(rows, sizeof *nr * nc);
            if (!nr) break;
            rows = nr; rcap = nc;
        }
        if ((rows[n] = strdup(s)) != NULL) n++;
    }
    fclose(f);
    int cap = 64; while (cap < n * 2 + 16) cap *= 2;
    SEnt *tab = calloc(cap, sizeof *tab);
    if (!tab) { for (int i = 0; i < n; i++) free(rows[i]); free(rows); return; }
    int stored = 0;
    for (int i = 0; i < n; i++) {
        char *p = rows[i], *a = strchr(p, '\t'); *a++ = 0;
        char *t = strchr(a, '\t'); *t++ = 0;
        uint64_t h = spath_hash(p);
        int k = (int)(h & (uint64_t)(cap - 1));
        for (;; k = (k + 1) & (cap - 1)) {
            if (!tab[k].path) { tab[k].h = h; tab[k].path = p; tab[k].artist = a; tab[k].title = t; stored++; break; }
            if (tab[k].h == h && path_same(tab[k].path, p)) { free(p); break; }   /* a repeat: the first wins */
        }
    }
    free(rows);
    g_st = tab; g_scap = cap; g_sn = stored;
    od2_log("songs: %d names loaded from %s (%d bad lines, %.0f ms)", stored, fn, bad, (now_seconds() - t0) * 1000);
}

int songs_get(const char *path, const char **artist, const char **title) {
    if (!g_st || !path || !*path) return 0;
    uint64_t h = spath_hash(path);
    for (int k = (int)(h & (uint64_t)(g_scap - 1));; k = (k + 1) & (g_scap - 1)) {
        if (!g_st[k].path) return 0;
        if (g_st[k].h == h && path_same(g_st[k].path, path)) {
            if (artist) *artist = g_st[k].artist;
            if (title) *title = g_st[k].title;
            return 1;
        }
    }
}

int songs_apply(const char *path, char *title, size_t tn, char *artist, size_t an) {
    const char *a, *t;
    if (!songs_get(path, &a, &t)) return 0;
    int r = 0;
    if (t[0]) { str_copy(title, tn, t); r = 1; }
    if (a[0]) { str_copy(artist, an, a); r = 1; }
    return r;
}

int songs_count(void) { return g_sn; }
