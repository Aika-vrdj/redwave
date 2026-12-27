/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* Grid editor: fixes one track's beat grid by hand.
 *
 * The grid is two numbers: BPM and first_beat (seconds, a bar line). Beats
 * fall every 60/BPM s from there and every 4th beat starts a bar. Fixing a
 * grid is therefore:
 *   - offset wrong (lines miss the kicks)  -> snap a beat to a hit, or nudge
 *   - bar count wrong (1 lands on a 3)     -> "beat 1 here"
 *   - drift along the track                -> BPM, pivoting on the anchor
 * Edits apply live (to any deck holding the same track) and are saved as a
 * small override file next to the analysis cache, a moment after the last
 * change and again when the editor closes.
 */
#include "od2.h"
#include "plat.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_ed_seq;                                 /* TAP BPM: bumped by each editor open / close */
static void tref_clear(int k);                       /* TAP BPM: forget the refused taps of deck k (2: editor) */

Editor g_ed;
static char g_cache_dir[1024];

static int has_grid(void) {
    return g_ed.t && atomic_load(&g_ed.t->analysed) == 1 && g_ed.t->bpm > 0;
}

/* first_beat is kept inside the first bar so bar numbers start at 1 */
static double norm_fb(double fb, double bpm) {
    double bar = 4 * 60.0 / bpm;
    fb = fmod(fb, bar);
    if (fb < 0) fb += bar;
    return fb;
}

/* set a track's grid live: the track, any deck or editor holding the same
 * file (other Track objects), and the browser's GRID mark */
static void grid_set(Track *t, double bpm, double fb, int user) {
    if (bpm < 40) bpm = 40; if (bpm > 300) bpm = 300;
    fb = norm_fb(fb, bpm);
    engine_lock();
    t->bpm = bpm; t->first_beat = fb;
    atomic_store(&t->analysed, 1);
    Track *other[3] = { g_eng.deck[0].track, g_eng.deck[1].track, g_ed.t };
    for (int k = 0; k < 3; k++) {                    /* same file elsewhere, other object */
        Track *dt = other[k];
        if (dt && dt != t && !strcmp(dt->path, t->path)) { dt->bpm = bpm; dt->first_beat = fb; atomic_store(&dt->analysed, 1); }
    }
    for (int k = 0; k < 2; k++) {                    /* a roll waiting for its grid line: the beats are numbered anew, that is no line */
        Deck *d = &g_eng.deck[k];
        if (d->track && !strcmp(d->track->path, t->path)) d->fx[0].r_slot = d->fx[1].r_slot = d->bfx.r_slot = -1e18;
    }
    engine_unlock();
    library_set_grid(t->path, bpm, user);
}

static void apply(double bpm, double fb, int user) {
    grid_set(g_ed.t, bpm, fb, user);
    g_ed.user_grid = user;
    if (user) { g_ed.dirty = 1; g_ed.dirty_at = now_seconds(); }
}

static void save_now(void) {
    if (!g_ed.t || !g_ed.dirty) return;
    if (g_ed.user_grid && has_grid()) {
        grid_override_save(g_cache_dir, g_ed.t->path, g_ed.t->bpm, g_ed.t->first_beat);
        od2_log("grid: saved %s  %.3f BPM  first beat %.4f s", g_ed.t->title, g_ed.t->bpm, g_ed.t->first_beat);
    }
    g_ed.dirty = 0;
}

void editor_open(const char *path, const char *cache_dir) {
    if (g_ed.open) editor_close();
    snprintf(g_cache_dir, sizeof g_cache_dir, "%s", cache_dir);
    Track *t = NULL;
    for (int k = 0; k < 2; k++)                      /* already on a deck: share it */
        if (g_eng.deck[k].track && !strcmp(g_eng.deck[k].track->path, path)) { t = g_eng.deck[k].track; track_retain(t); break; }
    if (!t) t = track_load(path, g_eng.rate, cache_dir);
    memset(&g_ed, 0, sizeof g_ed);
    g_ed.t = t; g_ed.open = 1; g_ed.zoom = 4.f; g_ed.anchor = -1;
    g_ed_seq++; tref_clear(2);
    engine_lock();
    g_eng.ed_track = t; g_eng.ed_pos = 0; g_eng.ed_playing = 0; g_eng.ed_metro = 1; g_eng.ed_last_beat = -1000000;
    engine_unlock();
    atomic_fetch_add(&g_eng.ed_jumps, 1);
    editor_poll();
}

void editor_close(void) {
    if (!g_ed.open) return;
    save_now();
    engine_lock();
    g_eng.ed_track = NULL; g_eng.ed_playing = 0;
    engine_unlock();
    track_release(g_ed.t);
    g_ed.t = NULL; g_ed.open = 0;
    g_ed_seq++; tref_clear(2);
}

void editor_poll(void) {
    Track *t = g_ed.t;
    if (!t) return;
    int an = atomic_load(&t->analysed);
    if (an != 0 && !g_ed.have_orig) {
        g_ed.orig_bpm = t->bpm; g_ed.orig_fb = t->first_beat; g_ed.have_orig = 1;
        double b, o;
        g_ed.orig_user = g_ed.user_grid = grid_override_load(g_cache_dir, t->path, &b, &o);
    }
    if (an != 0 && !g_ed.parked && !g_eng.ed_playing) {
        double cue = an == 1 ? t->default_cue : t->audio_start;
        engine_lock(); g_eng.ed_pos = cue * t->rate; engine_unlock();
        atomic_fetch_add(&g_eng.ed_jumps, 1);
        g_ed.parked = 1;
    }
    if (g_ed.dirty && now_seconds() - g_ed.dirty_at > 1.5) save_now();
}

double editor_pos(void) {
    if (!g_ed.t) return 0;
    return editor_display_pos(now_seconds()) / g_ed.t->rate;
}

void editor_seek(double s) {
    Track *t = g_ed.t; if (!t) return;
    double len = (double)atomic_load(&t->frames_ready) / t->rate;
    if (s < 0) s = 0; if (len > 0 && s > len - 0.01) s = len - 0.01;
    g_eng.ed_pos = s * t->rate;
    atomic_fetch_add(&g_eng.ed_jumps, 1);
}

