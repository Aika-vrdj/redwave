/* Red Wave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* Crates, as in Mixxx: named lists of songs that point at files wherever they
 * live. A crate is a pool: the order inside it does not matter (the song list
 * sorts by its column titles), and a path is in it at most once.
 *
 * One file per crate, <data>/crates/<file name>.m3u8, plain extended M3U in
 * UTF-8 so other apps can read it:
 *
 *     #EXTM3U
 *     #PLAYLIST:My crate
 *     #EXTINF:245,Artist - Title
 *     C:\Music\house\track.mp3
 *
 * The file name is the crate's name made safe for every file system; the
 * name itself is kept in #PLAYLIST. Reading accepts '/' or '\', relative
 * paths (from the file's folder) and file:// URLs. Every save writes a
 * temporary file and replaces the old one (plat_replace_file). Deleting a
 * crate deletes its .m3u8 only, never music. UI thread only. */
#define _GNU_SOURCE
#include "od2.h"
#include "plat.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

typedef struct {
    char       name[CRATE_NAME_MAX + 8];
    char       file[1100];
    CrateItem *it;
    uint64_t  *h;                 /* path hash per item */
    int        n, cap;
    int       *slot;              /* open-addressing index over h: item + 1, 0 = free (duplicate checks in O(1)) */
    int        scap;              /* a power of two, at least 2 n */
} Crate;

static Crate *g_c;
static int    g_nc;
static char   g_dir[1100];

/* ---- paths ----------------------------------------------------------------------- */
static uint64_t phash(const char *s) {               /* FNV-1a over the path as path_same() sees it */
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '\\') c = '/';
#if defined(_WIN32)
        if (c >= 'A' && c <= 'Z') c += 32;
#endif
        h = (h ^ c) * 1099511628211ull;
    }
    return h;
}

static char *dup_s(const char *s) {
    size_t l = s ? strlen(s) : 0;
    char *p = malloc(l + 1);
    if (p) { if (l) memcpy(p, s, l); p[l] = 0; }
    return p;
}

/* a + "/" + b, cut to n (whole characters) */
static void join(char *out, size_t n, const char *a, const char *b) {
    str_copy(out, n, a);
    size_t l = strlen(out);
    if (l + 1 < n) { out[l++] = '/'; out[l] = 0; str_copy(out + l, n - l, b); }
}

static int is_abs(const char *p) {
    return p[0] == '/' || p[0] == '\\' || (p[0] && p[1] == ':');
}

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* a line of an M3U: a path, a file:// URL, or a path relative to the list's folder */
static void line_path(const char *line, const char *list_dir, char *out, size_t n) {
    char tmp[1100];
    if (!strncasecmp(line, "file://", 7)) {
        const char *p = line + 7;
        if (!strncasecmp(p, "localhost/", 10)) p += 9;
        if (p[0] == '/' && p[1] && p[2] == ':') p++;  /* file:///C:/x -> C:/x */
        size_t o = 0;
        for (; *p && o + 1 < sizeof tmp; p++) {
            int a, b;
            if (*p == '%' && (a = hexv(p[1])) >= 0 && (b = hexv(p[2])) >= 0) { tmp[o++] = (char)(a * 16 + b); p += 2; }
            else tmp[o++] = *p;
        }
        tmp[o] = 0;
    } else str_copy(tmp, sizeof tmp, line);
    if (!is_abs(tmp) && list_dir[0]) join(out, n, list_dir, tmp);
    else str_copy(out, n, tmp);
    path_norm(out);
}

/* ---- reading / writing one file ----------------------------------------------------- */
static void chomp(char *s) {
    size_t l = strlen(s);
    while (l && (s[l - 1] == '\n' || s[l - 1] == '\r' || s[l - 1] == ' ' || s[l - 1] == '\t')) s[--l] = 0;
}

