/* Red Wave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* Now-playing feed for stream overlays (UI thread only).
 *
 * nowplaying_poll() runs once per frame. It watches both decks and writes
 * <data>/nowplaying.json (temp file + replace) when something that matters
 * changes, at most about once a second. A deck is audible when it plays,
 * its fader is >= 0.1 and the crossfader lets it through; the louder of the
 * audible decks is the candidate, and it goes ON AIR once its track has been
 * audible without a break for NP_ON_AIR_SECONDS. Each track that goes on air
 * is appended once to <data>/history.jsonl.
 */
#define _GNU_SOURCE
#include "od2.h"
#include "plat.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define NP_ON_AIR_SECONDS 15.0     /* continuously audible before a track counts as on air */
#define NP_MIN_VOLUME     0.1f     /* channel fader */
#define NP_MIN_XFADE      0.05f    /* crossfader gain for the deck */
#define NP_MIN_TRIM       0.05f    /* TRIM gain (-26 dB): below this the deck counts as silent */
#define NP_MIN_INTERVAL   1.0      /* seconds between writes */
#define NP_GRACE_SECONDS  4.0      /* the on-air deck stays on air this long after going quiet (cue tap, pause) */
#define NP_HEARTBEAT      30.0     /* rewrite at least this often, so readers can tell the app is alive */
#define NP_SWITCH_RATIO   1.41f    /* to take over, the other deck's loudness (vol^2 x xfade gain) must be this much higher (~1.5 dB) */
#define NP_SWITCH_SECONDS 3.0      /* ... for this long without a break */

static char g_json[1100], g_hist[1100];
static struct {
    int    load_seq, playing, audible, decoded;
    double bpm, audible_since;     /* -1: not audible */
    double quiet_since;            /* when it last stopped being audible */
    float  volume;
    int    logged_seq;             /* load already in history.jsonl, -1 none */
} g_np[2];
static int    g_on_air = -1, g_dirty = 1, g_write_failed;
static double g_last_write = -1e9, g_switch_since = -1;   /* other deck clearly louder since, -1 not */

/* tracks that went on air this session (path hashes), for the helper window's marker */
#define NP_PLAYED_MAX 4096
static uint64_t g_played[NP_PLAYED_MAX];
static int      g_nplayed;
/* FNV-1a 64 of the path as path_same() sees it ('\' = '/', case-insensitive on
 * Windows): a track played from a crate is marked in its folder too */
static uint64_t path_hash(const char *s) {
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '\\') c = '/';
#if defined(_WIN32)
        if (c >= 'A' && c <= 'Z') c += 32;
#endif
        h ^= c; h *= 1099511628211ull;
    }
    return h;
}
int nowplaying_was_played(const char *path) {
    uint64_t h = path_hash(path);
    for (int i = 0; i < g_nplayed; i++) if (g_played[i] == h) return 1;
    return 0;
}
int nowplaying_played_count(void) { return g_nplayed; }