void editor_seek_beats(int n) {
    double p = editor_pos();
    if (!has_grid()) { editor_seek(p + n * 0.5); return; }
    double per = 60.0 / g_ed.t->bpm, fb = g_ed.t->first_beat;
    double k = round((p - fb) / per);
    editor_seek(fb + (k + n) * per);
}

void editor_toggle_play(void) {
    if (!g_ed.t) return;
    engine_lock();
    g_eng.ed_playing = !g_eng.ed_playing;
    g_eng.ed_last_beat = -1000000;
    engine_unlock();
    atomic_fetch_add(&g_eng.ed_jumps, 1);
}

int editor_bar_beat(double s, int *bar, int *beat) {
    if (!has_grid()) return 0;
    double per = 60.0 / g_ed.t->bpm;
    long k = (long)floor((s - g_ed.t->first_beat) / per + 1e-6);
    if (k < 0) return 0;
    *bar = (int)(k / 4) + 1; *beat = (int)(k % 4) + 1;
    return 1;
}

/* ---- edits ------------------------------------------------------------------ */

void editor_shift_ms(double ms) {
    if (!has_grid()) return;
    if (g_ed.anchor >= 0) g_ed.anchor += ms / 1000.0;
    apply(g_ed.t->bpm, g_ed.t->first_beat + ms / 1000.0, 1);
}

/* BPM changes keep the anchor beat (or the beat nearest the playhead) still */
void editor_bpm_set(double bpm) {
    Track *t = g_ed.t;
    if (!t) return;
    if (!has_grid()) {                               /* no analysis: start a grid here */
        apply(bpm, editor_pos(), 1);
        g_ed.anchor = t->first_beat;
        return;
    }
    if (bpm < 40) bpm = 40; if (bpm > 300) bpm = 300;
    double per0 = 60.0 / t->bpm, per1 = 60.0 / bpm, fb = t->first_beat;
    double a = g_ed.anchor >= 0 ? g_ed.anchor : editor_pos();
    double k = round((a - fb) / per0), beat = fb + k * per0;
    if (g_ed.anchor < 0) g_ed.anchor = beat;
    apply(bpm, beat - k * per1, 1);
}

void editor_round_bpm(void) {
    if (!has_grid()) return;
    double b = round(g_ed.t->bpm);
    if (fabs(b - g_ed.t->bpm) < 1e-9) return;
    editor_bpm_set(b);
}

/* the grid line nearest the playhead becomes beat 1 of a bar */
void editor_set_downbeat(void) {
    if (!has_grid()) return;
    double per = 60.0 / g_ed.t->bpm, fb = g_ed.t->first_beat, p = editor_pos();
    double b = fb + round((p - fb) / per) * per;
    g_ed.anchor = b;
    apply(g_ed.t->bpm, b, 1);
}

/* ---- finding the beat -------------------------------------------------------
 * Same rule as the analysis (analysis.c), so a snapped grid and an automatic
 * grid agree: full-band energy in 1 ms windows on the track's own ms grid,
 * the attack is the steepest 3 ms rise in log energy within +/-40 ms, and it
 * counts only if it is louder than -40 dB and jumps more than ~6 dB. One
 * beat can be fooled by a hat or a bass note; the median of 32 is not. */
static float fine_ln(const Track *tr, long i) {
    double len = tr->rate / FINE_RATE;
    int64_t a = (int64_t)(i * len), b = (int64_t)((i + 1) * len);
    if (a < 0 || b >= atomic_load(&((Track *)tr)->frames_ready) || b <= a) return logf(1e-6f);
    double s = 0;
    for (int64_t f = a; f < b; f++) { float x = 0.5f * (track_sample(tr, f, 0) + track_sample(tr, f, 1)); s += x * x; }
    return logf((float)(s / (double)(b - a)) + 1e-6f);
}

static int attack_near(const Track *tr, double t, double *at) {
    long c = (long)(t * FINE_RATE);
    float f[86];                                     /* windows c-42 .. c+43 */
    for (int j = 0; j < 86; j++) f[j] = fine_ln(tr, c - 42 + j);
    float bd = 0, peak = -99; int bi = -1;
    for (int i = 2; i <= 82; i++) {                  /* c-40 .. c+40 */
        float d = f[i + 1] - f[i - 2];
        if (d > bd) { bd = d; bi = i; }
        if (f[i] > peak) peak = f[i];
    }
    if (bi < 0 || peak <= -9.2f || bd <= 1.4f) return 0;
    *at = (c - 42 + bi) / FINE_RATE;
    return 1;
}

/* Stack the 32 beats around t (period per) and find the attack in the
 * average: one sharp jump where the kicks line up, nothing in a breakdown.
 * Returns the offset of that attack from t, 0 if there is no clear one. */
static int beat_offset(const Track *tr, double t, double per, double *off) {
    enum { D = 45, NB = 32 };
    double F[2 * D + 4]; memset(F, 0, sizeof F);
    double bias = 0; int n = 0;
    for (int j = -NB / 2; j < NB / 2; j++) {
        double b = t + j * per;
        if (b < 0.1) continue;
        long c = (long)floor(b * FINE_RATE);
        bias += c / FINE_RATE - b;
        for (int d = -D - 2; d <= D + 1; d++) F[d + D + 2] += fine_ln(tr, c + d);
        n++;
    }
    if (n < 12) return 0;
    for (int i = 0; i < 2 * D + 4; i++) F[i] /= n;
    bias /= n;
    double br = 0; int bd = 0;
    for (int d = -40; d <= 40; d++) {
        double r = F[d + 1 + D + 2] - F[d - 2 + D + 2];
        if (r > br) { br = r; bd = d; }
    }
    if (getenv("OD2_HITDBG")) od2_log("fold: %d beats, attack %+d ms, jump %.2f", n, bd, br);
    if (br < 1.2) return 0;                          /* no steady beat here (about +5 dB average jump) */
    *off = bd / FINE_RATE + bias;
    return 1;
}

