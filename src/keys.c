/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* Musical keys: one canonical number, the notations, the keys imported from
 * Mixxx, and the deck key controls (shift, reset, KEY SYNC).
 *
 * A key is Mixxx's ChromaticKey number everywhere in the app (tags, the
 * Mixxx import, the detection in analysis.c, the cache):
 *   1-12  C Db D Eb E F F# G Ab A Bb B major
 *   13-24 Cm C#m Dm D#m Em Fm F#m Gm G#m Am Bbm Bm      0 = unknown
 * Shown as Camelot ("8A"), musical ("Am") or Open Key ("1m") after
 * Settings > Key notation; sorted on the Camelot wheel whatever is shown.
 *
 * A track's key: its own tag when that reads as a key, else the key Mixxx
 * detected (<data>/keys_imported.tsv, written by tools/import_mixxx_keys.py,
 * loaded once at start, read-only afterwards so any thread may look up),
 * else the app's own detection (kept in the analysis cache). */
#include "od2.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *KEYN_NAMES[NKEYNOTES] = { "CAMELOT (8A)", "MUSICAL (Am)", "OPEN KEY (1m)" };

static int pc_of(int id) { return (id - 1) % 12; }       /* pitch class of the tonic, C = 0 */
static int minor_of(int id) { return id > 12; }
static int make_key(int pc, int minor) { return ((pc % 12) + 12) % 12 + 1 + (minor ? 12 : 0); }

int key_camelot(int id) {
    if (id < 1 || id > 24) return 0;
    return (pc_of(id) * 7 + (minor_of(id) ? 4 : 7)) % 12 + 1;     /* C major 8B, A minor 8A */
}
int key_rank(int id) {
    if (id < 1 || id > 24) return -1;
    return (key_camelot(id) - 1) * 2 + !minor_of(id);
}
int key_transpose(int id, int semis) {
    if (id < 1 || id > 24) return 0;
    return make_key(pc_of(id) + (semis % 12 + 12) % 12, minor_of(id));
}
int key_compatible(int a, int b) {
    return a >= 1 && a <= 24 && b >= 1 && b <= 24 && key_camelot(a) == key_camelot(b);
}
/* Camelot number + A/B -> id */
static int from_camelot(int n, int minor) {
    for (int id = 1; id <= 24; id++) if (key_camelot(id) == n && minor_of(id) == minor) return id;
    return 0;
}

/* "8A" / "08a" (Camelot), "1m" / "1d" (Open Key), "Am" "A minor" "Amin" "F#m" "Gbm" "Db" "C maj"
 * "E♭" ... -> 1-24; anything else 0 */
int key_parse(const char *k) {
    if (!k) return 0;
    while (*k == ' ' || *k == '\t') k++;
    if (!*k) return 0;
    if (k[0] >= '0' && k[0] <= '9') {
        int n = 0, i = 0;
        while (k[i] >= '0' && k[i] <= '9' && i < 2) n = n * 10 + k[i++] - '0';
        if (!k[i]) return 0;                             /* "8" / "10": no letter (and no read past the end) */
        int c = k[i] | 32;
        const char *r = k + i + 1; while (*r == ' ') r++;
        if (n < 1 || n > 12 || *r) return 0;
        if (c == 'a' || c == 'b') return from_camelot(n, c == 'a');
        if (c == 'm' || c == 'd') return from_camelot((n + 6) % 12 + 1, c == 'm');   /* Open Key 1 = Camelot 8 */
        return 0;
    }
    static const int PC[7] = { 9, 11, 0, 2, 4, 5, 7 };   /* A B C D E F G */
    int l = k[0] & ~32;
    if (l < 'A' || l > 'G') return 0;
    int pc = PC[l - 'A'], i = 1;
    for (;;) {                                           /* accidentals: # b, the sharp / flat signs */
        if (k[i] == '#') { pc++; i++; }
        else if (k[i] == 'b' && (k[i + 1] == 0 || k[i + 1] == ' ' || k[i + 1] == 'm' || k[i + 1] == 'M' || k[i + 1] == 'b' || k[i + 1] == '#')) { pc--; i++; }
        else if ((unsigned char)k[i] == 0xE2 && (unsigned char)k[i + 1] == 0x99 && ((unsigned char)k[i + 2] == 0xAF || (unsigned char)k[i + 2] == 0xAD)) {
            pc += (unsigned char)k[i + 2] == 0xAF ? 1 : -1; i += 3;
        } else break;
    }
    while (k[i] == ' ' || k[i] == '-' || k[i] == '_') i++;
    const char *r = k + i;
    int minor;
    if (!*r || !strcmp(r, "M") || !strncasecmp(r, "maj", 3)) minor = 0;          /* "C", "CM", "C major" */
    else if (!strcmp(r, "m") || !strncasecmp(r, "min", 3) || !strcasecmp(r, "moll")) minor = 1;
    else if (!strcasecmp(r, "dur")) minor = 0;
    else return 0;
    if (!strncasecmp(r, "maj", 3) && r[3] && strcasecmp(r, "major")) return 0;   /* "maj7": not a key */
    if (!strncasecmp(r, "min", 3) && r[3] && strcasecmp(r, "minor")) return 0;
    return make_key(pc, minor);
}