/* length of the valid UTF-8 sequence at p (1..4), 0 if invalid or cut short */
static int utf8_len(const unsigned char *p) {
    unsigned c = p[0], cp; int n;
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) { n = 2; cp = c & 0x1F; }
    else if (c >= 0xE0 && c <= 0xEF) { n = 3; cp = c & 0x0F; }
    else if (c >= 0xF0 && c <= 0xF4) { n = 4; cp = c & 0x07; }
    else return 0;
    for (int i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) return 0;          /* also stops at the terminating 0 */
        cp = (cp << 6) | (p[i] & 0x3F);
    }
    if ((n == 3 && cp < 0x800) || (n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    return n;
}

/* JSON string or null; valid UTF-8 passes through, invalid bytes (ANSI names, a
 * sequence cut by a fixed-size buffer) become U+FFFD, control characters are escaped */
static void jstr(FILE *f, const char *s) {
    if (!s) { fputs("null", f); return; }
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned c = *p;
        if (c >= 0x80) {
            int n = utf8_len(p);
            if (!n) fputs("\\ufffd", f);
            else { fwrite(p, 1, (size_t)n, f); p += n - 1; }
            continue;
        }
        if (c == '"' || c == '\\') { fputc('\\', f); fputc((int)c, f); }
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\r') fputs("\\r", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c == '\b') fputs("\\b", f);
        else if (c == '\f') fputs("\\f", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc((int)c, f);
    }
    fputc('"', f);
}

/* a JSON number: never inf / nan */
static double jnum(double v) { return isfinite(v) ? v : 0; }

static float xf_gain(int k) {
    float a, b; xfade_gains(g_eng.xcurve, g_eng.xf_s, &a, &b);
    return k ? b : a;
}

/* 1 on success; a failure streak is logged once */
static int write_json(int quitting) {
    char tmp[1200]; snprintf(tmp, sizeof tmp, "%s.tmp", g_json);
    FILE *f = fopen(tmp, "w");
    int ok = 0;
    if (!f) goto done;
    fputs("{\"version\":1,\"on_air\":", f);
    if (g_on_air >= 0 && !quitting) fprintf(f, "\"%c\"", 'A' + g_on_air); else fputs("null", f);
    fputs(",\"decks\":[", f);
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        const Track *t = d->track;
        fprintf(f, "%s{\"deck\":\"%c\",\"artist\":", k ? "," : "", 'A' + k);
        jstr(f, t ? t->artist : NULL);
        fputs(",\"title\":", f); jstr(f, t ? t->title : NULL);
        fputs(",\"path\":", f);  jstr(f, t ? t->path : NULL);
        fprintf(f, ",\"bpm\":%.2f,\"duration\":%.1f,\"position\":%.1f,\"playing\":%s,\"volume\":%.2f,\"audible\":%s}",
                jnum(deck_bpm(d)), jnum(deck_length(d)), jnum(deck_seconds(d)),
                d->playing && !quitting ? "true" : "false", jnum(d->volume),
                g_np[k].audible && !quitting ? "true" : "false");
    }
    fprintf(f, "],\"updated\":%lld}\n", (long long)time(NULL));
    if (fclose(f) == 0) ok = plat_replace_file(tmp, g_json) == 0;   /* fails on Windows while a reader holds it */
    else remove(tmp);
done:
    if (!ok && !g_write_failed) od2_log("nowplaying: cannot write %s (retrying)", g_json);
    else if (ok && g_write_failed) od2_log("nowplaying: %s written again", g_json);
    g_write_failed = !ok;
    return ok;
}

static void log_history(int k) {
    const Deck *d = &g_eng.deck[k];
    FILE *f = fopen(g_hist, "a");
    if (!f) { od2_log("nowplaying: cannot append %s", g_hist); return; }
    fprintf(f, "{\"time\":%lld,\"deck\":\"%c\",\"artist\":", (long long)time(NULL), 'A' + k);
    jstr(f, d->track->artist);
    fputs(",\"title\":", f); jstr(f, d->track->title);
    fprintf(f, ",\"duration\":%.1f,\"bpm\":%.2f}\n", jnum(deck_length(d)), jnum(deck_bpm(d)));
    fclose(f);
}

void nowplaying_init(const char *data_dir) {
    snprintf(g_json, sizeof g_json, "%s/nowplaying.json", data_dir);
    snprintf(g_hist, sizeof g_hist, "%s/history.jsonl", data_dir);
    for (int k = 0; k < 2; k++) { g_np[k].load_seq = -1; g_np[k].logged_seq = -1; g_np[k].audible_since = -1; }
    g_dirty = 1;
}