/* Y: the beat nearest the playhead moves exactly onto the playhead.
 * BPM and bar count stay; predictable, and as precise as the zoom. */
void editor_beat_here(void) {
    Track *t = g_ed.t;
    if (!t) return;
    double p = editor_pos();
    if (!has_grid()) { apply(120, p, 1); g_ed.anchor = p; return; }
    double per = 60.0 / t->bpm, k = round((p - t->first_beat) / per);
    g_ed.anchor = p;
    apply(t->bpm, p - k * per, 1);
}

/* SELECT+Y: find the kicks around the playhead (32 beats stacked) and put
 * the beat on them; refuses when there is no steady kick to find. */
void editor_snap_to_hit(void) {
    Track *t = g_ed.t;
    if (!t) return;
    double p = editor_pos(), off = 0, at;
    double per = has_grid() ? 60.0 / t->bpm : 0.5;
    /* search around the grid's own beats: "the grid is close, pull it onto the kicks" */
    if (has_grid()) p = t->first_beat + round((p - t->first_beat) / per) * per;
    int ok = beat_offset(t, p, per, &off);
    (void)at;
    if (!ok) { ui_toast("No steady kick here -- use Y with the playhead on a kick"); return; }
    double h = p + off;
    if (!has_grid()) { apply(120, h, 1); g_ed.anchor = h; return; }
    double k = round((h - t->first_beat) / per);
    g_ed.anchor = h;
    apply(t->bpm, h - k * per, 1);
    if (!g_eng.ed_playing) editor_seek(h);
    ui_toast("BEAT SNAPPED TO THE KICKS");
}

/* ---- live decks: GRID SNAP (Mixxx "beats_translate_curpos") ---------------
 * The beat nearest the playhead moves onto it and becomes beat 1, the red
 * bar line (a DJ snaps on the "one"); the BPM stays. Saved at once as the
 * track's .grid file.
 * Playing: what is heard trails the rendered position by the device's
 * buffering, about GRID_SNAP_LATENCY_BLOCKS output blocks, so the snap lands
 * where the ear put the press, not where the engine has already got to. */
#define GRID_SNAP_LATENCY_BLOCKS 2
/* GRID UNDO: the grid before the last GRID SNAP or TAP BPM. tap: that change was a TAP BPM
 * (a second tap set keeps the grid from before the first); none: there was no grid before
 * (undo removes the .grid and goes back to the analysis' result, or to no grid); an: the
 * track's analysed state then */
static struct { int have; char path[1024]; double bpm, fb; int user, tap, none, an; } g_undo[2];

void deck_grid_snap(int k) {
    Deck *d = &g_eng.deck[k];
    Track *t = d->track;
    const char *dir = track_cache_dir();
    if (!t || !deck_has_grid(d)) { ui_toast("DECK %c: NO BEAT GRID YET", 'A' + k); return; }
    double p = deck_display_pos(k, now_seconds()) / t->rate;
    if (g_eng.dev && !g_eng.offline) p -= d->ui_speed * GRID_SNAP_LATENCY_BLOCKS * g_eng.block / g_eng.rate;
    double n = round((p - t->first_beat) * t->bpm / 60.0), b, o;
    int was = (int)(n - 4 * floor(n / 4)) + 1;       /* which beat of the old bars it was */
    g_undo[k].have = 1; snprintf(g_undo[k].path, sizeof g_undo[k].path, "%s", t->path);
    g_undo[k].bpm = t->bpm; g_undo[k].fb = t->first_beat;
    g_undo[k].user = grid_override_load(dir, t->path, &b, &o);
    g_undo[k].tap = g_undo[k].none = 0;
    tref_clear(k);
    grid_set(t, t->bpm, p, 1);                       /* (kept inside the first bar: whole bars back) */
    grid_override_save(dir, t->path, t->bpm, t->first_beat);
    od2_log("grid: deck %c snapped %s  %.3f BPM  first beat %.4f s (playhead %.4f s, old beat %d is now beat 1)", 'A' + k, t->title, t->bpm, t->first_beat, p, was);
    ui_toast("DECK %c: BEAT 1 HERE", 'A' + k);
}

/* SYNC off, the speed kept exactly: the phase lock's share goes into the tempo */
static void sync_off_keep_speed(Deck *d) {
    d->tempo = (1 + d->tempo) * d->pll - 1; d->pll = 1; d->sync = 0;
}

/* A BPM change must never change an audible deck's speed. The other deck, when it plays and
 * SYNC keeps it on this track's deck, is let go first and keeps its speed. A stopped one that
 * follows stays synced and follows the new BPM (nothing is heard). The deck holding the track:
 * playing alone, its speed is its tempo, which stays; as SYNC's playing follower it follows
 * the new BPM at once only while it is not heard in the main mix (deck_air_level, the on-air
 * rule: channel fader, crossfader, TRIM; a headphone preview is not heard); heard, it lets go
 * of SYNC and keeps its speed. Returns the other deck let go (0 A, 1 B) or -1; *self: the
 * deck holding the track that was let go, or -1. */
static int bpm_change_protect(const char *path, int *self) {
    int freed = -1, me = -1;
    engine_lock();
    for (int k = 0; k < 2; k++) {
        Deck *d = &g_eng.deck[k], *o = &g_eng.deck[!k];
        if (!d->track || strcmp(d->track->path, path)) continue;
        if (o->track && !strcmp(o->track->path, path)) continue;   /* the same song on both: both get the BPM */
        if (o->sync && !deck_sync_held(o)) { sync_off_keep_speed(o); freed = o->id; }
        else if (d->sync && !deck_sync_held(d) && d->playing && deck_air_level(k) > 0) { sync_off_keep_speed(d); me = k; }
    }
    engine_unlock();
    if (freed >= 0) od2_log("tap: deck %c let go of SYNC first (keeps its speed, tempo %+.2f%%)", 'A' + freed, g_eng.deck[freed].tempo * 100);
    if (me >= 0) od2_log("tap: deck %c is heard in the mix: SYNC off, it keeps its speed (tempo %+.2f%%)", 'A' + me, g_eng.deck[me].tempo * 100);
    if (self) *self = me;
    return freed;
}