/* ---- the path index of a crate ------------------------------------------------------ */
static void idx_rebuild(Crate *c) {
    int cap = 64; while (cap < c->n * 2 + 16) cap *= 2;
    int *sl = calloc(cap, sizeof(int));
    if (!sl) return;                                  /* keeps the old (bigger) one */
    free(c->slot); c->slot = sl; c->scap = cap;
    for (int i = 0; i < c->n; i++) {
        int k = (int)(c->h[i] & (uint64_t)(cap - 1));
        while (sl[k]) k = (k + 1) & (cap - 1);
        sl[k] = i + 1;
    }
}
static int idx_find(const Crate *c, const char *path, uint64_t h) {
    if (!c->slot) {                                   /* no index (out of memory): the slow way */
        for (int i = 0; i < c->n; i++) if (c->h[i] == h && path_same(c->it[i].path, path)) return i;
        return -1;
    }
    for (int k = (int)(h & (uint64_t)(c->scap - 1)); c->slot[k]; k = (k + 1) & (c->scap - 1)) {
        int i = c->slot[k] - 1;
        if (c->h[i] == h && path_same(c->it[i].path, path)) return i;
    }
    return -1;
}

/* appends one item (the caller checked it is not there) */
static int push(Crate *c, const char *path, const char *artist, const char *title, int secs) {
    if (c->n == c->cap) {
        int cap = c->cap ? c->cap * 2 : 32;
        CrateItem *a = realloc(c->it, sizeof(CrateItem) * cap);
        if (!a) return -1;
        c->it = a;
        uint64_t *b = realloc(c->h, sizeof(uint64_t) * cap);
        if (!b) return -1;
        c->h = b; c->cap = cap;
    }
    CrateItem *e = &c->it[c->n];
    e->path = dup_s(path); e->artist = dup_s(artist); e->title = dup_s(title); e->secs = secs;
    if (!e->path || !e->artist || !e->title) { free(e->path); free(e->artist); free(e->title); return -1; }
    c->h[c->n] = phash(path);
    c->n++;
    if (!c->slot || c->n * 2 > c->scap) idx_rebuild(c);
    else {
        int k = (int)(c->h[c->n - 1] & (uint64_t)(c->scap - 1));
        while (c->slot[k]) k = (k + 1) & (c->scap - 1);
        c->slot[k] = c->n;
    }
    return 0;
}

static void free_crate(Crate *c) {
    for (int i = 0; i < c->n; i++) { free(c->it[i].path); free(c->it[i].artist); free(c->it[i].title); }
    free(c->it); free(c->h); free(c->slot);
    c->it = NULL; c->h = NULL; c->slot = NULL; c->n = c->cap = c->scap = 0;
}

/* one line of any length (NULL at the end of the file); *buf grows as needed */
static char *read_line(FILE *f, char **buf, size_t *cap) {
    size_t l = 0;
    if (!*buf) { *cap = 4096; *buf = malloc(*cap); if (!*buf) return NULL; }
    for (;;) {
        if (!fgets(*buf + l, (int)(*cap - l), f)) return l ? *buf : NULL;
        l += strlen(*buf + l);
        if (l && (*buf)[l - 1] == '\n') return *buf;
        if (l + 1 < *cap) return *buf;                /* the last line, no line break */
        char *nb = realloc(*buf, *cap * 2);
        if (!nb) return *buf;                         /* cut, rather than nothing */
        *buf = nb; *cap *= 2;
    }
}