void key_text_in(int id, int notation, char *b, size_t n) {
    static const char *MAJ[12] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    static const char *MIN[12] = { "Cm", "C#m", "Dm", "D#m", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm" };
    if (id < 1 || id > 24) { if (n) b[0] = 0; return; }
    int cam = key_camelot(id), mi = minor_of(id);
    switch (notation) {
    case KEYN_MUSICAL: snprintf(b, n, "%s", mi ? MIN[pc_of(id)] : MAJ[pc_of(id)]); break;
    case KEYN_OPENKEY: snprintf(b, n, "%d%c", (cam + 4) % 12 + 1, mi ? 'm' : 'd'); break;
    default:           snprintf(b, n, "%d%c", cam, mi ? 'A' : 'B'); break;
    }
}
const char *key_text(int id) {
    static char buf[8][8]; static int at;
    char *b = buf[at++ & 7];
    key_text_in(id, g_set.key_notation, b, 8);
    return b;
}

/* ---- keys imported from Mixxx ------------------------------------------------------ */
typedef struct { uint64_t h; char *path; int key; } KEnt;
static KEnt *g_kt; static int g_kcap, g_kn;

static uint64_t kpath_hash(const char *p) {             /* like library.c: separators and (Windows) case folded */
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

void keys_import_load(const char *data_dir) {
    char fn[1200]; snprintf(fn, sizeof fn, "%s/keys_imported.tsv", data_dir);
    FILE *f = fopen(fn, "rb");
    if (!f) return;
    double t0 = now_seconds();
    char line[2048]; int bad = 0, n = 0;
    KEnt *tab = NULL; int cap = 0;
    char **paths = NULL; int *keys = NULL; int pcap = 0;
    while (fgets(line, sizeof line, f)) {
        size_t ll = strlen(line);
        if (ll == sizeof line - 1 && line[ll - 1] != '\n') {   /* over-long line: drop the rest of it, like crates.c */
            int ch; while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            bad++; continue;
        }
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        char *tab_c = strrchr(line, '\t');
        if (!tab_c) { bad++; continue; }
        *tab_c = 0;
        char *end; long k = strtol(tab_c + 1, &end, 10);
        while (*end == ' ' || *end == '\t') end++;
        if (end == tab_c + 1 || *end || k < 1 || k > 24 || !line[0]) { bad++; continue; }
        if (n == pcap) {
            pcap = pcap ? pcap * 2 : 1024;
            char **np = realloc(paths, sizeof *np * pcap); int *nk = realloc(keys, sizeof *nk * pcap);
            if (np) paths = np; if (nk) keys = nk;
            if (!np || !nk) break;
        }
        paths[n] = strdup(line); keys[n] = (int)k;
        if (paths[n]) n++;
    }
    fclose(f);
    cap = 64; while (cap < n * 2 + 16) cap *= 2;
    tab = calloc(cap, sizeof *tab);
    if (!tab) { for (int i = 0; i < n; i++) free(paths[i]); free(paths); free(keys); return; }
    int stored = 0;
    for (int i = 0; i < n; i++) {
        uint64_t h = kpath_hash(paths[i]);
        int s = (int)(h & (uint64_t)(cap - 1));
        for (;; s = (s + 1) & (cap - 1)) {
            if (!tab[s].path) { tab[s].h = h; tab[s].path = paths[i]; tab[s].key = keys[i]; stored++; break; }
            if (tab[s].h == h && path_same(tab[s].path, paths[i])) { free(paths[i]); break; }   /* a repeat: the first wins */
        }
    }
    free(paths); free(keys);
    g_kt = tab; g_kcap = cap; g_kn = stored;
    od2_log("keys: %d keys imported from %s (%d bad lines, %.0f ms)", stored, fn, bad, (now_seconds() - t0) * 1000);
}

int keys_import_get(const char *path) {
    if (!g_kt || !path || !*path) return 0;
    uint64_t h = kpath_hash(path);
    for (int s = (int)(h & (uint64_t)(g_kcap - 1));; s = (s + 1) & (g_kcap - 1)) {
        if (!g_kt[s].path) return 0;
        if (g_kt[s].h == h && path_same(g_kt[s].path, path)) return g_kt[s].key;
    }
}
int keys_import_count(void) { return g_kn; }

int key_resolve(const char *tag, const char *path, int detected, int *src) {
    int k = key_parse(tag), s = KEYSRC_TAG;
    if (!k) { k = keys_import_get(path); s = KEYSRC_MIXXX; }
    if (!k) { k = detected >= 1 && detected <= 24 ? detected : 0; s = KEYSRC_DETECTED; }
    if (src) *src = k ? s : KEYSRC_NONE;
    return k;
}

/* ---- decks ------------------------------------------------------------------------- */
int deck_key(const Deck *d) {
    return d->track ? atomic_load(&((Track *)d->track)->key_id) : 0;
}
double deck_key_semis(const Deck *d) {
    double s = d->key_shift;
    double r = 1.0 + d->tempo;
    if (!d->keylock && r >= 0.01) s += 12.0 * log2(r);  /* vinyl: the tempo moves the pitch too (not at a standstill: log2(0)) */
    return s;
}
int deck_key_effective(const Deck *d) {
    int k = deck_key(d);
    return k ? key_transpose(k, (int)lround(deck_key_semis(d))) : 0;
}

static void shift_set(Deck *d, int s) {
    if (s > 12) s = 12; if (s < -12) s = -12;
    engine_lock(); d->key_shift = s; engine_unlock();
}
void deck_key_shift(Deck *d, int delta) {
    shift_set(d, d->key_shift + delta);
    int e = deck_key_effective(d);
    ui_toast("DECK %c  KEY %+d%s%s", 'A' + d->id, d->key_shift, e ? "  " : "", e ? key_text(e) : "");
}
void deck_key_reset(Deck *d) {
    shift_set(d, 0);
    int e = deck_key_effective(d);
    ui_toast("DECK %c  KEY RESET%s%s", 'A' + d->id, e ? "  " : "", e ? key_text(e) : "");
}

/* RESET SYNC: back to the track's own BPM and key in one press. The same
 * writes as SYNC off + TEMPO 0 (sync 0, pll 1, tempo 0) and KEY RESET (shift
 * 0), in one engine_lock so the audio thread sees them in the same block; the
 * de-click and the ks_path latch are the audio thread's, as for KEY RESET.
 * A mapped MIDI tempo fader then needs pickup before it moves the tempo
 * again (tempo_fader() in mapping.c), so it does not jump. On a stopped deck
 * that follows the playing one SYNC and the tempo stay (deck_sync_held). */
void deck_sync_reset(Deck *d) {
    /* A playing deck synced to this one is unsynced first, so it keeps its current
     * tempo instead of jumping along with the reset. A stopped one that follows this
     * playing deck (held) stays synced and follows the reset tempo. */
    Deck *o = &g_eng.deck[!d->id];
    engine_lock();
    int held = deck_sync_held(d);                     /* (settles who follows whom, before o->sync is read) */
    int follows = deck_sync_held(o), freed = o->sync && !follows;
    if (freed) { o->sync = 0; o->pll = 1; }
    if (!held) { d->sync = 0; d->pll = 1; d->tempo = 0; }
    d->key_shift = 0;
    engine_unlock();
    double bpm = deck_has_grid(d) ? d->track->bpm : 0;
    int k = deck_key(d);
    if (held) { ui_toast("DECK %c: KEY RESET%s%s, follows deck %c", 'A' + d->id, k ? " -- " : "", k ? key_text(k) : "", 'A' + !d->id); return; }
    char b[48] = "";
    if (bpm > 0) snprintf(b, sizeof b, "%.2f BPM", bpm);
    if (k) snprintf(b + strlen(b), sizeof b - strlen(b), "%s%s", b[0] ? ", " : "", key_text(k));
    ui_toast("DECK %c: RESET%s%s%s", 'A' + d->id, b[0] ? " -- " : "", b,
             freed ? (d->id ? " (deck A unsynced, keeps its tempo)" : " (deck B unsynced, keeps its tempo)")
             : follows ? (d->id ? " (deck A follows)" : " (deck B follows)") : "");
}

/* Shift d so its effective key is the other deck's, or that key's relative
 * major / minor (same Camelot number): the smallest shift within +-6 wins;
 * at the same size the same key beats the relative one, then down beats up. */
int deck_key_sync(Deck *d) {
    const Deck *o = &g_eng.deck[!d->id];
    int kd = deck_key(d), ko = deck_key_effective(o);
    if (!kd || !ko) {
        ui_toast("KEY SYNC: no key for deck %c", !kd ? 'A' + d->id : 'A' + o->id);
        return -99;
    }
    int tsemi = (int)lround(deck_key_semis(d) - d->key_shift);   /* what the tempo adds (keylock off) */
    int base = key_transpose(kd, tsemi);
    int best = 99, best_score = 1 << 30;
    for (int s = -6; s <= 6; s++) {
        int k = key_transpose(base, s);
        int exact = k == ko, rel = !exact && key_compatible(k, ko);
        if (!exact && !rel) continue;
        int score = abs(s) * 4 + (rel ? 2 : 0) + (s > 0 ? 1 : 0);
        if (score < best_score) { best_score = score; best = s; }
    }
    if (best == 99) { ui_toast("KEY SYNC: deck %c cannot reach %s", 'A' + d->id, key_text(ko)); return -99; }
    shift_set(d, best);
    ui_toast("DECK %c  KEY SYNC %+d  %s", 'A' + d->id, best, key_text(deck_key_effective(d)));
    return best;
}

/* KEY SYNC's light: on while the two decks are in key (same key or relative),
 * shifted or not, so it also says "already in key" before anything is pressed */
int deck_key_matched(const Deck *d) {
    int a = deck_key_effective(d), b = deck_key_effective(&g_eng.deck[!d->id]);
    return key_compatible(a, b);
}