static void protect_toast(char *b, size_t n, int freed, int self) {
    b[0] = 0;
    if (freed >= 0) snprintf(b, n, "  (deck %c unsynced, keeps its tempo)", 'A' + freed);
    else if (self >= 0) snprintf(b, n, "  (SYNC off, same speed -- press SYNC to line up again)");
}

void deck_grid_undo(int k) {
    Track *t = g_eng.deck[k].track;
    if (!t || !g_undo[k].have || strcmp(g_undo[k].path, t->path)) { ui_toast("DECK %c: NOTHING TO UNDO", 'A' + k); return; }
    double was = t->bpm;
    int self = -1, freed = g_undo[k].none || fabs(g_undo[k].bpm - t->bpm) > 1e-9 ? bpm_change_protect(t->path, &self) : -1;
    if (g_undo[k].none) {                            /* no grid before: the .grid goes, back to the analysis */
        AnalysisResult r; memset(&r, 0, sizeof r);
        grid_override_clear(track_cache_dir(), t->path);
        if (cache_load_info(track_cache_dir(), t->path, &r) == 0 && r.bpm > 0) grid_set(t, r.bpm, r.first_beat, 0);
        else {                                       /* not analysed yet (it comes when done), or no beat found */
            engine_lock();
            Track *all[3] = { g_eng.deck[0].track, g_eng.deck[1].track, g_ed.t };
            for (int i = 0; i < 3; i++)
                if (all[i] && !strcmp(all[i]->path, t->path)) { all[i]->bpm = 0; atomic_store(&all[i]->analysed, g_undo[k].an); }
            engine_unlock();
            library_set_grid(t->path, 0, 0);
        }
    } else {
        grid_set(t, g_undo[k].bpm, g_undo[k].fb, g_undo[k].user);
        if (g_undo[k].user) grid_override_save(track_cache_dir(), t->path, t->bpm, t->first_beat);
        else grid_override_clear(track_cache_dir(), t->path);
    }
    g_undo[k].have = 0;
    tref_clear(k);
    od2_log("grid: deck %c restored %s  %.3f BPM (was %.3f)  first beat %.4f s%s", 'A' + k, t->title, t->bpm, was, t->first_beat,
            g_undo[k].none ? "  (no grid before: .grid removed)" : "");
    char ex[80]; protect_toast(ex, sizeof ex, freed, self);
    if (t->bpm > 0 && atomic_load(&t->analysed) == 1) ui_toast("DECK %c GRID RESTORED  %.2f BPM%s", 'A' + k, t->bpm, ex);
    else ui_toast("DECK %c GRID RESTORED  (no grid yet)%s", 'A' + k, ex);
}

/* ---- TAP BPM --------------------------------------------------------------------------
 * For a track whose automatic BPM is wrong (a half, a 5/3, ...): tap along on the beat. A
 * pause of TAP_RESET_S starts over; a missed tap (two beats) or a doubled one (less than half
 * a beat after the last) is allowed. After TAP_APPLY taps the tapped tempo is the hint for
 * the exact one: the analysis' folding over the whole track, within +-TAP_SPAN of it (taps
 * are good to 1-2 BPM), on a thread of its own (the PCM is in memory; nothing waits for it).
 * No clear answer in the audio: the tapped value is used, and the toast says so. Half /
 * double: as tapped. The beats go on the kicks near the taps (the taps are where the ear
 * heard the beat: the output latency is taken off, as for GRID SNAP); beat 1 stays as close
 * as it can to the old beat 1 (GRID SNAP still sets beat 1). Saved as the track's .grid,
 * GRID UNDO goes back to the BPM and grid from before. k: 0 / 1 the decks, 2 the editor. */
#define TAP_RESET_S 2.0
#define TAP_APPLY   8
#define TAP_SPAN    0.03
#define TAP_FOLD    1.5                                    /* a clear beat: the fold's peak at least 1.5 x its mean, */
#define TAP_CLEAR   1.25                                   /* 1.25 x the median fold of the sweep, and not at its edge */
#define TAP_OLD_WINS 0.6                                   /* the old BPM's fold over this x the new one's: the old one stands */
#define TAP_FORCE   0.01                                   /* the next taps within 1 % of refused ones force them, */
#define TAP_FORCE_S 30.0                                   /* within 30 s of the refusal */
#define TAP_MAX     32
#define TAP_KICK    2.0                                    /* a clear attack: its fold peak at least 2 x the fold's mean, */
#define TAP_REL     0.75                                   /* and near the taps 0.75 x the strongest there (not an intro's weak ones), */
#define TAP_NEAR    0.15                                   /* within 0.15 beat of the taps (near them; the whole track: */
#define TAP_NEAR_T  0.25                                   /* a quarter beat), the nearest first (TAP_SIGMA beat) */
#define TAP_SIGMA   0.12
#define TAP_UNSURE  0.7                                    /* another attack scores this x the chosen one: the toast says check */
#define TAP_AROUND  0.3                                    /* the whole track's: an attack TAP_AROUND beat from a 1/TAP_REL x stronger */
#define TAP_STRONG  1.3                                    /* one does not count (a 16th); TAP_STRONG x the chosen within it: check */
#define TAP_SAME    0.06                                   /* the same attack near the taps and over the whole track */
#define TAP_FAR     0.2                                    /* taps past TAP_NEAR from the chosen: check only past TAP_FAR, or with a */
#define TAP_RIVAL   0.85                                   /* rival TAP_RIVAL x as strong on the taps' other side, within TAP_RIVAL_D */
#define TAP_RIVAL_D 0.4
double (*g_tap_clock)(void) = now_seconds;                 /* the taps' clock (tests: the test time) */
/* which load of a song a tap belongs to: the deck's load_seq (bumped by every load), or the
 * editor's own count of opens (g_ed_seq) -- never a Track pointer (a freed one's address comes back) */