static int read_list(const char *file, char *name, size_t nn, Crate *c) {
    FILE *f = fopen(file, "rb");
    if (!f) return -1;
    char dir[1100]; str_copy(dir, sizeof dir, file);
    { char *a = strrchr(dir, '/'), *b = strrchr(dir, '\\'), *s = a > b ? a : b; if (s) *s = 0; else dir[0] = 0; }
    if (name) name[0] = 0;
    char *line = NULL; size_t lcap = 0;
    char art[256] = "", tit[256] = "", p[1100];
    int secs = -1, have_inf = 0, first = 1;
    while (read_line(f, &line, &lcap)) {
        char *s = line;
        if (first && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s += 3;
        first = 0;
        chomp(s);
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) continue;
        if (!strncmp(s, "#PLAYLIST:", 10)) { if (name) { const char *v = s + 10; while (*v == ' ') v++; str_copy(name, nn, v); } continue; }
        if (!strncmp(s, "#EXTINF:", 8)) {
            secs = atoi(s + 8);
            const char *cm = strchr(s + 8, ',');
            art[0] = tit[0] = 0;
            if (cm) {
                cm++;
                const char *d = strstr(cm, " - ");
                if (d) {
                    size_t l = (size_t)(d - cm); if (l >= sizeof art) l = sizeof art - 1;
                    memcpy(art, cm, l); art[l] = 0;
                    while (l > 0 && ((unsigned char)art[l] & 0xC0) == 0x80) art[l--] = 0;   /* a cut: whole characters */
                    str_copy(tit, sizeof tit, d + 3);
                } else str_copy(tit, sizeof tit, cm);
            }
            have_inf = 1;
            continue;
        }
        if (s[0] == '#') continue;
        line_path(s, dir, p, sizeof p);
        if (idx_find(c, p, phash(p)) < 0)              /* a path is in a crate once */
            push(c, p, have_inf ? art : "", have_inf ? tit : "", have_inf ? secs : -1);
        have_inf = 0; secs = -1;
    }
    free(line);
    fclose(f);
    return 0;
}

int m3u8_read(const char *file, char *name, size_t nn, CrateItem **it, int *n) {
    Crate c; memset(&c, 0, sizeof c);
    if (read_list(file, name, nn, &c) != 0) { *it = NULL; *n = 0; return -1; }
    *it = c.it; *n = c.n;
    free(c.h); free(c.slot);
    return 0;
}