/* now: monotonic seconds (test mode passes its own clock) */
void nowplaying_poll(double now) {
    if (!g_json[0]) return;
    float loud[2];
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        float xg = xf_gain(k), tg = trim_gain(d->trim);
        int aud = d->playing && deck_ready(d) && d->volume >= NP_MIN_VOLUME && xg > NP_MIN_XFADE && tg >= NP_MIN_TRIM;
        int dec = d->track && atomic_load(&d->track->decode_state) != 0;
        double bpm = deck_bpm(d);
        loud[k] = aud ? d->volume * d->volume * xg * tg : -1;
        if (d->load_seq != g_np[k].load_seq) {           /* new track: its audible time starts over */
            g_np[k].load_seq = d->load_seq; g_np[k].audible_since = -1; g_dirty = 1;
        }
        if (aud && g_np[k].audible_since < 0) g_np[k].audible_since = now;
        if (!aud && g_np[k].audible) g_np[k].quiet_since = now;
        if (!aud) g_np[k].audible_since = -1;
        if (aud != g_np[k].audible || d->playing != g_np[k].playing || dec != g_np[k].decoded ||
            fabs(bpm - g_np[k].bpm) > 0.1 || fabsf(d->volume - g_np[k].volume) >= 0.05f) g_dirty = 1;
        g_np[k].audible = aud; g_np[k].playing = d->playing; g_np[k].decoded = dec;
        if (fabs(bpm - g_np[k].bpm) > 0.1) g_np[k].bpm = bpm;
        if (fabsf(d->volume - g_np[k].volume) >= 0.05f) g_np[k].volume = d->volume;
    }
    /* a deck may go on air once audible long enough, or at once if this load was on air before */
    int ok[2];
    for (int k = 0; k < 2; k++)
        ok[k] = loud[k] >= 0 && (now - g_np[k].audible_since >= NP_ON_AIR_SECONDS ||
                                 g_np[k].logged_seq == g_eng.deck[k].load_seq);
    int air = -1, cur = g_on_air;
    if (cur >= 0 && (g_np[cur].audible ||               /* held: audible, or in a short break */
        (g_np[cur].logged_seq == g_eng.deck[cur].load_seq && now - g_np[cur].quiet_since < NP_GRACE_SECONDS))) {
        /* hysteresis: the other deck must be clearly louder for a while to take over */
        int o = !cur;
        float lc = loud[cur] > 0 ? loud[cur] : 0;
        if (ok[o] && loud[o] > lc * NP_SWITCH_RATIO) { if (g_switch_since < 0) g_switch_since = now; }
        else g_switch_since = -1;
        air = g_switch_since >= 0 && now - g_switch_since >= NP_SWITCH_SECONDS ? o : cur;
    } else {                                            /* nothing held: the louder deck, ties to A */
        int c = loud[0] < 0 && loud[1] < 0 ? -1 : loud[1] > loud[0] ? 1 : 0;
        air = c >= 0 && ok[c] ? c : -1;
    }
    if (air != g_on_air) {
        g_on_air = air; g_dirty = 1; g_switch_since = -1;
        if (air >= 0) {
            const Deck *d = &g_eng.deck[air];
            od2_log("nowplaying: on air %c -- %s - %s (%.2f BPM)", 'A' + air, d->track->artist, d->track->title, deck_bpm(d));
            if (g_np[air].logged_seq != d->load_seq) { g_np[air].logged_seq = d->load_seq; log_history(air); }
            if (!nowplaying_was_played(d->track->path) && g_nplayed < NP_PLAYED_MAX) g_played[g_nplayed++] = path_hash(d->track->path);
        } else od2_log("nowplaying: nothing on air");
    }
    if (now - g_last_write >= NP_HEARTBEAT) g_dirty = 1;   /* fresh position / updated */
    if (g_dirty && now - g_last_write >= NP_MIN_INTERVAL) {
        if (write_json(0)) g_dirty = 0;                 /* else retry in a second */
        g_last_write = now;
    }
}

/* on quit: nothing is on air or playing any more */
void nowplaying_close(void) {
    if (g_json[0]) write_json(1);
}