static int tap_seq_of(int k) { return k == 2 ? g_ed_seq : g_eng.deck[k].load_seq; }
typedef struct { int n, seq; double t[TAP_MAX], pos[TAP_MAX], last, speed; } TapSeq;
static TapSeq g_tap[3];
typedef struct {
    _Atomic int state;                                     /* 0 idle, 1 searching, 2 done (the UI applies it) */
    SDL_Thread *th;
    Track *t; int ntaps, npos;
    double pos[TAP_MAX], hint, tapped_eff, old_bpm, old_fb;
    double bpm, refined, fb, clarity, conf, old_fold, tap_off; int from_audio, refuse, seq, kicks, unsure; const char *phase;
} TapJob;
static TapJob g_tj[3];
/* the last refused taps (sloppy on a good grid), to force: the same song (path) on the same
 * load of the same deck (seq), within TAP_FORCE_S; cleared by a load, GRID SNAP, GRID UNDO
 * and the editor's revert / close */
static struct { char path[1024]; int seq; double hint, when; } g_tref[3];
static void tref_clear(int k) { if (k >= 0 && k < 3) g_tref[k].path[0] = 0; }
static int tref_match(int k, const Track *t, int seq, double hint, double now) {
    return g_tref[k].path[0] && !strcmp(g_tref[k].path, t->path) && g_tref[k].seq == seq &&
           now - g_tref[k].when <= TAP_FORCE_S && fabs(hint / g_tref[k].hint - 1) <= TAP_FORCE;
}
static const char *tap_who(int k) { return k == 2 ? "GRID EDITOR" : k ? "DECK B" : "DECK A"; }

/* the beat period from the tap times: each tap gets a beat number (the gap to the last kept
 * tap over the median gap, rounded: 2 for a missed tap; under half a beat: a doubled tap,
 * left out), then the straight line through them. Returns the taps kept (keep[] marks them). */
static int tap_fit(const double *t, int n, double *per, int *keep) {
    if (n < 2) { if (n) keep[0] = 1; *per = 0; return n; }
    double iv[TAP_MAX]; int m = 0;
    for (int i = 1; i < n; i++) iv[m++] = t[i] - t[i - 1];
    for (int i = 1; i < m; i++) { double v = iv[i]; int j = i - 1; while (j >= 0 && iv[j] > v) { iv[j + 1] = iv[j]; j--; } iv[j + 1] = v; }
    double med = iv[m / 2];
    if (m >= 2 && !(m & 1)) med = 0.5 * (iv[m / 2 - 1] + iv[m / 2]);
    int idx[TAP_MAX], used = 1, li = 0; idx[0] = 0; keep[0] = 1;
    for (int i = 1; i < n; i++) {
        double r = (t[i] - t[li]) / med;
        if (r < 0.5) { keep[i] = 0; continue; }       /* doubled */
        keep[i] = 1; idx[i] = idx[li] + (int)lround(r); li = i; used++;
    }
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int c = 0;
    for (int i = 0; i < n; i++) if (keep[i]) { sx += idx[i]; sy += t[i]; sxx += (double)idx[i] * idx[i]; sxy += idx[i] * t[i]; c++; }
    double den = c * sxx - sx * sx;
    *per = den > 0 ? (c * sxy - sx * sy) / den : med;
    return used;
}