/* #EXTINF text: no line breaks */
static void inf_text(char *o, size_t n, const char *s) {
    str_copy(o, n, s ? s : "");
    for (char *p = o; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
}

int m3u8_write(const char *file, const char *name, const CrateItem *it, int n) {
    char tmp[1200]; snprintf(tmp, sizeof tmp, "%s.tmp", file);
    FILE *f = fopen(tmp, "wb");
    if (!f) { od2_log("crates: cannot write %s", tmp); return -1; }
    char nm[CRATE_NAME_MAX + 8]; inf_text(nm, sizeof nm, name);
    fprintf(f, "#EXTM3U\n#PLAYLIST:%s\n", nm);
    for (int i = 0; i < n; i++) {
        char a[256], t[256], p[1024];
        inf_text(a, sizeof a, it[i].artist); inf_text(t, sizeof t, it[i].title);
        str_copy(p, sizeof p, it[i].path);
#if defined(_WIN32)
        for (char *q = p; *q; q++) if (*q == '/') *q = '\\';   /* Windows apps expect '\' */
#endif
        if (a[0] && t[0]) fprintf(f, "#EXTINF:%d,%s - %s\n", it[i].secs > 0 ? it[i].secs : -1, a, t);
        else if (t[0]) fprintf(f, "#EXTINF:%d,%s\n", it[i].secs > 0 ? it[i].secs : -1, t);
        fprintf(f, "%s\n", p);
    }
    int ok = !ferror(f) && plat_sync_file(f) == 0;   /* on the disk before it replaces the old file */
    if (fclose(f) != 0) ok = 0;
    if (!ok || plat_replace_file(tmp, file) != 0) { remove(tmp); od2_log("crates: saving %s failed", file); return -1; }
    return 0;
}

/* ---- file names ---------------------------------------------------------------------- */
/* the crate's name made safe as a file name on Windows, macOS and Linux */
static void sanitize(const char *name, char *o, size_t n) {
    char t[CRATE_NAME_MAX * 2 + 8];
    size_t k = 0;
    for (const unsigned char *p = (const unsigned char *)name; *p && k + 1 < sizeof t; p++)
        t[k++] = (*p < 32 || strchr("<>:\"/\\|?*", *p)) ? '_' : (char)*p;
    t[k] = 0;
    char *s = t; while (*s == ' ' || *s == '.') s++;   /* no leading dots (hidden) or spaces */
    size_t l = strlen(s);
    while (l && (s[l - 1] == ' ' || s[l - 1] == '.')) s[--l] = 0;
    static const char *RES[] = { "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$",
                                 "COM0", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
                                 "COM\xC2\xB9", "COM\xC2\xB2", "COM\xC2\xB3",   /* COM and LPT with a superscript 1, 2, 3 */
                                 "LPT0", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
                                 "LPT\xC2\xB9", "LPT\xC2\xB2", "LPT\xC2\xB3" };
    char stem[16]; size_t sl = strcspn(s, ".");
    while (sl && s[sl - 1] == ' ') sl--;              /* "CON .txt" is reserved too */
    int reserved = 0;
    if (sl < sizeof stem) {
        memcpy(stem, s, sl); stem[sl] = 0;
        for (size_t i = 0; i < sizeof RES / sizeof RES[0]; i++) if (!strcasecmp(stem, RES[i])) reserved = 1;
    }
    char u[CRATE_NAME_MAX * 2 + 16];
    snprintf(u, sizeof u, "%s%s", reserved ? "_" : "", s[0] ? s : "crate");
    str_copy(o, n < 121 ? n : 121, u);                 /* at most 120 bytes, whole characters */
}

/* <dir>/<safe name>.m3u8 that no other crate (or other file) uses; skip = the crate being renamed */
static void unique_file(const char *name, int skip, char *out, size_t n) {
    char base[128]; sanitize(name, base, sizeof base);
    for (int k = 1; k < 1000; k++) {
        if (k == 1) snprintf(out, n, "%s/%s.m3u8", g_dir, base);
        else snprintf(out, n, "%s/%s (%d).m3u8", g_dir, base, k);
        int used = 0;
        for (int i = 0; i < g_nc && !used; i++) if (i != skip && path_same(g_c[i].file, out)) used = 1;
        if (!used && skip >= 0 && path_same(g_c[skip].file, out)) return;   /* its own file */
        struct stat st;
        if (!used && stat(out, &st) != 0) return;
    }
}

int crate_file_name(const char *name, char *out, size_t n) { unique_file(name, -1, out, n); return 0; }

/* ---- the list of crates -------------------------------------------------------------- */
static int cmp_crate(const void *a, const void *b) {
    const Crate *x = a, *y = b;
    int c = fold_cmp(x->name, y->name);
    return c ? c : strcmp(x->name, y->name);
}
static void sort_crates(void) { if (g_nc > 1) qsort(g_c, g_nc, sizeof(Crate), cmp_crate); }

static int index_of_file(const char *file) {
    for (int i = 0; i < g_nc; i++) if (!strcmp(g_c[i].file, file)) return i;
    return -1;
}


static Crate *grow(void) {
    Crate *p = realloc(g_c, sizeof(Crate) * (g_nc + 1));
    if (!p) return NULL;
    g_c = p;
    Crate *c = &g_c[g_nc++];
    memset(c, 0, sizeof *c);
    return c;
}

void crates_init(const char *data_dir) {
    for (int i = 0; i < g_nc; i++) free_crate(&g_c[i]);
    free(g_c); g_c = NULL; g_nc = 0;
    snprintf(g_dir, sizeof g_dir, "%s/crates", data_dir);
    plat_mkdir(g_dir);
    DIR *d = opendir(g_dir);
    if (!d) { od2_log("crates: no folder %s", g_dir); return; }
    struct dirent *de;
    int tracks = 0;
    while ((de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if (de->d_name[0] == '.' || l < 6 || strcasecmp(de->d_name + l - 5, ".m3u8")) continue;
        Crate *c = grow();
        if (!c) break;
        join(c->file, sizeof c->file, g_dir, de->d_name);
        if (read_list(c->file, c->name, sizeof c->name, c) != 0) { free_crate(c); g_nc--; continue; }
        if (!c->name[0]) {                             /* no #PLAYLIST: the file name */
            char s[256]; str_copy(s, sizeof s, de->d_name); s[strlen(s) - 5] = 0;
            str_copy(c->name, sizeof c->name, s);
        }
        tracks += c->n;
    }
    closedir(d);
    sort_crates();
    od2_log("crates: %d in %s (%d tracks)", g_nc, g_dir, tracks);
}

int crates_count(void) { return g_nc; }
const char *crate_name(int i) { return i >= 0 && i < g_nc ? g_c[i].name : ""; }
int crate_ntracks(int i) { return i >= 0 && i < g_nc ? g_c[i].n : 0; }
const char *crate_file(int i) { return i >= 0 && i < g_nc ? g_c[i].file : ""; }
const CrateItem *crate_items(int i, int *n) {
    if (i < 0 || i >= g_nc) { *n = 0; return NULL; }
    *n = g_c[i].n; return g_c[i].it;
}

int crate_find(const char *name) {
    for (int i = 0; i < g_nc; i++) if (!strcmp(g_c[i].name, name)) return i;
    for (int i = 0; i < g_nc; i++) if (!fold_cmp(g_c[i].name, name)) return i;
    return -1;
}

/* a name: trimmed, not empty, not too long, no line breaks, not taken (skip = itself) */
static int check_name(const char *in, char *out, int skip, char *msg, size_t mn) {
    while (*in == ' ' || *in == '\t') in++;
    char t[512]; str_copy(t, sizeof t, in);
    size_t l = strlen(t);
    while (l && (t[l - 1] == ' ' || t[l - 1] == '\t')) t[--l] = 0;
    if (!l) { snprintf(msg, mn, "A crate needs a name"); return -1; }
    if (l > CRATE_NAME_MAX) { snprintf(msg, mn, "That name is too long (%d bytes at most)", CRATE_NAME_MAX); return -1; }
    for (const char *p = t; *p; p++) if (*p == '\n' || *p == '\r') { snprintf(msg, mn, "No line breaks in a name"); return -1; }
    for (int i = 0; i < g_nc; i++)
        if (i != skip && !fold_cmp(g_c[i].name, t)) { snprintf(msg, mn, "There is already a crate called %.60s", g_c[i].name); return -1; }
    str_copy(out, CRATE_NAME_MAX + 8, t);
    return 0;
}

static int save(int i) { return m3u8_write(g_c[i].file, g_c[i].name, g_c[i].it, g_c[i].n); }

int crate_create(const char *name, char *msg, size_t mn) {
    char nm[CRATE_NAME_MAX + 8];
    msg[0] = 0;
    if (check_name(name, nm, -1, msg, mn) != 0) return -1;
    char file[1100]; unique_file(nm, -1, file, sizeof file);
    if (m3u8_write(file, nm, NULL, 0) != 0) { snprintf(msg, mn, "Could not write the crate file"); return -1; }
    Crate *c = grow();
    if (!c) { remove(file); snprintf(msg, mn, "Out of memory"); return -1; }
    str_copy(c->name, sizeof c->name, nm);
    str_copy(c->file, sizeof c->file, file);
    sort_crates();
    od2_log("crates: created %s (%s)", nm, file);
    return index_of_file(file);
}

int crate_rename(int i, const char *name, char *msg, size_t mn) {
    char nm[CRATE_NAME_MAX + 8];
    msg[0] = 0;
    if (i < 0 || i >= g_nc) return -1;
    if (check_name(name, nm, i, msg, mn) != 0) return -1;
    char file[1100]; unique_file(nm, i, file, sizeof file);
    if (m3u8_write(file, nm, g_c[i].it, g_c[i].n) != 0) { snprintf(msg, mn, "Could not write the crate file"); return -1; }
    if (strcmp(file, g_c[i].file) && !path_same(file, g_c[i].file)) remove(g_c[i].file);   /* the old file, now copied */
    od2_log("crates: renamed %s -> %s (%s)", g_c[i].name, nm, file);
    str_copy(g_c[i].name, sizeof g_c[i].name, nm);
    str_copy(g_c[i].file, sizeof g_c[i].file, file);
    sort_crates();
    return index_of_file(file);
}

int crate_delete(int i) {
    if (i < 0 || i >= g_nc) return -1;
    struct stat st;
    if (remove(g_c[i].file) != 0 && stat(g_c[i].file, &st) == 0) {   /* still there (locked, read-only): keep the crate */
        od2_log("crates: could not delete %s", g_c[i].file);
        return -1;
    }
    od2_log("crates: deleted %s (%s; music untouched)", g_c[i].name, g_c[i].file);
    free_crate(&g_c[i]);
    memmove(&g_c[i], &g_c[i + 1], sizeof(Crate) * (g_nc - i - 1));
    g_nc--;
    return 0;
}

int crate_has(int i, const char *path) {
    if (i < 0 || i >= g_nc) return 0;
    char p[1024]; str_copy(p, sizeof p, path); path_norm(p);
    return idx_find(&g_c[i], p, phash(p)) >= 0;
}

int crate_add(int i, const CrateItem *it, int n, int *dups) {
    int added = 0, dd = 0;
    if (dups) *dups = 0;
    if (i < 0 || i >= g_nc) return 0;
    Crate *c = &g_c[i];
    for (int k = 0; k < n; k++) {
        char p[1024]; str_copy(p, sizeof p, it[k].path); path_norm(p);
        if (!p[0]) continue;
        if (idx_find(c, p, phash(p)) >= 0) { dd++; continue; }
        if (push(c, p, it[k].artist, it[k].title, it[k].secs) == 0) added++;
    }
    if (added) save(i);
    if (dups) *dups = dd;
    return added;
}

int crate_insert_at(int i, const CrateItem *it, const int *pos, int n) {
    if (i < 0 || i >= g_nc) return 0;
    Crate *c = &g_c[i];
    int added = 0;
    for (int k = 0; k < n; k++) {                     /* pos ascending: each lands where it was */
        if (idx_find(c, it[k].path, phash(it[k].path)) >= 0) continue;
        if (push(c, it[k].path, it[k].artist, it[k].title, it[k].secs) != 0) continue;
        int at = pos[k] < 0 ? 0 : pos[k] > c->n - 1 ? c->n - 1 : pos[k];
        CrateItem t = c->it[c->n - 1]; uint64_t th = c->h[c->n - 1];
        memmove(&c->it[at + 1], &c->it[at], sizeof(CrateItem) * (c->n - 1 - at));
        memmove(&c->h[at + 1], &c->h[at], sizeof(uint64_t) * (c->n - 1 - at));
        c->it[at] = t; c->h[at] = th;
        added++;
        idx_rebuild(c);                               /* positions moved */
    }
    if (added) save(i);
    return added;
}

int crate_remove(int i, const char *const *paths, int n, CrateItem **out, int **pos) {
    if (out) *out = NULL;
    if (pos) *pos = NULL;
    if (i < 0 || i >= g_nc || n <= 0) return 0;
    Crate *c = &g_c[i];
    CrateItem *o = malloc(sizeof(CrateItem) * n);
    int *ps = malloc(sizeof(int) * n);
    if (!o || !ps) { free(o); free(ps); return 0; }
    unsigned char *gone = calloc(c->n ? c->n : 1, 1);
    if (!gone) { free(o); free(ps); return 0; }
    for (int j = 0; j < n; j++) {                     /* through the index: no n x m path compares */
        char p[1024]; str_copy(p, sizeof p, paths[j]); path_norm(p);
        int k = idx_find(c, p, phash(p));
        if (k >= 0) gone[k] = 1;
    }
    int w = 0, removed = 0;
    for (int k = 0; k < c->n; k++) {
        if (gone[k] && removed < n) { o[removed] = c->it[k]; ps[removed] = k; removed++; continue; }
        c->it[w] = c->it[k]; c->h[w] = c->h[k]; w++;
    }
    c->n = w;
    free(gone);
    if (removed) idx_rebuild(c);
    if (removed) save(i);
    if (out) *out = o; else crate_items_free(o, removed);
    if (pos) *pos = ps; else free(ps);
    return removed;
}

void crate_items_free(CrateItem *it, int n) {
    if (!it) return;
    for (int i = 0; i < n; i++) { free(it[i].path); free(it[i].artist); free(it[i].title); }
    free(it);
}