/* the worker: the exact tempo near the tapped one, then where the beats go */
static int tap_worker(void *arg) {
    TapJob *j = arg;
    const Track *t = j->t;
    plat_lower_thread(8);                                 /* as the loader: the screen and the audio come first */
    double t0 = now_seconds();
    int64_t fr = atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
    Analyzer *a = analyzer_new(t->rate, NULL);
    analyzer_want_attacks(a);
    for (int64_t f = 0; f < fr; f += CHUNK_FRAMES)
        analyzer_feed(a, t->chunk[f >> CHUNK_SHIFT], (int)(fr - f < CHUNK_FRAMES ? fr - f : CHUNK_FRAMES));
    double bpm = 0, clar = 0, conf = 0, gph = -1;
    int ok = analyzer_tempo_near(a, j->hint, TAP_SPAN, &bpm, &clar, &conf, &gph) == 0;
    j->refined = ok ? bpm : 0; j->clarity = clar; j->conf = conf;
    j->from_audio = ok && conf >= TAP_FOLD && clar >= TAP_CLEAR && fabs(bpm / j->hint - 1) <= 0.9 * TAP_SPAN;
    /* sloppy taps on a good grid: the old BPM (outside the window, not an octave of the taps)
     * folds much sharper than the best near the taps -- the track's beat is the old one. Then
     * nothing is applied (tap_poll), unless the next taps agree with these (forcing it). */
    j->old_fold = 0; j->refuse = 0;
    if (ok && j->old_bpm > 0 && fabs(j->hint / j->old_bpm - 1) > TAP_SPAN) {
        double r = log2(j->hint / j->old_bpm);
        if (fabs(r - round(r)) > 0.03) {
            double ob, oc, of;
            if (analyzer_tempo_near(a, j->old_bpm, 0.003, &ob, &oc, &of, NULL) == 0) {
                j->old_fold = of;
                j->refuse = conf < TAP_OLD_WINS * of;
                if (j->refuse) j->from_audio = 0;          /* forced (tap_poll): the tapped value */
            }
        }
    }
    double B = j->from_audio ? bpm : round(j->hint), per = 60.0 / B;   /* tapped: a whole BPM (taps are rough) */
    /* the taps' phase: their circular mean on the new period, the beat nearest the middle tap */
    double cs = 0, sn = 0;
    for (int i = 0; i < j->npos; i++) { double ph = 2 * M_PI * fmod(j->pos[i], per) / per; cs += cos(ph); sn += sin(ph); }
    double ph = atan2(sn, cs) / (2 * M_PI) * per; if (ph < 0) ph += per;
    double mid = j->pos[j->npos / 2], anchor = ph + round((mid - ph) / per) * per, off;
    /* where the beats go comes from the audio near the taps (32 beats either side), found over
     * the whole beat without the taps (analyzer_attack_peaks); the taps only choose which of its
     * clear attacks within TAP_NEAR is the beat (the nearest, unless a little farther one is
     * much stronger) and which beat is which. None there (a breakdown, or taps well off): the
     * whole track's attacks within TAP_NEAR_T (the tempo is exact, so its beats line up from end
     * to end), leaving out a weak one TAP_AROUND beat from a stronger (a 16th: late taps landed
     * there); none either: the whole track's nearest clear one, however far. The toast says
     * check when the taps were past TAP_FAR (past TAP_NEAR with a rival on their other side),
     * between two attacks, or a TAP_STRONG x stronger attack lies within TAP_AROUND beat. No
     * clear attack at all: as before -- each beat
     * pulled onto its attack near the taps, the median (as the analysis); else the 32 beats
     * stacked (as the editor's snap); else, with a clear tempo, the track's own beat (the fold's
     * peak) nearest the taps; else the taps */
    double lo = mid - 32 * per, hi = mid + 32 * per, p = anchor;
    j->phase = "the taps"; j->kicks = 0; j->tap_off = 0; j->unsure = 0;
    double wph[8], wsc[8], lph[8], lsc[8];
    int wn = j->from_audio ? analyzer_attack_peaks(a, per, 0, 1e9, wph, wsc, 8) : 0, ln = 0;
    for (int pass = 0; pass < 3 && j->from_audio && !j->kicks; pass++) {
        double *cph = pass ? wph : lph, *csc = pass ? wsc : lsc, near = pass == 1 ? TAP_NEAR_T : pass ? 0.5 : TAP_NEAR, bd = 0;
        if (!pass) ln = analyzer_attack_peaks(a, per, lo, hi, lph, lsc, 8);
        int nc = pass ? wn : ln;
        int bi = -1, ok[8] = {0}; double bs = -1, s2 = -1;   /* s2: the runner-up; ok: counted */
        for (int i = 0; i < nc; i++) {
            if (csc[i] < TAP_KICK || (!pass && csc[i] < TAP_REL * csc[0])) continue;
            int weak = 0;                                  /* the whole track's: a 16th beside a stronger attack */
            for (int q = 0; q < nc && pass; q++)
                if (q != i && csc[i] < TAP_REL * csc[q] && fabs(remainder(cph[q] - cph[i], per)) <= TAP_AROUND * per) weak = 1;
            if (weak) continue;
            ok[i] = 1;
            double d = fabs(remainder(anchor - cph[i], per)) / per, sc = csc[i] * exp(-0.5 * (d / TAP_SIGMA) * (d / TAP_SIGMA));
            if (d <= near && sc > bs) { if (bs > s2) s2 = bs; bs = sc; bi = i; bd = d; }
            else if (sc > s2) s2 = sc;
        }
        const char *where = pass == 1 ? "the whole track" : pass ? "the whole track, any distance" : "64 beats near the taps";
        if (bi < 0) { od2_log("tap: attacks (from the audio, %s): %d candidates, best x%.2f; none clear within %.2f beat of the taps", where, nc, nc ? csc[0] : 0, near); continue; }
        /* check the beat: the taps between two attacks or far from it, or a clearly stronger attack
         * within TAP_AROUND beat of it -- here, or (chosen near the taps) over the whole track */
        int strong = 0;
        for (int i = 0; i < nc; i++)
            if (i != bi && csc[i] >= TAP_STRONG * csc[bi] && fabs(remainder(cph[i] - cph[bi], per)) <= TAP_AROUND * per) strong = 1;
        if (!pass) {
            double own = 0;                                /* the same attack over the whole track: within TAP_SAME beat */
            for (int q = 0; q < wn; q++) if (fabs(remainder(wph[q] - cph[bi], per)) <= TAP_SAME * per && wsc[q] > own) own = wsc[q];
            for (int i = 0; i < wn; i++) {
                double dd = fabs(remainder(wph[i] - cph[bi], per));
                if (wsc[i] >= TAP_KICK && wsc[i] >= TAP_STRONG * own && dd > TAP_SAME * per && dd <= TAP_AROUND * per) strong = 1;
            }
        }
        /* the taps past TAP_NEAR (late taps, 60 ms at 150 BPM, are common): check when past TAP_FAR,
         * or when another attack nearly as strong lies on the taps' other side, within TAP_RIVAL_D
         * beat of them (the taps maybe meant that one) */
        int far = bd > TAP_NEAR;
        if (far && bd <= TAP_FAR) {
            far = 0;
            for (int i = 0; i < nc; i++)
                if (i != bi && ok[i] && csc[i] >= TAP_RIVAL * csc[bi] && fabs(remainder(cph[i] - anchor, per)) <= TAP_RIVAL_D * per
                    && remainder(cph[i] - anchor, per) * remainder(cph[bi] - anchor, per) < 0) far = 1;
        }
        int unsure = s2 >= TAP_UNSURE * bs || far || strong || pass == 2;
        od2_log("tap: attacks (from the audio, %s): %d candidates, best x%.2f; chose %.1f ms (x%.2f), the taps %+.0f ms from it%s",
                where, nc, csc[0], cph[bi] * 1000, csc[bi], remainder(anchor - cph[bi], per) * 1000,
                strong ? "; a stronger attack beside it" : unsure ? "; a close call" : "");
        double g = cph[bi] + round((anchor - cph[bi]) / per) * per;
        j->kicks = 1; j->tap_off = anchor - g; anchor = g;
        j->phase = pass == 2 ? "the kicks (the whole track's, far from the taps)" : pass ? "the kicks (the whole track's)" : "the kicks";
        j->unsure = strong && bd <= TAP_NEAR && pass < 2 ? 2 : unsure;   /* maybe the off-beat or a 16th: the toast says check */
    }
    if (!j->kicks) {                                       /* as before */
        if (j->from_audio && analyzer_beat_pull(a, per, lo, hi, &p) && fabs(p - anchor) < 0.25 * per) { anchor = p; j->phase = "the kicks at the taps"; }
        else if (beat_offset(t, anchor, per, &off)) { anchor += off; j->phase = "the kicks at the taps (stacked)"; }
        else if (j->from_audio && gph >= 0) {
            double g = gph + round((anchor - gph) / per) * per; p = g;
            if (analyzer_beat_pull(a, per, lo, hi, &p)) { anchor = p; j->phase = "the kicks (the track's beat)"; }
            else { anchor = g; j->phase = "the track's beat"; }
        }
    }
    analyzer_free(a);
    double fb = anchor;
    if (j->old_bpm > 0) {                                 /* beat 1: the new beat nearest the old beat 1 near here */
        double bar = 4 * 60.0 / j->old_bpm, b1 = j->old_fb + round((anchor - j->old_fb) / bar) * bar;
        fb = anchor + round((b1 - anchor) / per) * per;
    }
    j->bpm = B; j->fb = fb;
    od2_log("tap: search %.2f s: tapped %.2f -> audio %.3f (clarity %.2f, fold %.2f; old %.3f BPM fold %.2f) -> %.3f BPM, beats from %s",
            now_seconds() - t0, j->hint, j->refined, clar, conf, j->old_bpm, j->old_fold, B, j->phase);
    atomic_store(&j->state, 2);
    return 0;
}

static void tap_start(int k, Track *t, double eff, double speed, const double *pos, int npos, int ntaps) {
    TapJob *j = &g_tj[k];
    j->t = t; track_retain(t); j->seq = tap_seq_of(k);
    j->ntaps = ntaps; j->npos = npos; memcpy(j->pos, pos, sizeof(double) * npos);
    j->tapped_eff = eff; j->hint = eff / speed;
    int an = atomic_load(&t->analysed) == 1 && t->bpm > 0;
    j->old_bpm = an ? t->bpm : 0; j->old_fb = an ? t->first_beat : 0;
    atomic_store(&j->state, 1);
    j->th = SDL_CreateThread(tap_worker, "tapbpm", j);
    if (!j->th) { atomic_store(&j->state, 0); track_release(t); ui_toast("%s: TAP -- could not start the search", tap_who(k)); return; }
    ui_toast("%s  TAP %d  %.1f BPM -- finding the beat", tap_who(k), ntaps, eff);
}

void deck_tap_bpm(int k) {
    if (k < 0 || k > 2) return;
    double now = g_tap_clock();
    Track *t; double pos, speed; int playing;
    if (k == 2) {
        t = g_ed.t; playing = g_ed.open && g_eng.ed_playing; speed = 1;
        pos = editor_pos();
        if (g_eng.dev && !g_eng.offline) pos -= GRID_SNAP_LATENCY_BLOCKS * (double)g_eng.block / g_eng.rate;
    } else {
        Deck *d = &g_eng.deck[k];
        t = d->track; playing = d->playing && !d->cue_preview && !d->brake && !d->spin;
        speed = 1 + d->tempo;
        pos = t ? deck_display_pos(k, now) / t->rate : 0;
        if (t && g_eng.dev && !g_eng.offline) pos -= d->ui_speed * GRID_SNAP_LATENCY_BLOCKS * g_eng.block / g_eng.rate;
    }
    const char *who = tap_who(k);
    if (!t) { ui_toast("%s: TAP needs a track", who); return; }
    if (atomic_load(&g_tj[k].state)) { ui_toast("%s: TAP -- still finding the beat", who); return; }
    if (!playing || speed < 0.2) { g_tap[k].n = 0; ui_toast("%s: TAP while it plays", who); return; }
    if (k < 2 && g_eng.deck[k].loop_on) {             /* the taps' places wrap in a loop: beat 1 would land wrong */
        g_tap[k].n = 0; ui_toast("%s: TAP -- turn the loop off first", who); return;
    }
    TapSeq *s = &g_tap[k];
    int seq = tap_seq_of(k);
    if (s->n && (now - s->last > TAP_RESET_S || s->seq != seq || fabs(s->speed - speed) > 0.002)) {
        if (s->n > 1) od2_log("tap: %s started over (%s)", who, now - s->last > TAP_RESET_S ? "a pause" : s->seq != seq ? "another track" : "the tempo moved");
        s->n = 0;
    }
    if (s->n == TAP_MAX) { memmove(s->t, s->t + 1, sizeof(double) * (TAP_MAX - 1)); memmove(s->pos, s->pos + 1, sizeof(double) * (TAP_MAX - 1)); s->n--; }
    s->t[s->n] = now; s->pos[s->n] = pos; s->n++;
    s->last = now; s->seq = seq; s->speed = speed;
    if (s->n == 1) { ui_toast("%s  TAP 1 -- keep tapping on the beat", who); return; }
    int keep[TAP_MAX]; double per;
    int used = tap_fit(s->t, s->n, &per, keep);
    if (per <= 0.1) return;
    double eff = 60.0 / per;
    if (used < TAP_APPLY) { ui_toast("%s  TAP %d  %.1f BPM", who, used, eff); return; }
    double kp[TAP_MAX]; int np = 0;
    for (int i = 0; i < s->n; i++) if (keep[i]) kp[np++] = s->pos[i];
    od2_log("tap: %s %d taps (%d kept), %.2f BPM as heard (tempo %+.2f%%: %.2f of the track)", who, s->n, used, eff, (speed - 1) * 100, eff / speed);
    s->n = 0;
    tap_start(k, t, eff, speed, kp, np, used);
}

int deck_tap_status(int k, double now, double *bpm) {
    if (k < 0 || k > 2) return 0;
    if (atomic_load(&g_tj[k].state)) return -1;
    TapSeq *s = &g_tap[k];
    if (s->n < 1 || now - s->last > TAP_RESET_S) return 0;
    int keep[TAP_MAX]; double per;
    int used = tap_fit(s->t, s->n, &per, keep);
    if (bpm) *bpm = per > 0.1 ? 60.0 / per : 0;
    return used;
}

/* every frame (UI thread): a finished search is applied here */
void tap_poll(void) {
    for (int k = 0; k < 3; k++) {
        TapJob *j = &g_tj[k];
        if (atomic_load(&j->state) != 2) continue;
        SDL_WaitThread(j->th, NULL); j->th = NULL;
        Track *t = j->t;
        const char *who = tap_who(k);
        int here = (k == 2 ? g_ed.open && g_ed.t == t : g_eng.deck[k].track == t) && tap_seq_of(k) == j->seq;
        double tnow = g_tap_clock();
        if (g_tref[k].path[0] && (g_tref[k].seq != tap_seq_of(k) || tnow - g_tref[k].when > TAP_FORCE_S)) tref_clear(k);   /* loaded since, or too old */
        if (!here) {
            od2_log("tap: %s: the track changed during the search, nothing applied", who);
            ui_toast("%s: TAP -- the track changed, nothing applied", who);
        } else if (j->refuse && !tref_match(k, t, j->seq, j->hint, tnow)) {
            /* the old grid is the clearer beat: nothing changes, nothing is saved; the same
             * taps once more (within TAP_FORCE) force them */
            snprintf(g_tref[k].path, sizeof g_tref[k].path, "%s", t->path);
            g_tref[k].seq = j->seq; g_tref[k].hint = j->hint; g_tref[k].when = tnow;
            od2_log("tap: %s %s: %d taps, tapped %.2f BPM -- not near the track's %.3f BPM (fold %.2f near the taps, %.2f at %.3f): nothing changed",
                    who, t->title, j->ntaps, j->hint, j->old_bpm, j->conf, j->old_fold, j->old_bpm);
            ui_toast("%s: TAPS NOT NEAR %.2f -- nothing changed, tap again to force", who, j->old_bpm);
        } else {
            int forced = j->refuse;
            tref_clear(k);
            double was = atomic_load(&t->analysed) == 1 ? t->bpm : 0;
            const Deck *A = &g_eng.deck[0], *B = &g_eng.deck[1];
            od2_log("tap: before: A tempo %+.4f%% speed %.4f sync %d playing %d | B tempo %+.4f%% speed %.4f sync %d playing %d",
                    A->tempo * 100, A->cur_speed, A->sync, A->playing, B->tempo * 100, B->cur_speed, B->sync, B->playing);
            int self = -1, freed = bpm_change_protect(t->path, &self);
            if (k == 2) {
                apply(j->bpm, j->fb, 1);
                g_ed.anchor = -1;
            } else {
                const char *dir = track_cache_dir(); double ob, oo;
                if (!(g_undo[k].have && g_undo[k].tap && !strcmp(g_undo[k].path, t->path))) {   /* a second tap set: undo still goes to before the first */
                    g_undo[k].have = 1; snprintf(g_undo[k].path, sizeof g_undo[k].path, "%s", t->path);
                    g_undo[k].bpm = t->bpm; g_undo[k].fb = t->first_beat;
                    g_undo[k].user = grid_override_load(dir, t->path, &ob, &oo);
                    g_undo[k].an = atomic_load(&t->analysed);
                    g_undo[k].none = !(g_undo[k].an == 1 && t->bpm > 0);   /* no grid before: undo removes the .grid */
                    if (g_undo[k].an == 1) g_undo[k].an = 0;
                }
                g_undo[k].tap = 1;
                grid_set(t, j->bpm, j->fb, 1);
                grid_override_save(dir, t->path, t->bpm, t->first_beat);
            }
            od2_log("tap: %s %s: %d taps, tapped %.2f BPM (%.2f as heard), audio %.3f (clarity %.2f), old %.3f -> %.3f BPM, first beat %.4f s, beats from %s%s",
                    who, t->title, j->ntaps, j->hint, j->tapped_eff, j->refined, j->clarity, was, t->bpm, t->first_beat, j->phase,
                    forced ? " (forced: the same taps twice, the tapped value, whole)"
                    : !j->from_audio ? " (the audio gave no clear beat: the tapped value, whole)"
                    : j->kicks ? "" : " (no clear kick in the audio: placed near the taps)");
            od2_log("tap: after: A tempo %+.4f%% sync %d | B tempo %+.4f%% sync %d", A->tempo * 100, A->sync, B->tempo * 100, B->sync);
            char extra[80]; protect_toast(extra, sizeof extra, freed, self);
            const char *back = k == 2 ? "revert" : "GRID UNDO";
            if (forced) ui_toast("%s: %.2f BPM as tapped (forced; %s goes back)%s", who, t->bpm, back, extra);
            else if (j->from_audio && j->kicks && j->unsure == 2)
                ui_toast("%s: %.2f BPM (exact) -- a stronger attack beside the beat: check the beat%s", who, t->bpm, extra);
            else if (j->from_audio && j->kicks && j->unsure)
                ui_toast("%s: %.2f BPM (exact) -- the taps were %+.0f ms off the kicks: check the beat%s", who, t->bpm, j->tap_off * 1000, extra);
            else if (j->from_audio && j->kicks) ui_toast("%s: %.2f BPM (tapped %.1f, exact from the audio)%s", who, t->bpm, j->hint, extra);
            else if (j->from_audio) ui_toast("%s: %.2f BPM (tapped %.1f, exact) -- no clear kick: beats near the taps%s", who, t->bpm, j->hint, extra);
            else ui_toast("%s: %.2f BPM as tapped -- no clear beat in the audio%s", who, t->bpm, extra);
        }
        track_release(t);
        atomic_store(&j->state, 0);
    }
}

void editor_revert(void) {
    tref_clear(2);
    if (!g_ed.t || !g_ed.have_orig || g_ed.orig_bpm <= 0) return;
    apply(g_ed.orig_bpm, g_ed.orig_fb, g_ed.orig_user);
    if (!g_ed.orig_user) { grid_override_clear(g_cache_dir, g_ed.t->path); g_ed.dirty = 0; }
    else { g_ed.dirty = 1; g_ed.dirty_at = now_seconds(); }
    g_ed.anchor = -1;
}

void editor_auto(void) {
    Track *t = g_ed.t;
    if (!t) return;
    AnalysisResult r;
    if (cache_load_raw(g_cache_dir, t->path, &r) != 0 || r.bpm <= 0) { ui_toast("No analysis to go back to yet"); return; }
    free(r.wave);
    grid_override_clear(g_cache_dir, t->path);
    apply(r.bpm, r.first_beat, 0);
    g_ed.dirty = 0; g_ed.anchor = -1;
}
