/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* The audio engine: two decks, mixer, sync, loops, key lock.
 *
 * engine_render() is the whole signal path. It runs in SDL's audio thread,
 * or directly in offline test mode. Work is done in 64-frame sub-blocks so
 * that sync, filter and jog respond within ~1.5 ms.
 */
#include "od2.h"
#include "keyrb.h"
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

Engine g_eng;
static char   g_msg[160];
static float  g_win[WS_N];
static float  g_mix[8192 * 2];
static float  g_cue[8192 * 2];                 /* headphone cue mix of the last render */
static float  g_out[8192 * 8];                 /* arranged for the device's channels */
const char *OUT_MODE_NAMES[NOUTMODES] = { "STEREO MASTER", "SPLIT CUE (L master, R cue)", "4-CHANNEL INTERFACE", "TWO DEVICES" };
static Limiter g_lim, g_lim_cue;               /* limiters on the master and the headphone cue bus, audio thread */
/* a (limiter OFF) to b (ON); at the ends exactly a or b, whatever the other one holds */
static inline float lim_fade(float a, float b, float w) { return w >= 1 ? b : w <= 0 ? a : (isfinite(a) ? a : 0) * (1.f - w) + b * w; }
const float *engine_cue_buffer(void) { return g_cue; }

#define SUB 64

/* MIDI jog wheels (DDJ-FLX4: 720 ticks per turn, a record turns at 33 1/3 rpm) */
#define JOG_SEC_PER_TICK   (60.0 / (720 * (100.0 / 3)))   /* platter: one tick = 2.5 ms of audio, like vinyl */
#define JOG_FOLLOW_SEC     0.012     /* platter: how fast the playhead catches the wheel */
#define JOG_INERTIA_SEC    0.015     /* platter speed smoothing (holds and releases glide) */
#define JOG_MAX_SPEED      8.0       /* platter speed limit, x normal */
#define JOG_BEND_PER_TPS   0.00025   /* nudge while playing: +10 % at 400 ticks/s (one turn per 1.8 s) */
#define JOG_BEND_MAX       0.30
#define JOG_BEND_SEC       0.08      /* nudge smoothing */
#define JOG_SEARCH_SEC     0.10      /* fast search: seconds per tick */
/* release coast (as the Mixxx FLX4 script): a touched platter let go after a
 * flick on a playing deck keeps spinning and slows back to play speed */
#define JOG_COAST_WINDOW   0.070     /* wheel speed at the release: ticks over the last 70 ms */
#define JOG_COAST_BUCKET   0.005     /* ... counted in 5 ms buckets (14 of them) */
#define JOG_COAST_MIN      4.0       /* slower releases (x normal) end at once */
#define JOG_COAST_MAX      8.0       /* starting speed cap, x normal */
#ifndef JOG_COAST_TAU_SEC            /* (#ifndef: a test build may stretch these to reach the caps) */
#define JOG_COAST_TAU_SEC  0.700     /* speed = play + (v0 - play) * exp(-t / tau) */
#endif
#define JOG_COAST_END      0.15      /* ends within this of play speed */
#ifndef JOG_COAST_MAX_SEC
#define JOG_COAST_MAX_SEC  3.0       /* ... or after this long, whatever happens */
#endif
/* (the preprocessor can't compare floating constants, so the check is a static assert) */
_Static_assert((long)(JOG_COAST_TAU_SEC * 1e6) > 0, "JOG_COAST_TAU_SEC must be > 0");
#define JOG_DC_SLOPE_MAX   0.1f      /* mode-switch carry: the old signal's last step counts up to this */
#define JOG_IDLE_CAP_SEC   5.0       /* safety: platter mode with no touch and no ticks ends after this */
/* a paused deck flicked and let go spins down to a stop and stays paused (Mixxx FLX4 script: spin*Paused) */
#define JOG_PCOAST_TAU_SEC 0.550     /* speed = v0 * exp(-t / tau) */
#define JOG_PCOAST_END     0.05      /* ends below this speed (or after JOG_COAST_MAX_SEC) */
#define JOG_GRACE_SEC      0.300     /* after a release / during a coast: untouched wheel ticks are the platter
                                      * still spinning by itself, not a nudge or a search: ignored */
#define TRIM_SMOOTH_SEC    0.010

/* ---- jog diagnostics (test builds) ----------------------------------------
 * Every platter release and coast end goes into a small ring of plain structs
 * that the main thread drains into log.txt (jogdiag_poll). Producers: the
 * audio thread, and UI-thread commands that hold engine_lock() (which keeps the
 * audio callback out), so there is one producer at a time; one consumer (the
 * main loop). No locks, no allocation on the audio side; a full ring drops. */
#ifdef RW_TEST_BUILD
int g_jogdiag = 1;
#else
int g_jogdiag = 0;
#endif
enum { JE_RELEASE, JE_END };
enum { JR_CONVERGED, JR_CAP, JR_RETOUCH, JR_PLAY, JR_CUE, JR_HOTCUE, JR_JUMP, JR_BRAKE, JR_LOAD,
       JR_TRACK_END, JR_TRACK_START, JR_IDLE, JR_SPIN, JR_SYNC, JR_LOOP, JR_SEEK, JR_N };
static const char *const JR_NAME[JR_N] = { "converged", "cap 3 s", "re-touch", "play", "cue", "hotcue", "jump", "brake",
       "load", "track end", "track start", "idle cap", "backspin", "sync", "loop", "seek" };
enum { JD_COAST, JD_SLOW, JD_PCOAST, JD_BRAKE, JD_NOFOLLOW };
typedef struct { unsigned char type, deck, why, playing; int ticks, msgs; float v0, win, dur, speed; } JogEv;
#define JE_N 64
static JogEv g_je[JE_N];
static _Atomic unsigned g_je_w, g_je_r, g_je_lost;
static void je_push(const JogEv *e) {
    unsigned w = atomic_load_explicit(&g_je_w, memory_order_relaxed);
    if (w - atomic_load_explicit(&g_je_r, memory_order_acquire) >= JE_N) { atomic_fetch_add_explicit(&g_je_lost, 1, memory_order_relaxed); return; }
    g_je[w % JE_N] = *e;
    atomic_store_explicit(&g_je_w, w + 1, memory_order_release);
}
/* end a running coast (and say why) */
static void coast_end(Deck *d, int why) {
    if (!d->mj_coast) return;
    d->mj_coast = 0; d->mj_coast_p = 0;
    if (g_jogdiag) { JogEv e = { JE_END, (unsigned char)d->id, (unsigned char)why, (unsigned char)d->playing, 0, 0, 0, 0, (float)d->mj_coast_t, (float)d->mj_speed }; je_push(&e); }
}

/* ---- helpers ------------------------------------------------------------ */

static void msg(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(g_msg, sizeof g_msg, fmt, ap);
    va_end(ap);
}
const char *deck_message(void) {
    static char out[160];
    if (!g_msg[0]) return NULL;
    snprintf(out, sizeof out, "%s", g_msg);
    g_msg[0] = 0;
    return out;
}

void engine_lock(void)   { if (g_eng.dev) SDL_LockAudioDevice(g_eng.dev); }
void engine_unlock(void) { if (g_eng.dev) SDL_UnlockAudioDevice(g_eng.dev); }

static inline int64_t total_frames(const Track *t) {
    return atomic_load_explicit(&((Track *)t)->decode_state, memory_order_acquire) == 1
         ? t->total_frames
         : atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
}
static inline int analysed(const Track *t) {
    return t && atomic_load_explicit(&((Track *)t)->analysed, memory_order_acquire) == 1 && t->bpm > 0;
}
static inline double beat_frames(const Deck *d) { return 60.0 / d->track->bpm * d->track->rate; }

int deck_ready(const Deck *d) {
    return d->track && atomic_load(&d->track->frames_ready) > 0;
}
int deck_has_grid(const Deck *d) { return analysed(d->track); }
double deck_bpm(const Deck *d) { return deck_has_grid(d) ? d->track->bpm * (1 + d->tempo) : 0; }
double deck_seconds(const Deck *d) { return d->track ? d->pos / d->track->rate : 0; }
double deck_length(const Deck *d) {
    if (!d->track) return 0;
    return (double)total_frames(d->track) / d->track->rate;
}
double deck_beat_phase(const Deck *d) {
    if (!deck_has_grid(d)) return 0;
    return ((d->pos - d->pre) / d->track->rate - d->track->first_beat) * d->track->bpm / 60.0;   /* (pre: waiting to start) */
}

#define GRID_START_EPS 0.001       /* s: a beat this little before 0:00 is at 0:00 (.grid files are rounded) */
/* the beat nearest to pos, for CUE and hot cues */
static double snap_beat(const Deck *d, double pos) {
    if (!g_eng.quantize || !deck_has_grid(d)) return pos;
    double bf = beat_frames(d), o = d->track->first_beat * d->track->rate;
    double s = o + round((pos - o) / bf) * bf;
    if (s >= 0) return s;
    if (s > -d->track->rate * GRID_START_EPS) return 0;
    return pos > 0 ? pos : 0;      /* that beat lies before the file: stay at the playhead, don't skip to the next beat */
}
/* the beat at or just before pos (a beat a few ms ahead counts) */
static double beat_floor(const Deck *d, double pos) {
    double bf = beat_frames(d), o = d->track->first_beat * d->track->rate;
    double s = o + floor((pos - o) / bf + 0.04) * bf;
    return s > 0 ? s : 0;          /* it began before the file: from the start, never ahead of the playhead */
}

/* ---- state-variable filter (zero-delay feedback, Simper) ---------------- */

static void svf_run(Svf *f, float *buf, int n, float target, int rate) {
    /* target: -1..1. >0 high-pass rising from 20 Hz, <0 low-pass falling from 20 kHz */
    float a = fabsf(target);
    float wet = (a - 0.04f) / 0.12f; if (wet < 0) wet = 0; if (wet > 1) wet = 1;
    int mode = target >= 0 ? 1 : -1;
    float cut = mode > 0 ? 20.f * powf(400.f, a) : 20000.f * powf(1.f / 130.f, a);
    if (f->cur_cut <= 0) f->cur_cut = cut;
    if (mode != f->mode) { f->mode = mode; f->ic1[0] = f->ic1[1] = f->ic2[0] = f->ic2[1] = 0; f->cur_cut = cut; }
    /* glide in the log domain: ~10 ms */
    f->cur_cut = expf(logf(f->cur_cut) + (logf(cut) - logf(f->cur_cut)) * 0.35f);
    if (wet <= 0) return;
    float fc = f->cur_cut, nyq = rate * 0.45f;
    if (fc > nyq) fc = nyq;
    float g = tanf((float)M_PI * fc / rate), k = 1.f / 0.85f;
    float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    for (int i = 0; i < n; i++) {
        for (int ch = 0; ch < 2; ch++) {
            float v0 = buf[2 * i + ch];
            float v3 = v0 - f->ic2[ch];
            float v1 = a1 * f->ic1[ch] + a2 * v3;
            float v2 = f->ic2[ch] + a2 * f->ic1[ch] + a3 * v3;
            f->ic1[ch] = 2 * v1 - f->ic1[ch];
            f->ic2[ch] = 2 * v2 - f->ic2[ch];
            float y = mode > 0 ? v0 - k * v1 - v2 : v2;
            buf[2 * i + ch] = v0 + (y - v0) * wet;
        }
    }
}

/* ---- 3-band EQ (DJ-mixer isolator) -----------------------------------------
 * Linkwitz-Riley 24 dB/oct crossovers at 250 Hz and 2.5 kHz:
 *   low  = LR4 low-pass (250) of the input,  rest = LR4 high-pass (250)
 *   mid  = LR4 low-pass (2.5k) of rest,       high = LR4 high-pass (2.5k) of rest
 * and the low band goes through the 2.5 kHz all-pass, so the three bands add
 * back up to a flat response (an all-pass of the input). Each LR4 pair is one
 * shared SVF stage plus one more stage per side; 7 SVF stages in all.
 * Knob: 0 = kill, 0.5 = 0 dB, 1 = +6 dB. When every band sits at 0 dB for
 * 300 ms the EQ fades (20 ms) back to the untouched input and stops working;
 * touching a knob fades it back in -- no clicks either way, no cost when flat. */
/* TRIM: centre 0 dB, 12 dB per half turn both ways. The last 6 % on the left fade to
 * silence, through -12 dB at about 5.5 %. Silent from 2 % down: a 7-bit knob whose end stop
 * gives 1 or 2 still mutes, and may jitter there; the fade's steps are small enough for one
 * jittering between 2 % and 6 %. */
#define TRIM_MUTE 0.02f
#define TRIM_FADE 0.06f
float trim_gain(float k) {
    if (k <= TRIM_MUTE) return 0.f;
    float g = powf(10.f, (k - 0.5f) / 0.5f * 12.f / 20.f);
    return k < TRIM_FADE ? g * (k - TRIM_MUTE) / (TRIM_FADE - TRIM_MUTE) : g;
}

float eq_band_gain(float v) {
    if (v <= 0.002f) return 0.f;
    if (v < 0.5f) { float t = v / 0.5f; return t * t; }          /* kill .. 0 dB */
    return powf(10.f, (v - 0.5f) / 0.5f * 6.f / 20.f);            /* 0 .. +6 dB */
}

typedef struct { float a1, a2, a3; } SvfK;
#define EQ_K 1.41421356f                               /* Butterworth Q 0.707 */
static inline float svf_tick(float *s, float x, const SvfK *c, float *bp) {
    float v3 = x - s[1], v1 = c->a1 * s[0] + c->a2 * v3, v2 = s[1] + c->a2 * s[0] + c->a3 * v3;
    s[0] = 2 * v1 - s[0]; s[1] = 2 * v2 - s[1];
    *bp = v1;
    return v2;                                         /* low-pass; high = x - k*bp - lp */
}

static void eq_run(Deck *d, float *buf, int n, int rate) {
    float tg[3]; int flat = 1;
    for (int b = 0; b < 3; b++) {
        tg[b] = d->eq_kill[b] ? 0.f : eq_band_gain(d->eq[b]);
        if (fabsf(tg[b] - 1.f) > 1e-4f || fabsf(d->eq_g[b] - 1.f) > 1e-4f) flat = 0;
    }
    if (!flat) d->eq_idle = 0; else if (d->eq_idle < (1 << 28)) d->eq_idle += n;
    float wt = flat && d->eq_idle > (int)(0.3f * rate) ? 0.f : 1.f;  /* wanted wet level */
    if (flat && d->eq_w <= 0.f) {                                      /* resting: input untouched */
        if (d->eq_w == 0.f && d->eq_s[0][0][0] != 0.f) memset(d->eq_s, 0, sizeof d->eq_s);
        d->eq_w = 0.f;
        return;
    }
    static SvfK c1, c2; static int crate;
    if (crate != rate) {
        float g1 = tanf((float)M_PI * 250.f / rate), g2 = tanf((float)M_PI * 2500.f / rate);
        c1.a1 = 1.f / (1.f + g1 * (g1 + EQ_K)); c1.a2 = g1 * c1.a1; c1.a3 = g1 * c1.a2;
        c2.a1 = 1.f / (1.f + g2 * (g2 + EQ_K)); c2.a2 = g2 * c2.a1; c2.a3 = g2 * c2.a2;
        crate = rate;
    }
    float g0[3], gs[3];
    for (int b = 0; b < 3; b++) {                      /* ~6 ms glide per band */
        float nx = d->eq_g[b] + (tg[b] - d->eq_g[b]) * 0.25f;
        if (fabsf(nx - tg[b]) < 1e-4f) nx = tg[b];
        g0[b] = d->eq_g[b]; gs[b] = (nx - g0[b]) / n; d->eq_g[b] = nx;
    }
    float w = d->eq_w, wstep = 1.f / (0.02f * rate);
    for (int i = 0; i < n; i++) {
        float gh = g0[0] + gs[0] * (i + 1), gm = g0[1] + gs[1] * (i + 1), gl = g0[2] + gs[2] * (i + 1);
        if (w < wt) { w += wstep; if (w > wt) w = wt; } else if (w > wt) { w -= wstep; if (w < wt) w = wt; }
        for (int ch = 0; ch < 2; ch++) {
            float x = buf[2 * i + ch], bp;
            float l1 = svf_tick(d->eq_s[0][ch], x, &c1, &bp), h1 = x - EQ_K * bp - l1;   /* 250 Hz split */
            float low = svf_tick(d->eq_s[1][ch], l1, &c1, &bp);
            float r2 = svf_tick(d->eq_s[2][ch], h1, &c1, &bp), rest = h1 - EQ_K * bp - r2;
            float l2 = svf_tick(d->eq_s[3][ch], rest, &c2, &bp), h2 = rest - EQ_K * bp - l2; /* 2.5 kHz split */
            float mid = svf_tick(d->eq_s[4][ch], l2, &c2, &bp);
            float r3 = svf_tick(d->eq_s[5][ch], h2, &c2, &bp), high = h2 - EQ_K * bp - r3;
            svf_tick(d->eq_s[6][ch], low, &c2, &bp);   /* low band through the 2.5 kHz all-pass */
            float lowc = low - 2.f * EQ_K * bp;
            float y = gl * lowc + gm * mid + gh * high;
            buf[2 * i + ch] = x + (y - x) * w;
        }
    }
    d->eq_w = w;
}

/* ---- HPF lock: fixed 2-pole high-pass, ramped in and out ---------------- */

static void hpf_run(Deck *d, float *buf, int n, int rate) {
    float target = d->hpf_lock ? 1.f : 0.f;
    if (target == 0.f && d->hpf_wet <= 0.f) { d->hp_ic1[0] = d->hp_ic1[1] = d->hp_ic2[0] = d->hp_ic2[1] = 0; return; }
    float fc = g_eng.hpf_hz > 20 ? g_eng.hpf_hz : 600.f;
    float g = tanf((float)M_PI * fc / rate), k = 1.41421356f;      /* Butterworth */
    float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    float step = 1.f / (0.015f * rate);                             /* 15 ms ramp */
    float w = d->hpf_wet;
    for (int i = 0; i < n; i++) {
        if (w < target) { w += step; if (w > target) w = target; }
        else if (w > target) { w -= step; if (w < target) w = target; }
        for (int ch = 0; ch < 2; ch++) {
            float v0 = buf[2 * i + ch];
            float v3 = v0 - d->hp_ic2[ch];
            float v1 = a1 * d->hp_ic1[ch] + a2 * v3;
            float v2 = d->hp_ic2[ch] + a2 * d->hp_ic1[ch] + a3 * v3;
            d->hp_ic1[ch] = 2 * v1 - d->hp_ic1[ch];
            d->hp_ic2[ch] = 2 * v2 - d->hp_ic2[ch];
            float y = v0 - k * v1 - v2;
            buf[2 * i + ch] = v0 + (y - v0) * w;
        }
    }
    d->hpf_wet = w;
}

/* ---- WSOLA key lock ------------------------------------------------------ */

static void ws_reset(Wsola *w, double pos) {
    memset(w, 0, sizeof *w);
    w->in_pos = pos;
}

/* Readers for spans of decoded PCM: whole runs straight out of a chunk,
 * one acquire load per call instead of per sample. Undecoded or negative
 * frames read as silence, exactly like track_sample(). */
static void read_mono(const Track *t, int64_t start, int n, float *out) {
    int64_t ready = atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
    const float k = 0.5f / 32768.f;
    int i = 0;
    while (i < n) {
        int64_t f = start + i;
        if (f < 0 || f >= ready) { out[i++] = 0.f; continue; }
        int off = (int)(f & CHUNK_MASK), run = CHUNK_FRAMES - off;
        if (run > n - i) run = n - i;
        if (f + run > ready) run = (int)(ready - f);
        const int16_t *c = t->chunk[f >> CHUNK_SHIFT] + 2 * off;
        for (int j = 0; j < run; j++) out[i + j] = (float)(c[2 * j] + c[2 * j + 1]) * k;
        i += run;
    }
}
void track_read_stereo(const Track *t, int64_t start, int n, float *out) {
    int64_t ready = atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
    const float k = 1.f / 32768.f;
    int i = 0;
    while (i < n) {
        int64_t f = start + i;
        if (f < 0 || f >= ready) { out[2 * i] = out[2 * i + 1] = 0.f; i++; continue; }
        int off = (int)(f & CHUNK_MASK), run = CHUNK_FRAMES - off;
        if (run > n - i) run = n - i;
        if (f + run > ready) run = (int)(ready - f);
        const int16_t *c = t->chunk[f >> CHUNK_SHIFT] + 2 * off;
        for (int j = 0; j < 2 * run; j++) out[2 * i + j] = (float)c[j] * k;
        i += run;
    }
}

/* mono, but only every 4th frame (the correlation template) */
static void read_mono4(const Track *t, int64_t start, int n, float *out) {
    int64_t ready = atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
    const float k = 0.5f / 32768.f;
    for (int i = 0; i < n; i++) {
        int64_t f = start + 4 * (int64_t)i;
        if (f < 0 || f >= ready) { out[i] = 0.f; continue; }
        const int16_t *c = t->chunk[f >> CHUNK_SHIFT] + 2 * (f & CHUNK_MASK);
        out[i] = (float)(c[0] + c[1]) * k;
    }
}
/* mono span written straight into its four sample phases: out[ph][j] = frame 4j+ph */
static void read_mono_split4(const Track *t, int64_t start, int n, float *out, int stride) {
    int64_t ready = atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
    const float k = 0.5f / 32768.f;
    int i = 0;
    while (i < n) {
        int64_t f = start + i;
        if (f < 0 || f >= ready) { out[(i & 3) * stride + (i >> 2)] = 0.f; i++; continue; }
        int off = (int)(f & CHUNK_MASK), run = CHUNK_FRAMES - off;
        if (run > n - i) run = n - i;
        if (f + run > ready) run = (int)(ready - f);
        const int16_t *c = t->chunk[f >> CHUNK_SHIFT] + 2 * off;
        for (int j = 0; j < run; j++) { int q = i + j; out[(q & 3) * stride + (q >> 2)] = (float)(c[2 * j] + c[2 * j + 1]) * k; }
        i += run;
    }
}

/* Key shift: the same readers at a fractional step (the grain is read
 * resampled by the pitch factor). Linear for the correlation search, cubic for
 * the grain itself. */
static inline float mono_at(const Track *t, int64_t f, int64_t ready) {
    if (f < 0 || f >= ready) return 0.f;
    const int16_t *c = t->chunk[f >> CHUNK_SHIFT] + 2 * (f & CHUNK_MASK);
    return (float)(c[0] + c[1]) * (0.5f / 32768.f);
}
static void read_mono_rs(const Track *t, double start, double step, int n, float *out, int split4, int stride) {
    int64_t ready = atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
    for (int i = 0; i < n; i++) {
        double p = start + i * step;
        int64_t ip = (int64_t)floor(p); float fr = (float)(p - ip);
        float a = mono_at(t, ip, ready), b = mono_at(t, ip + 1, ready);
        float v = a + (b - a) * fr;
        if (split4) out[(i & 3) * stride + (i >> 2)] = v; else out[i] = v;
    }
}
static void read_stereo_rs(const Track *t, double start, double step, int n, float *out) {
    int64_t ready = atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
    const float k = 1.f / 32768.f;
    for (int i = 0; i < n; i++) {
        double p = start + i * step;
        int64_t ip = (int64_t)floor(p); float fr = (float)(p - ip);
        for (int ch = 0; ch < 2; ch++) {
            float y[4];
            for (int j = 0; j < 4; j++) {
                int64_t f = ip - 1 + j;
                y[j] = f < 0 || f >= ready ? 0.f : t->chunk[f >> CHUNK_SHIFT][2 * (f & CHUNK_MASK) + ch] * k;
            }
            float a = -0.5f * y[0] + 1.5f * y[1] - 1.5f * y[2] + 0.5f * y[3];
            float b = y[0] - 2.5f * y[1] + 2.f * y[2] - 0.5f * y[3];
            float c = -0.5f * y[0] + 0.5f * y[2];
            out[2 * i + ch] = ((a * fr + b) * fr + c) * fr + y[1];
        }
    }
}

/* 128-term dot product: the key-lock search's inner loop. On the R36's
 * Cortex-A35 this is two NEON fused multiply-add chains, 8 floats a step. */
#if defined(__aarch64__)
#include <arm_neon.h>
static inline float dot128(const float *restrict a, const float *restrict b) {
    float32x4_t s0 = vdupq_n_f32(0.f), s1 = vdupq_n_f32(0.f);
    for (int i = 0; i < WS_HS / 4; i += 8) {
        s0 = vfmaq_f32(s0, vld1q_f32(a + i), vld1q_f32(b + i));
        s1 = vfmaq_f32(s1, vld1q_f32(a + i + 4), vld1q_f32(b + i + 4));
    }
    return vaddvq_f32(vaddq_f32(s0, s1));
}
#else
static inline float dot128(const float *restrict a, const float *restrict b) {
    float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    for (int i = 0; i < WS_HS / 4; i += 4) { s0 += a[i] * b[i]; s1 += a[i + 1] * b[i + 1]; s2 += a[i + 2] * b[i + 2]; s3 += a[i + 3] * b[i + 3]; }
    return (s0 + s1) + (s2 + s3);
}
#endif

/* produce WS_HS frames; returns the nominal position the first one maps to.
 * pitch != 1 (a key shift): every grain is read resampled by pitch (source
 * frames per output frame) while the grains still advance by speed, so the
 * pitch moves and the tempo does not. pitch == 1 is the plain key lock. */
static double ws_step(Deck *d, double speed, double pitch) {
    Wsola *w = &d->ws;
    const Track *t = d->track;
    int rs = pitch != 1.0;
    double nominal = rs ? w->in_pos : (double)llround(w->in_pos);
    double start = nominal;

    if (w->primed) {
        /* Template: what would naturally follow the previous grain. The
         * search correlates every 4th sample; splitting the candidate span
         * into its four sample phases makes every correlation contiguous, and
         * the coarse pass (step 8 = two phase-0 samples) can slide its energy
         * along instead of re-summing it. Same candidates, same winner. */
        enum { CL = WS_HS + 2 * WS_TOL + 1, Q = WS_HS / 4, PL = (CL + 3) / 4 + 4 };
        static float t4[Q], c4[4][PL];
        if (!rs) {
            read_mono4(t, (int64_t)llround(w->prev_start) + WS_HS, Q, t4);
            read_mono_split4(t, (int64_t)nominal - WS_TOL, CL, &c4[0][0], PL);
        } else {
            read_mono_rs(t, w->prev_start + WS_HS * pitch, 4 * pitch, Q, t4, 0, 0);
            read_mono_rs(t, nominal - WS_TOL * pitch, pitch, CL, &c4[0][0], 1, PL);
        }
        for (int ph = 0; ph < 4; ph++)                 /* zero the tails past the span */
            for (int j = (CL - ph + 3) / 4; j < PL; j++) c4[ph][j] = 0.f;
        /* score = xc*|xc| / energy: same order as xc / sqrt(energy), no sqrt */
        float best = -1e30f; int bd = 0;
        const float *p0 = c4[0];
        float e = 0; for (int i = 0; i < Q; i++) e += p0[i] * p0[i];
        for (int dlt = -WS_TOL; dlt <= WS_TOL; dlt += 8) {
            int j0 = (dlt + WS_TOL) >> 2;
            float xc = dot128(t4, p0 + j0), en = e > 1e-9f ? e : 1e-9f;
            float s = xc * fabsf(xc) / en;
            if (s > best || (s == best && abs(dlt) < abs(bd))) { best = s; bd = dlt; }   /* a tie (silence): the nominal place */
            e += p0[j0 + Q] * p0[j0 + Q] + p0[j0 + Q + 1] * p0[j0 + Q + 1] - p0[j0] * p0[j0] - p0[j0 + 1] * p0[j0 + 1];
        }
        int lo = bd - 8 < -WS_TOL ? -WS_TOL : bd - 8, hi = bd + 8 > WS_TOL ? WS_TOL : bd + 8;
        for (int dlt = lo; dlt <= hi; dlt++) {
            int b0 = dlt + WS_TOL;
            const float *c = c4[b0 & 3] + (b0 >> 2);
            float xc = dot128(t4, c), en = dot128(c, c) + 1e-9f;
            float s = xc * fabsf(xc) / en;
            if (s > best || (s == best && abs(dlt) < abs(bd))) { best = s; bd = dlt; }
        }
        start = nominal + bd * pitch;
    }
    {
        static float gr[WS_N * 2];
        if (!rs) track_read_stereo(t, (int64_t)start, WS_N, gr);
        else read_stereo_rs(t, start, pitch, WS_N, gr);
        int pr = w->primed;
        for (int k = 0; k < WS_HS; k++) {
            float wa = g_win[k], wb = g_win[WS_HS + k];
            w->out[2 * k]     = (pr ? w->tail[2 * k] : 0) + gr[2 * k] * wa;
            w->out[2 * k + 1] = (pr ? w->tail[2 * k + 1] : 0) + gr[2 * k + 1] * wa;
            w->tail[2 * k]     = gr[2 * (WS_HS + k)] * wb;
            w->tail[2 * k + 1] = gr[2 * (WS_HS + k) + 1] * wb;
        }
    }
    if (!w->primed) {                          /* first grain: no overlap partner, use it as it is */
        static float g0[WS_HS * 2];
        if (!rs) track_read_stereo(t, (int64_t)start, WS_HS, g0);
        else read_stereo_rs(t, start, pitch, WS_HS, g0);
        memcpy(w->out, g0, sizeof g0);
    }
    w->first = !w->primed;
    w->pp_start = w->primed ? w->prev_start : start; w->pp_pitch = w->primed ? w->cur_pitch : pitch;
    w->prev_start = start; w->cur_pitch = pitch;
    w->primed = 1;
    double base = w->in_pos;
    w->in_pos += WS_HS * speed;
    if (d->loop_on && w->in_pos >= d->loop_end && !(d->kr && d->kr->no_wrap)) {
        double len = d->loop_end - d->loop_start;
        atomic_fetch_add(&d->jumps, 1);
        w->in_pos -= len;
        w->prev_start -= (int64_t)llround(len);
        w->pp_start -= (int64_t)llround(len);
    }
    w->out_avail = WS_HS; w->out_read = 0;
    return base;
}

/* The source position being heard at the next output sample: the two overlapping grains'
 * read positions, weighted by their windows. Not the nominal in_pos: the search moves each
 * grain up to WS_TOL (8.7 ms) from it, and inside a grain the audio runs at the grain's
 * pitch rate, not at the tempo. Continuous across steps (k = 0 of a step weighs only the
 * grain that k = WS_HS of the previous step ended on). */
#define WS_OFF_SEC 0.5
static double ws_heard(const Wsola *w) {
    int k = w->out_read;
    double cur = w->prev_start + k * w->cur_pitch;
    if (w->first || k >= WS_HS) return cur;
    double g = g_win[k];
    return g * cur + (1 - g) * (w->pp_start + (WS_HS + k) * w->pp_pitch);
}

/* Leaving WSOLA (key lock off, a pause, the brake, a spin, a jog touch, or a restart of it): carry on from the
 * position that was being heard, not the smoothed report, so nothing steps. Only when
 * nothing else moved pos meanwhile (a jump wins). */
static void ws_settle(Deck *d) {
    if (d->ws_heard_set && d->pos == d->ws_pos_out) {
        double np = d->ws_heard < 0 ? 0 : d->ws_heard;
        if (d->mj_follow) d->mj_target += np - d->pos;   /* a held platter keeps its place */
        d->pos = np;
    }
    d->ws_heard_set = 0;
}

/* one sub-block of the key lock / key shift out of WSOLA, and the position it stands at */
static void ws_block(Deck *d, float *o, int n, double speed, double pitch) {
    if (!d->ws_active) { ws_settle(d); ws_reset(&d->ws, d->pos); d->ws_active = 1; }   /* (restarted: from what was heard) */
    for (int i = 0; i < n; i++) {
        if (d->ws.out_read >= d->ws.out_avail) ws_step(d, speed, pitch);
        o[2 * i]     = d->ws.out[2 * d->ws.out_read];
        o[2 * i + 1] = d->ws.out[2 * d->ws.out_read + 1];
        d->ws.out_read++;
    }
    /* reported position: the nominal one plus the smoothed offset of what is heard. The
     * offset is the WSOLA search's grain placement (up to WS_TOL either way) and, with the
     * tempo or key moved, a sawtooth of up to a few ms per grain; the sync PLL and the beat
     * phase should follow its mean, not chase the sawtooth. */
    double nom = d->ws.in_pos - (d->ws.out_avail - d->ws.out_read) * speed, h = ws_heard(&d->ws);
    d->ws.off_s += (h - nom - d->ws.off_s) * (1.0 - exp(-n / (WS_OFF_SEC * g_eng.rate)));
    d->pos = nom + d->ws.off_s;
    d->ws_heard = h; d->ws_heard_set = 1;
    if (d->pos < 0) d->pos = 0;
    d->ws_pos_out = d->pos;
}

/* ---- key engine: RUBBER BAND or CLASSIC (WSOLA) ---------------------------
 * The shifter (keyrb.c) reads about 60 ms ahead, so it cannot start at once. Whatever
 * needs a start (PLAY, a cue, a jump, a loop moved under what was already read) plays on
 * CLASSIC, or on the plain track if that was playing, for the ~30 ms the shifter takes to
 * warm up, a block at a time (key_pump()), then crossfades to it. At pitch 1 the plain
 * track plays and the shifter rests. */
enum { KA_OLD, KA_DRY, KA_RB };                   /* this sub-block: CLASSIC (as its own rules say), the plain track, the shifter */
#define KR_ON  3e-4                                /* pitch off by more than this (half a cent): shift */
#define KR_OFF_AT 1e-4                             /* ... by less than this for half a second: back to the plain track */

static double ws_nominal(const Deck *d) { return d->ws_active ? d->ws.in_pos - (d->ws.out_avail - d->ws.out_read) * d->kr->speed : d->pos; }

/* KR_FADE: mix n frames of the cover into the shifter's o, from fade on; the cover moves along */
static void key_cover(Deck *d, float *o, int n, double speed, double pitch) {
    KeyRb *k = d->kr;
    float c[SUB * 2];
    if (k->cover_ws) { d->ws_active = 1; ws_block(d, c, n, speed, pitch); }   /* (KEY LOCK clears it: no restart in mid-fade) */
    else kr_plain(d, &k->cv_pos, speed, c, n);
    for (int i = 0; i < n; i++) {
        float g = 0.5f - 0.5f * cosf((float)M_PI * (k->fade + i + 1) / KR_XF);
        if (k->fade + i >= KR_XF) g = 1;
        o[2 * i] = c[2 * i] + (o[2 * i] - c[2 * i]) * g; o[2 * i + 1] = c[2 * i + 1] + (o[2 * i + 1] - c[2 * i + 1]) * g;
    }
    k->fade += n;
}

/* A tail: what was playing goes on for KR_XF frames under what takes over, fading out. It
 * never turns back at the loop's end (a loop can be set with the playhead already past it).
 * A tail still playing is part of what was heard: it fades out inside the new one. */
static int tail_open(KeyRb *k, float *old) {
    int n = k->tail_n;
    memcpy(old, k->tail + 2 * (KR_XF - n), sizeof(float) * 2 * n);
    k->no_wrap = 1;
    return n;
}
static inline float tail_gain(int left) { return 0.5f + 0.5f * cosf((float)M_PI * (KR_XF - left + 1) / KR_XF); }
static void tail_close(KeyRb *k, const float *old, int n) {
    for (int i = 0; i < n; i++) {
        float g = tail_gain(n - i), *q = k->tail + 2 * i;
        q[0] += (old[2 * i] - q[0]) * g; q[1] += (old[2 * i + 1] - q[1]) * g;
    }
    k->no_wrap = 0; k->tail_n = KR_XF;
}

/* Leaving the shifter: the next frames as they would have been played, kept to fade out
 * under what takes over. Left in the middle of its fade-in, the fade goes on in them, the
 * cover still running: cutting to the shifter alone would be a step. */
static void key_tail(Deck *d) {
    KeyRb *k = d->kr;
    float old[KR_XF * 2]; int old_n = tail_open(k, old);
    while (kr_level(k) < KR_XF) kr_block(k, d);
    kr_pull(k, d, k->tail, KR_XF);
    if (k->state == KR_FADE) {
        double pos = d->pos, pitch = k->lock ? k->shift : k->shift * k->speed;
        for (int i = 0; i < KR_XF && k->fade < KR_XF; i += SUB) key_cover(d, k->tail + 2 * i, SUB, k->speed, pitch < 0.25 ? 0.25 : pitch);
        d->pos = pos; d->ws_heard_set = 0;         /* (the cover only played into the tail) */
    }
    tail_close(k, old, old_n);
    d->ws_active = 0;
}

/* the same when CLASSIC takes over from the plain track: it goes on, at the speed it had, under CLASSIC's start */
static void key_tail_plain(Deck *d) {
    KeyRb *k = d->kr;
    float old[KR_XF * 2]; int old_n = tail_open(k, old);
    double pos = d->pos;
    for (int i = 0; i < KR_XF; i += SUB) kr_plain(d, &pos, k->was_speed, k->tail + 2 * i, SUB);
    tail_close(k, old, old_n);
}

/* and when the plain track takes over from CLASSIC (joined on where CLASSIC was heard: ws_settle()) */
static void key_tail_ws(Deck *d) {
    KeyRb *k = d->kr;
    float old[KR_XF * 2]; int old_n = tail_open(k, old), set = d->ws_heard_set;
    double pos = d->pos, heard = d->ws_heard, out = d->ws_pos_out;
    d->ws_active = 1;                              /* (KEY LOCK cleared it) */
    for (int i = 0; i < KR_XF; i += SUB) ws_block(d, k->tail + 2 * i, SUB, k->was_speed, k->was_pitch);
    d->pos = pos; d->ws_heard = heard; d->ws_pos_out = out; d->ws_heard_set = set;
    d->ws_active = 0;
    tail_close(k, old, old_n);
}

static int key_plan(Deck *d, double speed, int ks, int n) {
    KeyRb *k = d->kr;
    if (!k) return KA_OLD;
    int cont = k->cont && d->pos == k->pos_out && d->load_seq == k->load_seq;   /* playing on from the last block, nothing moved it */
    if (!cont) k->tail_n = 0;
    if (g_eng.key_classic) {
        if (k->state >= KR_FADE) { if (cont) key_tail(d); d->ws_active = 0; }
        else if (cont && (d->keylock || ks) && (k->state == KR_DRY || (k->state == KR_WARM && !k->cover_ws))) key_tail_plain(d);
        k->state = KR_OFF;
        return KA_OLD;
    }
    double sh = ks ? exp2(ks / 12.0) : 1.0, r = !d->keylock ? sh : speed > 0 ? sh / speed : 1e9, u = fabs(r - 1);
    int fits = speed > KR_MIN && speed < KR_MAX && r > KR_MIN && r < KR_MAX;
    if (fits) { k->speed = speed; k->shift = sh; k->lock = d->keylock; }   /* (else its tail below still plays as it was: never at speed 0) */
    k->unity = u < KR_OFF_AT ? k->unity + n : 0;
    if (!cont) {
        if (k->state >= KR_FADE) d->ws_active = 0;
        k->state = KR_OFF;
        if (u < KR_ON) k->state = KR_DRY;
    }
    switch (k->state) {
    case KR_OFF:
        if (u < KR_OFF_AT) k->state = KR_DRY;
        else if (fits) { k->cover_ws = 1; kr_begin(k, d, ws_nominal(d)); k->state = KR_WARM; }
        break;
    case KR_DRY:
        if (u <= KR_ON) break;
        if (fits) { k->cover_ws = 0; kr_begin(k, d, d->pos); k->state = KR_WARM; }
        else { if (cont) key_tail_plain(d); k->state = KR_OFF; }
        break;
    case KR_WARM:
        if (!fits) { if (!k->cover_ws && cont) key_tail_plain(d); k->state = KR_OFF; }
        else if (u < KR_OFF_AT) k->state = KR_DRY;
        else if (!kr_loop_ok(k, d)) kr_begin(k, d, ws_nominal(d));
        else if (kr_ready(k)) {
            const KeyRb *o = g_eng.deck[!d->id].kr;   /* keep the two decks' blocks out of the same sub-block */
            int ph = o && o->state >= KR_FADE ? (kr_level(k) - kr_level(o) + o->reserve) & 511 : 256;
            k->reserve = ph < 128 || ph > 384 ? 256 : 0;
            k->cv_pos = d->pos; k->fade = 0; k->state = KR_FADE;
            kr_start(k, k->cover_ws ? ws_nominal(d) : d->pos);
        }
        break;
    default:
        if (!fits) { key_tail(d); k->state = KR_OFF; }
        else if (!kr_loop_ok(k, d)) { key_tail(d); k->cover_ws = 1; kr_begin(k, d, d->pos); k->state = KR_WARM; }
        else if (k->state == KR_RUN && k->unity > g_eng.rate / 2) { key_tail(d); k->state = KR_DRY; }
    }
    if (k->state >= KR_FADE) return KA_RB;
    int dry = k->state == KR_DRY || (k->state == KR_WARM && !k->cover_ws);
    if (cont && k->was_ws) {
        if (dry) key_tail_ws(d);
        else d->ws_active = 1;                     /* (KEY LOCK cleared it: CLASSIC goes on, no restart) */
    } else if (cont && dry && (d->keylock || ks) && d->loop_on && d->pos >= d->loop_end && k->tail_n < KR_XF)
        key_tail_plain(d);                         /* a loop set behind the playhead: the jump back */
    return dry ? KA_DRY : KA_OLD;
}

/* a sub-block out of the shifter, fading in from its cover at first; the position is the heard one */
static void key_block(Deck *d, float *o, int n, double speed, double pitch) {
    KeyRb *k = d->kr;
    double u0, w0 = kr_heard(k, &u0), u1, w1;
    kr_pull(k, d, o, n);
    if (k->state == KR_FADE) {
        key_cover(d, o, n, speed, pitch);
        if (k->fade >= KR_XF) k->state = KR_RUN;
    }
    d->ws_active = 1; d->ws_heard_set = 0;         /* (leaving for the platter, brake...: joined on as from WSOLA) */
    w1 = kr_heard(k, &u1);
    if (fabs((u1 - w1) - (u0 - w0)) > 0.5) atomic_fetch_add(&d->jumps, 1);   /* a loop wrap was heard */
    d->pos = w1 < 0 ? 0 : w1;
}

/* once per sub-block, after both decks: the decks warming up get one block of the shifter
 * per 128 frames between them, and none in a sub-block where one was already made */
static void key_pump(int n, unsigned made) {
    static int credit, turn;
    if ((credit += n) > 256) credit = 256;
    if (made || credit < 128) return;
    for (int i = 0; i < 2; i++) {
        Deck *d = &g_eng.deck[(turn + i) & 1];
        if (!d->kr || !d->playing || !d->kr->cont || d->kr->state != KR_WARM || kr_ready(d->kr)) continue;
        kr_block(d->kr, d); credit -= 128; turn = !d->id;
        return;
    }
}
static unsigned key_made(void) { return (g_eng.deck[0].kr ? g_eng.deck[0].kr->n_blocks : 0) + (g_eng.deck[1].kr ? g_eng.deck[1].kr->n_blocks : 0); }

/* ---- one deck, one sub-block ------------------------------------------- */

#define PRE_QUIET 0.02f                            /* (-34 dBFS) */
static void deck_render(Deck *d, float *o, int n) {
    memset(o, 0, sizeof(float) * 2 * n);
    Track *t = d->track;
    if (!t || atomic_load_explicit(&t->frames_ready, memory_order_acquire) == 0) {
        atomic_store_explicit(&d->mj_ticks, 0, memory_order_relaxed);   /* nothing to turn yet: drop wheel ticks */
        return;
    }
    int64_t total = total_frames(t);
    int done = atomic_load_explicit(&t->decode_state, memory_order_acquire) == 1;

    /* backspin: the platter is flicked backwards (0.06 s), then slows to a
     * stop with friction (1.4 s in all) and the deck pauses there */
    int req = atomic_load_explicit(&d->spin_req, memory_order_relaxed);
    if (req != d->spin_seen) {
        d->spin_seen = req;
        if (d->playing) {
            if (d->brake) d->brake_cut = 1;               /* from the brake's fade: ramp up from its gain */
            d->spin = 1; d->spin_t = 0; d->spin_v0 = d->cur_speed > 0 ? (float)d->cur_speed : 1.f;
        }
    }
    if (d->spin && !d->playing) d->spin = 0;              /* PLAY pressed during the spin */
    if (d->brake && (!d->playing || d->spin)) d->brake = 0;   /* CUE, load, track end, backspin: no brake */
    float brake_tail = -1.f;                              /* gain the brake had reached when the jog took over */
    float cut_g = -1.f;                                   /* PLAY cancelled a brake: ramp from its gain to 1 */
    if (d->brake_cut) { d->brake_cut = 0; if (d->playing && !d->brake) cut_g = d->brake_gain; }   /* PLAY or backspin out of a brake */
    if (d->brake && d->mj_touch) { d->brake = 0; brake_tail = d->brake_gain; }   /* the platter touched: the jog takes over */

    /* MIDI jog: touched platter, or a paused deck being turned = platter mode
     * (the playhead follows the wheel); a playing deck turned = nudge */
    int ticks = atomic_exchange_explicit(&d->mj_ticks, 0, memory_order_acq_rel);
    int msgs = atomic_exchange_explicit(&d->mj_msgs, 0, memory_order_relaxed);
    double sec = (double)n / g_eng.rate;
    /* the wheel's speed over the last ~70 ms, for the release coast: 5 ms buckets */
    d->mj_hist[d->mj_hist_i] += ticks; d->mj_hist_m[d->mj_hist_i] += msgs;
    for (d->mj_hist_t += sec; d->mj_hist_t >= JOG_COAST_BUCKET; d->mj_hist_t -= JOG_COAST_BUCKET) {
        d->mj_hist_i = (d->mj_hist_i + 1) & 15; d->mj_hist[d->mj_hist_i] = 0; d->mj_hist_m[d->mj_hist_i] = 0;
    }
    int touch = d->mj_touch, released = d->mj_touch_was && !touch;
    d->mj_touch_was = touch;
    if (touch || ticks) d->mj_idle = 0;
    if (d->spin) { ticks = 0; d->mj_follow = 0; coast_end(d, JR_SPIN); }
    else if (touch || (!d->playing && (ticks || d->mj_follow))) {
        if (!d->mj_follow) {
            d->mj_follow = 1; d->mj_target = d->pos;
            d->mj_speed = d->playing ? d->cur_speed : 0;
            d->mj_gain = !d->playing || d->pre > 0 ? 0.f : brake_tail >= 0 ? brake_tail : 1.f;   /* no level blip out of the brake's fade */
        }
        if (d->mj_coast && (touch || !d->mj_coast_p)) { coast_end(d, touch ? JR_RETOUCH : JR_TRACK_END); d->mj_target = d->pos; }   /* caught again (or stopped) mid-coast: hold from here */
        if (d->mj_coast) ticks = 0;                       /* paused coast, not touched: the spin is the coast's (the UI drops these too) */
        d->mj_target += ticks * JOG_SEC_PER_TICK * t->rate;
        if (d->mj_target < 0) d->mj_target = 0;
        if (d->mj_target > total - 1) d->mj_target = (double)(total - 1);
        ticks = 0;
    }
    if (released) {
        /* let go: Mixxx's rate = ticks in the last 70 ms / 0.07 s / 400 ticks/s; a playing deck coasts */
        int sum = 0, nmsg = 0;
        const int nb = (int)(JOG_COAST_WINDOW / JOG_COAST_BUCKET + 0.5) - 1;   /* full buckets before the current one */
        for (int k = 0; k <= nb; k++) { sum += d->mj_hist[(d->mj_hist_i - k) & 15]; nmsg += d->mj_hist_m[(d->mj_hist_i - k) & 15]; }
        double win = nb * JOG_COAST_BUCKET + d->mj_hist_t;
        double v0 = sum * JOG_SEC_PER_TICK * t->rate / (win * g_eng.rate);
        int why = !d->mj_follow ? JD_NOFOLLOW : d->brake ? JD_BRAKE : fabs(v0) < JOG_COAST_MIN ? JD_SLOW : d->playing ? JD_COAST : JD_PCOAST;
        if (why == JD_COAST || why == JD_PCOAST) {
            d->mj_coast = 1; d->mj_coast_p = why == JD_PCOAST; d->mj_coast_t = 0;
            d->mj_coast_v0 = v0 > JOG_COAST_MAX ? JOG_COAST_MAX : v0 < -JOG_COAST_MAX ? -JOG_COAST_MAX : v0;
        }
        if (g_jogdiag) { JogEv e = { JE_RELEASE, (unsigned char)d->id, (unsigned char)why, (unsigned char)d->playing, sum, nmsg, (float)v0, (float)win, 0, 0 }; je_push(&e); }
    }
    if (d->mj_coast && !d->mj_coast_p && !d->playing) { coast_end(d, JR_TRACK_END); d->mj_target = d->pos; }   /* stopped (track end): come to rest here */
    if (d->mj_follow && !touch) {
        /* safety net: platter mode always ends, whatever kept it going */
        d->mj_idle += sec;
        if (d->mj_idle > JOG_IDLE_CAP_SEC) {
            coast_end(d, JR_IDLE); d->mj_target = d->pos;
            if (d->playing) d->mj_follow = 0;             /* back to normal play, joined on through mj_dc */
            else if (d->mj_idle > JOG_IDLE_CAP_SEC + 0.5) d->mj_speed = 0;   /* paused: still settling? stop, the caught-up exit below ends it */
        }
    }
    if (d->playing && !d->mj_follow) d->mj_vel += (ticks / sec - d->mj_vel) * (1.f - expf(-(float)(sec / JOG_BEND_SEC)));
    else d->mj_vel = 0;

    if (d->pre > 0) {                                 /* waiting to start: a backspin stops the deck, a touched platter ends the wait */
        if (d->spin) { d->spin = 0; d->playing = 0; atomic_fetch_add(&d->jumps, 1); }
        if (!d->playing || d->mj_follow) d->pre = 0;
    }
    float j = d->jog, aj = fabsf(j);
    int scrub = !d->playing && aj > 0.10f && !d->mj_follow;
    if (!d->playing && !scrub && !d->mj_follow) { ws_settle(d); d->ws_active = 0; d->cur_speed = 0; d->ks_path = 0; if (d->kr) d->kr->cont = d->kr->tail_n = 0; return; }

    int was_ws = d->ws_active;                        /* the previous block came out of WSOLA (key lock / key shift) */
    double speed, sstep = 0; float gain = 1.f, fgain = -1.f;   /* fgain: platter gain, ramped per sample below */
    float bg0 = -1.f, bg1 = 1.f;                      /* brake: output gain at the block's start / end */
    int was_follow = d->mj_was;
    int pf_end = 0;                                   /* paused platter came to rest: this block fades out, then it ends */
    if (d->spin) {
        const float T = 1.4f, A = 0.06f, V = 3.0f;
        float t = d->spin_t;
        if (t < A) speed = d->spin_v0 + (-V - d->spin_v0) * (t / A);
        else { float u = (t - A) / (T - A); speed = -V * powf(1 - (u > 1 ? 1 : u), 1.6f); gain = u > 0.66f ? (1 - u) * 3 : 1; }
        gain *= 1.f / (1.f + (float)fabs(speed) / 4.f) * 1.3f;
        d->spin_t += (float)n / g_eng.rate;
        if (d->spin_t >= T) {
            d->spin = 0; d->playing = 0; d->cue_preview = 0; d->ws_active = 0; d->cur_speed = 0;
            atomic_fetch_add(&d->jumps, 1);
            if (d->kr) d->kr->cont = 0;
            return;
        }
    } else if (d->brake) {
        /* a turntable powering off: speed v0 * (1 - u)^1.3, a little quicker
         * than linear at first; resampled, so the pitch falls with it. The last
         * 15 % fades out, so the frozen waveform never ends in a click. */
        const float P = 1.3f;
        float u0 = d->brake_t / d->brake_len;
        d->brake_t += (float)n / g_eng.rate;
        float u1 = d->brake_t / d->brake_len;
        if (u0 >= 1.f) {
            d->brake = 0; d->playing = 0; d->cue_preview = 0; d->ws_active = 0; d->cur_speed = 0; d->mj_vel = 0;
            atomic_fetch_add(&d->jumps, 1);
            if (d->kr) d->kr->cont = 0;
            return;
        }
        if (u1 > 1.f) u1 = 1.f;
        double s0 = d->brake_v0 * pow(1.0 - u0, P), s1 = d->brake_v0 * pow(1.0 - u1, P);
        speed = s0; sstep = (s1 - s0) / n;
        bg0 = (1.f - u0) / 0.15f; if (bg0 > 1) bg0 = 1;
        bg1 = (1.f - u1) / 0.15f; if (bg1 > 1) bg1 = 1;
        d->brake_gain = bg1;
    } else if (d->mj_follow) {
        /* err: the loop wrap moves mj_target with the playhead, so it is the distance still to go */
        double play = (1 + d->tempo) * d->pll, err = d->mj_target - d->pos, want;
        if (!touch && d->mj_coast && d->mj_coast_p) {     /* paused deck flicked: spin down to a stop */
            d->mj_coast_t += sec;
            want = d->mj_coast_v0 * exp(-d->mj_coast_t / JOG_PCOAST_TAU_SEC);
        } else if (touch || !d->playing) {
            want = err / (JOG_FOLLOW_SEC * g_eng.rate);
            if (want > JOG_MAX_SPEED) want = JOG_MAX_SPEED; if (want < -JOG_MAX_SPEED) want = -JOG_MAX_SPEED;
        } else if (d->mj_coast) {                         /* flicked: slow back down (or up) to play speed */
            d->mj_coast_t += sec;
            want = play + (d->mj_coast_v0 - play) * exp(-d->mj_coast_t / JOG_COAST_TAU_SEC);
        } else want = play;                               /* released on a playing deck: spin back up */
        d->mj_speed += (want - d->mj_speed) * (1.0 - exp(-sec / JOG_INERTIA_SEC));
        if (!touch && !d->playing && fabs(err) < 0.5 && fabs(d->mj_speed) < 0.01)
            pf_end = 1;                                   /* caught up: fade the (nearly still) platter out over this block, then paused and silent */
        if (d->mj_coast && d->mj_coast_p) {
            /* almost still (or the time cap): the paused follow settles it here and ends silent (caught-up exit) */
            d->mj_target = d->pos;
            if (fabs(d->mj_speed) < JOG_PCOAST_END || d->mj_coast_t > JOG_COAST_MAX_SEC) {
                coast_end(d, fabs(d->mj_speed) < JOG_PCOAST_END ? JR_CONVERGED : JR_CAP);
                d->mj_target = d->pos + d->mj_speed * JOG_FOLLOW_SEC * g_eng.rate;   /* no pull back */
            }
        } else if (d->mj_coast) {
            d->mj_target = d->pos;                        /* a touch or a stop takes over from where it is */
            /* near play speed (or the time cap): the release glide below takes it the rest of the way */
            if (fabs(d->mj_speed - play) < JOG_COAST_END) coast_end(d, JR_CONVERGED);
            else if (d->mj_coast_t > JOG_COAST_MAX_SEC) coast_end(d, JR_CAP);
        } else if (!touch && d->playing && fabs(d->mj_speed - play) < 0.02) d->mj_follow = 0;   /* back to normal */
        speed = d->mj_speed;
        float as = (float)fabs(speed);
        fgain = pf_end ? 0.f : (as < 0.05f ? as / 0.05f : 1.f) / (1.f + as / 6.f);  /* a still platter is silent, not a DC step */
    } else if (scrub) {
        float m = (aj - 0.10f) / 0.90f;
        speed = copysign(0.12 + 2.0 * m * m + 14.0 * m * m * m * m, j);
        gain = 1.f / (1.f + (float)fabs(speed) / 3.f);
    } else {
        double bend = aj > 0.06f ? 1 + copysign(pow((aj - 0.06) / 0.94, 1.6), j) * 0.10 : 1;
        double jb = d->mj_vel * JOG_BEND_PER_TPS;
        if (jb > JOG_BEND_MAX) jb = JOG_BEND_MAX; if (jb < -JOG_BEND_MAX) jb = -JOG_BEND_MAX;
        speed = (1 + d->tempo) * bend * d->pll * (1 + jb);
    }
    if (d->pre > 0) {                                 /* quantized PLAY waits for 0:00 (play_align_apply) */
        double left = d->pre - speed * n;
        int m = left > 0 ? n : (int)(d->pre / speed + 0.5);   /* silent frames in this sub-block */
        d->pre = left > 0 ? left : 0;
        d->ws_active = 0; d->ws_heard_set = 0; d->ks_path = 0; d->cur_speed = 0;
        for (int ch = 0; ch < 2; ch++) d->mj_last[ch] = d->mj_last2[ch] = d->mj_dc[ch] = 0;
        if (d->kr) d->kr->cont = d->kr->tail_n = 0;
        /* a track that starts in silence needs no de-click, so its first attack stays whole */
        if (d->pre == 0) d->declick = fabsf(track_sample(t, 0, 0)) < PRE_QUIET && fabsf(track_sample(t, 0, 1)) < PRE_QUIET ? 1.f : 0.f;
        if (m >= n) return;
        o += 2 * m; n -= m;                           /* the rest of it plays from exactly 0 */
        was_ws = 0;
    }
    d->cur_speed = speed;

    /* Key shift: WSOLA with the grains read faster / slower by 2^(shift/12).
     * Key lock on: only the shift moves the pitch. Key lock off: the pitch
     * follows the tempo as on vinyl and the shift adds to it (as in Mixxx), so
     * a shift never changes the tempo and the KEY LOCK button keeps its meaning.
     * Going in is seamless (the first grain is read from the same place at the
     * same rate as the resampler did), coming back out would not be: so with
     * key lock off, once shifted, the deck stays on WSOLA (pitch = speed is
     * plain resampling there) until it stops or something bypasses WSOLA. */
    int ks = d->key_shift;
    int ks_path = 0;
    int plain = !scrub && !d->spin && !d->brake && !d->mj_follow;   /* (the brake drops the pitch) */
    int ka = plain ? key_plan(d, speed, ks, n) : KA_OLD;
    if (!plain && d->kr && d->kr->state >= KR_FADE && d->kr->cont && d->pos == d->kr->pos_out) { key_tail(d); d->kr->state = KR_OFF; }   /* brake, platter, backspin */
    int tailed = d->kr && d->kr->tail_n > 0, tail_new = tailed && d->kr->tail_n == KR_XF;
    if (ka == KA_RB) {
        double pitch = ks ? exp2(ks / 12.0) : 1.0;
        if (!d->keylock) { pitch *= speed; ks_path = 1; }
        key_block(d, o, n, speed, pitch < 0.25 ? 0.25 : pitch);
        if (done && d->pos >= total) { d->playing = 0; d->cue_preview = 0; d->pos = (double)total; d->ws_active = 0; d->cur_speed = 0; atomic_fetch_add(&d->jumps, 1); }
    } else if (ka == KA_DRY && d->keylock) {              /* key lock with nothing to lock: the track itself, position kept to the fraction */
        ws_settle(d);
        d->ws_active = 0;
        if (kr_plain(d, &d->pos, speed, o, n)) atomic_fetch_add(&d->jumps, 1);
        if (done && d->pos >= total) { d->playing = 0; d->cue_preview = 0; d->pos = (double)total; d->cur_speed = 0; atomic_fetch_add(&d->jumps, 1); }
    } else if (ka == KA_OLD && (d->keylock || ks || d->ks_path) && plain) {
        double pitch = ks ? exp2(ks / 12.0) : 1.0;
        if (!d->keylock) { pitch *= speed; ks_path = 1; }
        if (!d->keylock && fabs(speed) < 0.01) {
            /* key lock off and the deck (almost) standing still (tempo -100 %):
             * a record that does not turn makes no sound. WSOLA would keep
             * repeating one grain at the 0.25 pitch floor. Silence; the step
             * down fades through mj_dc, and coming back fades in (declick) */
            ws_settle(d);
            d->ws_active = 0; d->ks_still = 1;
            d->pos += speed * n;
            if (d->pos < 0) d->pos = 0;
            goto ws_done;
        }
        if (pitch < 0.25) pitch = 0.25;
        if (d->ks_still) { d->ks_still = 0; d->declick = 0; }   /* moving again after a standstill: fade in */
        ws_block(d, o, n, speed, pitch);
        if (d->kr) d->kr->was_pitch = pitch;
        if (done && d->ws.in_pos >= total) { d->playing = 0; d->cue_preview = 0; d->pos = (double)total; d->ws_active = 0; d->cur_speed = 0; atomic_fetch_add(&d->jumps, 1); }
    ws_done:;
    } else {
        ws_settle(d);
        d->ws_active = 0;
        int64_t ready = atomic_load_explicit(&t->frames_ready, memory_order_acquire);
        for (int i = 0; i < n; i++) {
            double p = d->pos;
            int64_t ip = (int64_t)floor(p);
            float fr = (float)(p - ip);
            if (ip >= 1 && ip + 2 < ready && ((ip - 1) >> CHUNK_SHIFT) == ((ip + 2) >> CHUNK_SHIFT)) {
                const int16_t *c = t->chunk[ip >> CHUNK_SHIFT] + (((ip - 1) & CHUNK_MASK) << 1);
                const float sc = 1.0f / 32768.0f;
                for (int ch = 0; ch < 2; ch++) {
                    float y0 = c[ch] * sc, y1 = c[2 + ch] * sc, y2 = c[4 + ch] * sc, y3 = c[6 + ch] * sc;
                    float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
                    float b = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3;
                    float cc = -0.5f * y0 + 0.5f * y2;
                    o[2 * i + ch] = (((a * fr + b) * fr + cc) * fr + y1) * gain;
                }
                goto advance;
            }
            for (int ch = 0; ch < 2; ch++) {
                float y0 = track_sample(t, ip - 1, ch), y1 = track_sample(t, ip, ch);
                float y2 = track_sample(t, ip + 1, ch), y3 = track_sample(t, ip + 2, ch);
                float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
                float b = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3;
                float c = -0.5f * y0 + 0.5f * y2;
                o[2 * i + ch] = (((a * fr + b) * fr + c) * fr + y1) * gain;
            }
        advance:
            d->pos += speed;
            speed += sstep;
            if (d->loop_on && speed > 0 && d->pos >= d->loop_end) {
                double len = d->loop_end - d->loop_start;
                d->pos -= len;
                if (d->mj_follow) d->mj_target -= len;    /* the wheel's target wraps with the playhead */
                atomic_fetch_add(&d->jumps, 1);
            } else if (d->loop_on && d->mj_follow && p >= d->loop_start && d->pos < d->loop_start) {
                /* platter turned (or settling) back out of the loop's start: wrap to its end, as forwards */
                double len = d->loop_end - d->loop_start;
                d->pos += len; d->mj_target += len;
                atomic_fetch_add(&d->jumps, 1);
            }
            if (d->pos < 0) {
                d->pos = 0;
                if (d->mj_follow) { d->mj_speed = 0; coast_end(d, JR_TRACK_START); if (d->mj_target < 0) d->mj_target = 0; continue; }   /* platter: rest against the start */
                d->cur_speed = 0; break;
            }
            if (done && d->pos >= total) {
                d->pos = (double)total; d->playing = 0; d->cue_preview = 0; d->cur_speed = 0;
                if (d->mj_coast) { coast_end(d, JR_TRACK_END); d->mj_speed = 0; d->mj_target = d->pos; }   /* a spin runs off the end */
                atomic_fetch_add(&d->jumps, 1);
                break;
            }
        }
    }
    if (d->kr) {
        KeyRb *k = d->kr;
        if (tailed) for (int i = 0; i < n && k->tail_n > 0; i++, k->tail_n--) {   /* the shifter left: its last frames fade out */
            const float *q = k->tail + 2 * (KR_XF - k->tail_n);
            float g = tail_gain(k->tail_n);
            o[2 * i] += (q[0] - o[2 * i]) * g; o[2 * i + 1] += (q[1] - o[2 * i + 1]) * g;
        }
        if (plain && k->state == KR_WARM) { k->rd += n; k->nomu += speed * n; }
        k->was_ws = ka == KA_OLD && d->ws_active;
        k->was_speed = speed; k->cont = plain && d->playing; k->pos_out = d->pos; k->load_seq = d->load_seq;
    }
    if (cut_g >= 0 && cut_g < 1.f) {                      /* out of a cancelled brake's fade: 96 samples, like the de-click */
        for (int i = 0; i < n && i < 96; i++) { float g = cut_g + (1.f - cut_g) * (i + 1) / 96.f; o[2 * i] *= g; o[2 * i + 1] *= g; }
    }
    if (bg0 >= 0) {                                       /* brake fade, ramped per sample */
        float gs = (bg1 - bg0) / n;
        for (int i = 0; i < n; i++) { float g = bg0 + gs * (i + 1); o[2 * i] *= g; o[2 * i + 1] *= g; }
    }
    /* platter: gain ramped per sample, so slowing down / holding never steps */
    if (fgain >= 0) {
        float g0 = d->mj_gain, gs = (fgain - g0) / n;
        for (int i = 0; i < n; i++) { float g = g0 + gs * (i + 1); o[2 * i] *= g; o[2 * i + 1] *= g; }
        d->mj_gain = fgain;
        if (pf_end) { d->mj_follow = 0; d->ws_active = 0; d->cur_speed = 0; }   /* (the next block returns silent) */
    }
    /* switching between the platter and normal play (key lock) can't line up
     * sample for sample: carry the step over as a fading offset (~2 ms); the same when PLAY cancels a brake */
    /* the same when a backspin, brake or standstill takes a deck out of WSOLA
     * (a shifted key: the resampler's first sample is not where the grain was) */
    int ws_left = was_ws && !d->ws_active && !tail_new;
    /* the carry lands on where the old signal was heading (last sample + its last step), not on the
     * last sample itself: a repeated sample is a small click of its own */
    if (was_follow != (fgain >= 0) || cut_g >= 0 || ws_left) for (int ch = 0; ch < 2; ch++) {
        float step = d->mj_last[ch] - d->mj_last2[ch];
        if (step > JOG_DC_SLOPE_MAX) step = JOG_DC_SLOPE_MAX; if (step < -JOG_DC_SLOPE_MAX) step = -JOG_DC_SLOPE_MAX;
        d->mj_dc[ch] += d->mj_last[ch] + step - o[ch];
    }
    d->mj_was = fgain >= 0;
    d->ks_path = ks_path;
    if (fabsf(d->mj_dc[0]) > 1e-6f || fabsf(d->mj_dc[1]) > 1e-6f) {
        float k = expf(-1.f / (0.002f * g_eng.rate));
        for (int i = 0; i < n; i++) {
            o[2 * i] += d->mj_dc[0]; o[2 * i + 1] += d->mj_dc[1];
            d->mj_dc[0] *= k; d->mj_dc[1] *= k;
        }
    }
    d->mj_last2[0] = n > 1 ? o[2 * (n - 2)] : d->mj_last[0]; d->mj_last2[1] = n > 1 ? o[2 * (n - 2) + 1] : d->mj_last[1];
    d->mj_last[0] = o[2 * (n - 1)]; d->mj_last[1] = o[2 * (n - 1) + 1];
    /* de-click after jumps */
    if (d->declick < 1.f) {
        for (int i = 0; i < n; i++) {
            o[2 * i] *= d->declick; o[2 * i + 1] *= d->declick;
            d->declick += 1.f / 96.f; if (d->declick > 1.f) d->declick = 1.f;
        }
    }
}

/* ---- sync: follow the other deck's tempo, lock the phase ---------------- */

/* The playing deck leads: when the SYNC follower is more on air than its leader,
 * they swap roles, and the follower keeps its tempo to the bit. So nothing that
 * happens on a stopped or stopping deck (load, tempo, grid) moves the playing one.
 * Never swaps back by itself: equal decks stay as they are. Run before every
 * sync_update(), and by the UI thread (under engine_lock) before it looks at who
 * follows whom. on_air: 2 playing, 1 on its way out (brake, backspin), 0 stopped
 * or a CUE preview. */
static inline int on_air(const Deck *d) { return !d->playing || d->cue_preview ? 0 : d->brake || d->spin ? 1 : 2; }
static void sync_roles(void) {
    for (int k = 0; k < 2; k++) {
        Deck *d = &g_eng.deck[k], *o = &g_eng.deck[!k];
        if (d->sync && on_air(d) > on_air(o)) { d->sync = 0; d->pll = 1; o->sync = 1; return; }
    }
}

/* the tempo that puts d on lead's BPM (or half / double of it: mult), not clamped */
static double sync_tempo(const Deck *d, const Deck *lead, double *mult) {
    double r = lead->track->bpm * (1 + lead->tempo) / d->track->bpm, best = r;
    *mult = 1;
    if (fabs(r * 2 - 1) < fabs(best - 1)) { best = r * 2; *mult = 2; }
    if (fabs(r / 2 - 1) < fabs(best - 1)) { best = r / 2; *mult = 0.5; }
    return best - 1;
}

#define SYNC_EPS 1e-6                                     /* both decks at the range limit is in range, whatever the rounding */
static void sync_update(Deck *d, Deck *lead) {
    d->pll = 1.0;
    d->phase_err = 0;
    if (!d->sync) return;
    if (!analysed(d->track) || !analysed(lead->track)) return;
    double mult, tempo = sync_tempo(d, lead, &mult);
    d->tempo = tempo > d->range ? d->range : tempo < -d->range ? -d->range : tempo;
    if (fabs(tempo) > d->range + SYNC_EPS) return;        /* out of range: no common beat to lock to */
    if (mult != 1 || !d->playing || !lead->playing || d->loop_on || d->spin || lead->spin || d->brake || lead->brake || lead->mj_follow) return;   /* a scratched / coasting leader has no beat to follow */
    double e = deck_beat_phase(lead) - deck_beat_phase(d);
    e -= floor(e + 0.5);                                  /* -0.5 .. 0.5 beats */
    d->phase_err = (float)e;
    double c = e * 0.9;
    if (c > 0.03) c = 0.03; if (c < -0.03) c = -0.03;
    d->pll = 1 + c;
}

/* Quantized PLAY (Settings > Play button quantization), as in Mixxx: a deck that PLAY
 * just started plays at once, moved by the smallest amount (at most half a beat) so its
 * beat phase equals the playing deck's at that very sub-block. Half / double tempo:
 * the phases are compared on the finer of the two grids (the slower deck's beat lands
 * on one of the faster deck's beats). Tempos more than 8 % apart (after SYNC matched
 * them, if on): no move. A place before the start of the file: the deck waits in silence
 * (pre, counted down in deck_render()) and plays from 0:00, in time with the other deck.
 * Returns 1 when the deck was moved. */
#define PQ_MAX_TEMPO_DIFF 0.08
static int play_align_apply(Deck *d, const Deck *lead) {
    if (!g_eng.play_quant || !d->playing || d->loop_on || d->spin || d->brake || d->mj_follow || d->cue_preview) return 0;
    if (!lead->playing || lead->brake || lead->spin || lead->mj_follow || lead->mj_coast) return 0;
    if (!analysed(d->track) || !analysed(lead->track)) return 0;
    double lb = lead->track->bpm * (1 + lead->tempo), db = d->track->bpm * (1 + d->tempo);
    if (lb <= 0 || db <= 0) return 0;
    double r = lb / db, m = 1;                            /* m: lead beats per deck beat, 1, 2 or 1/2 */
    if (fabs(r / 2 - 1) < fabs(r / m - 1)) m = 2;
    if (fabs(r * 2 - 1) < fabs(r / m - 1)) m = 0.5;
    if (fabs(r / m - 1) > PQ_MAX_TEMPO_DIFF) return 0;
    double pl = deck_beat_phase(lead), pd = deck_beat_phase(d);
    double f = m >= 1 ? m : 1, g = m >= 1 ? 1 : 1 / m;   /* both phases in units of the finer grid */
    double e = pl * g - pd * f;
    e -= floor(e + 0.5);                                  /* -0.5 .. 0.5 of a fine beat */
    double bf = beat_frames(d), shift = e / f * bf, np = d->pos + shift;
    double pre = 0;
    if (np < 0) { pre = -np * m * db / lb; np = 0; }      /* before the start: wait as long as the other deck takes to get there */
    if (np >= total_frames(d->track) - 1) return 0;
    d->pos = np; d->mj_target = np; d->pre = pre;
    d->pq_wait = (float)(pre / (1 + d->tempo) / d->track->rate * 1000);
    d->ws_active = 0; d->ws_heard_set = 0;   /* WSOLA restarts from the aligned position */
    atomic_fetch_add(&d->jumps, 1);
    double fl = pl - floor(pl), fd = pd - floor(pd);
    d->pq_ms = (float)(shift / d->track->rate * 1000); d->pq_pl = (float)(fl > 0.9995 ? 0 : fl); d->pq_pd = (float)(fd > 0.9995 ? 0 : fd);
    d->pq_sync = d->sync;
    atomic_fetch_add(&d->pq_seq, 1);
    return 1;
}

/* ---- crossfader curves --------------------------------------------------
 * Every curve is smooth (no corners) so a fast cut never clicks:
 *   SMOOTH   equal power (sin/cos): constant loudness through the blend
 *   BLEND    straight linear fade: a gentle dip in the middle
 *   FULL     dipless: both decks at full until the centre, then a cosine
 *            fall-off -- long mixes with no volume hole
 *   SLOPE    both full for the outer thirds, an equal-power S in the middle
 *            third: transitions happen only around the centre
 *   CUT      scratch: the far deck opens within the last 4 % of travel,
 *            through a tiny raised-cosine so it still never clicks */
const char *XCURVE_NAMES[NXCURVES] = { "SMOOTH", "BLEND", "FULL", "SLOPE", "CUT" };

static float ramp_cos(float t) {           /* 0..1 -> 0..1, zero slope at both ends */
    if (t <= 0) return 0; if (t >= 1) return 1;
    return 0.5f - 0.5f * cosf((float)M_PI * t);
}
void xfade_gains(int c, float x, float *a, float *b) {
    if (x < 0) x = 0; if (x > 1) x = 1;
    switch (c) {
    case 1: *a = 1 - x; *b = x; break;
    case 2: *a = x <= .5f ? 1 : cosf((x - .5f) * (float)M_PI);
            *b = x >= .5f ? 1 : cosf((.5f - x) * (float)M_PI); break;
    case 3: {
        float t = (x - 1.f / 3) * 3; if (t < 0) t = 0; if (t > 1) t = 1;
        float s = ramp_cos(t);
        *a = cosf(s * (float)M_PI / 2); *b = sinf(s * (float)M_PI / 2); break;
    }
    case 4: *a = 1 - ramp_cos((x - 0.96f) / 0.04f); *b = ramp_cos(x / 0.04f); break;
    default: *a = cosf(x * (float)M_PI / 2); *b = sinf(x * (float)M_PI / 2); break;
    }
    if (*a < 0) *a = 0; if (*b < 0) *b = 0;
}

/* ---- the whole signal path --------------------------------------------- */

void engine_render(float *out, int frames) {
    Uint64 t0 = SDL_GetPerformanceCounter();
    float db[SUB * 2];
    /* the fader is smoothed (~12 ms) and its gains ramped per sample, so
     * D-pad steps and fast cuts glide instead of stepping */
    float sa = 1.f - expf(-(float)SUB / (0.012f * g_eng.rate));
    float pa, pb; xfade_gains(g_eng.xcurve, g_eng.xf_s, &pa, &pb);
    float st_trim = 1.f - expf(-(float)SUB / (TRIM_SMOOTH_SEC * g_eng.rate));
    for (int off = 0; off < frames; off += SUB) {
        int n = frames - off < SUB ? frames - off : SUB;
        g_eng.xf_s += (g_eng.xfade - g_eng.xf_s) * sa;
        if (fabsf(g_eng.xfade - g_eng.xf_s) < 1e-4f) g_eng.xf_s = g_eng.xfade;
        float na, nb; xfade_gains(g_eng.xcurve, g_eng.xf_s, &na, &nb);
        float *o = out + off * 2, *q = g_cue + off * 2;
        memset(o, 0, sizeof(float) * 2 * n);
        memset(q, 0, sizeof(float) * 2 * n);
        sync_roles();
        sync_update(&g_eng.deck[0], &g_eng.deck[1]);
        sync_update(&g_eng.deck[1], &g_eng.deck[0]);
        if (g_eng.deck[0].play_align && g_eng.deck[1].play_align)   /* both started together: no deck to line up with */
            g_eng.deck[0].play_align = g_eng.deck[1].play_align = 0;
        for (int k = 0; k < 2; k++) {                   /* quantized PLAY: line up at the sub-block it starts in */
            Deck *d = &g_eng.deck[k];
            if (!d->play_align) continue;
            d->play_align = 0;
            if (play_align_apply(d, &g_eng.deck[!k])) sync_update(d, &g_eng.deck[!k]);   /* the PLL sees the aligned phase */
        }
        double phs[2];                                  /* beat phases at the sub-block start */
        for (int k = 0; k < 2; k++) phs[k] = deck_has_grid(&g_eng.deck[k]) ? deck_beat_phase(&g_eng.deck[k]) : -1e9;
        unsigned made = key_made();
        for (int k = 0; k < 2; k++) {
            Deck *d = &g_eng.deck[k];
            double ph0 = phs[k];
            deck_render(d, db, n);
            /* TRIM: first in the channel, so EQ, FX, the cue tap and the meter all follow it */
            float tg0 = d->trim_g, tt = trim_gain(d->trim), tg1 = tg0 + (tt - tg0) * st_trim;
            if (fabsf(tt - tg1) < 1e-4f) tg1 = tt;
            if (tg0 != 1.f || tg1 != 1.f) {                 /* exactly 0 dB: untouched */
                float ts = (tg1 - tg0) / n;
                for (int i = 0; i < n; i++) { float g = tg0 + ts * (i + 1); db[2 * i] *= g; db[2 * i + 1] *= g; }
            }
            d->trim_g = tg1;
            eq_run(d, db, n, g_eng.rate);                  /* deck -> EQ -> FX -> cue / fader */
            double bpm = deck_bpm(d);
            fx_process(&d->fx[0], g_eng.fx_type[k][0], d->fx_amt[0], db, n, bpm, ph0, g_eng.rate);
            fx_process(&d->fx[1], g_eng.fx_type[k][1], d->fx_amt[1], db, n, bpm, ph0, g_eng.rate);
            hpf_run(d, db, n, g_eng.rate);
            /* headphone cue: after the FX, before the channel fader */
            float pt = g_eng.pfl[k] ? 1.f : 0.f, pg = g_eng.pfl_g[k];
            if (pt > 0 || pg > 0) {
                float st = 1.f / (0.005f * g_eng.rate);
                for (int i = 0; i < n; i++) {
                    if (pg < pt) { pg += st; if (pg > pt) pg = pt; } else if (pg > pt) { pg -= st; if (pg < pt) pg = pt; }
                    q[2 * i] += db[2 * i] * pg; q[2 * i + 1] += db[2 * i + 1] * pg;
                }
                g_eng.pfl_g[k] = pg;
            }
            float g0 = d->volume * d->volume * (k == 0 ? pa : pb) * g_eng.master_gain;
            float g1 = d->volume * d->volume * (k == 0 ? na : nb) * g_eng.master_gain;
            float gs = (g1 - g0) / n, pk = 0;
            /* Beat FX: after the channel fader and crossfader, so an echo keeps ringing
             * when the fader comes down (echo out); not in the headphone cue */
            int bcut = atomic_load_explicit(&g_eng.bfx_cut, memory_order_acquire), cut = bcut != d->bfx_cut_seen;
            d->bfx_cut_seen = bcut;
            int bact = g_eng.bfx_on && (g_eng.bfx_route >> k & 1);
            if (!bact && !fx_beat_busy(&d->bfx)) {
                fx_beat_idle(&d->bfx);
                for (int i = 0; i < n; i++) {
                    float g = g0 + gs * (i + 1);
                    float v0 = db[2 * i] * g, v1 = db[2 * i + 1] * g;
                    o[2 * i] += v0; o[2 * i + 1] += v1;
                    float av = fabsf(v0) > fabsf(v1) ? fabsf(v0) : fabsf(v1); if (av > pk) pk = av;
                }
            } else {
                for (int i = 0; i < n; i++) { float g = g0 + gs * (i + 1); db[2 * i] *= g; db[2 * i + 1] *= g; }
                /* the deck's level for NOISE (it adds a sound of its own): fader x crossfader,
                 * and nothing on an empty deck (5 ms ramp) */
                float lt = d->track ? 1.f : 0.f, l0 = d->bfx_live, l1 = l0 + (lt - l0) * (float)n / (0.005f * g_eng.rate);
                if ((lt > l0 && l1 > lt) || (lt < l0 && l1 < lt)) l1 = lt;
                d->bfx_live = l1;
                int bb = g_eng.bfx_beat;
                fx_beat_process(&d->bfx, g_eng.bfx_type, bact, cut, g_eng.bfx_tails,
                                bb >= 0 && bb < NBFX_BEATS ? BFX_BEATS[bb] : 1.f, g_eng.bfx_level, g0 * l0, g1 * l1,
                                db, n, bpm, ph0, g_eng.rate);
                for (int i = 0; i < n; i++) {
                    float v0 = db[2 * i], v1 = db[2 * i + 1];
                    o[2 * i] += v0; o[2 * i + 1] += v1;
                    float av = fabsf(v0) > fabsf(v1) ? fabsf(v0) : fabsf(v1); if (av > pk) pk = av;
                }
            }
            if (pk > d->vu) d->vu = pk;
        }
        key_pump(n, key_made() - made);
        pa = na; pb = nb;
        /* grid editor preview + metronome */
        Track *et = g_eng.ed_track;
        if (et && g_eng.ed_playing) {
            int64_t total = total_frames(et);
            int done = atomic_load_explicit(&et->decode_state, memory_order_acquire) == 1;
            int grid = g_eng.ed_metro && analysed(et);
            double bf = grid ? 60.0 / et->bpm * et->rate : 1, fo = grid ? et->first_beat * et->rate : 0;
            static float cdec; if (cdec == 0) cdec = expf(-1.f / (0.012f * g_eng.rate));
            float mg = g_eng.master_gain * 0.75f;
            for (int i = 0; i < n; i++) {
                int64_t f = (int64_t)g_eng.ed_pos;
                if (f >= total) { if (done) g_eng.ed_playing = 0; break; }
                float l = track_sample(et, f, 0), r = track_sample(et, f, 1);
                if (grid) {
                    long k = (long)floor((f - fo) / bf);
                    if (k != g_eng.ed_last_beat) {
                        if (k == g_eng.ed_last_beat + 1 && f >= fo) {
                            g_eng.ed_ck_env = 1; g_eng.ed_ck_ph = 0;
                            g_eng.ed_ck_inc = (((k % 4) + 4) % 4 == 0 ? 1760.f : 1175.f) / g_eng.rate;
                        }
                        g_eng.ed_last_beat = k;
                    }
                }
                float ck = 0;
                if (g_eng.ed_ck_env > 1e-4f) {
                    ck = sinf(2 * (float)M_PI * g_eng.ed_ck_ph) * g_eng.ed_ck_env * 0.45f;
                    g_eng.ed_ck_ph += g_eng.ed_ck_inc; if (g_eng.ed_ck_ph >= 1) g_eng.ed_ck_ph -= 1;
                    g_eng.ed_ck_env *= cdec;
                }
                o[2 * i] += (l * 0.9f + ck) * mg; o[2 * i + 1] += (r * 0.9f + ck) * mg;
                g_eng.ed_pos += 1;
            }
        }
        sampler_render(o, n);                           /* one-shot samples: master only, not the cue bus */
        /* last in the chain: a limiter on the master, and one on the cue bus when there are
         * headphones. Both delay by 1.8 ms, so they stay aligned. lo, lc: limited; wo, wc: how
         * much of it plays (1 = ON, 0 = OFF, between = the 20 ms switch). OFF: a soft clip
         * above -2 dBFS, no delay */
        int lim = g_eng.limiter, hp = g_eng.out_mode != OUT_STEREO;
        float lo[SUB * 2], lc[SUB * 2], wo[SUB] = {0}, wc[SUB] = {0}, red, cred, mpk = 0;
        memcpy(lo, o, sizeof(float) * 2 * n);
        limiter_run(&g_lim, lo, wo, n, lim, g_eng.rate, &red);
        if (hp) { memcpy(lc, q, sizeof(float) * 2 * n); limiter_run(&g_lim_cue, lc, wc, n, lim, g_eng.rate, &cred); }
        for (int i = 0; i < n * 2; i++) o[i] = soft_clip(o[i]);     /* the OFF sound */
        /* cue output = cue bus blended with the master, at the headphone level.
         * With no deck cue on, the headphones simply play the master; pressing
         * any deck's cue switches to cue listening (blended by the cue / master
         * mix setting). The change glides over 20 ms, so it never clicks.
         * Limited, both parts are under the ceiling and their shares add up to 1,
         * so the blend is too: nothing has to clip it. */
        if (hp) {
            float mt = g_eng.pfl[0] || g_eng.pfl[1] || !g_eng.hp_auto ? g_eng.cue_mix : 1.f;
            float m = g_eng.hp_mix, lv = g_eng.cue_level, ms = 1.f / (0.02f * g_eng.rate);
            for (int i = 0; i < n; i++) {
                if (m < mt) { m += ms; if (m > mt) m = mt; } else if (m > mt) { m -= ms; if (m < mt) m = mt; }
                for (int j = 2 * i; j < 2 * i + 2; j++) {
                    float off = wc[i] < 1 ? soft_clip((q[j] * (1.f - m) + o[j] * m) * lv) : 0;
                    q[j] = lim_fade(off, (lc[j] * (1.f - m) + lo[j] * m) * lv, wc[i]);
                }
            }
            g_eng.hp_mix = m;
        }
        for (int i = 0; i < n * 2; i++) {
            o[i] = lim_fade(o[i], lo[i], wo[i >> 1]);
            if (fabsf(o[i]) > mpk) mpk = fabsf(o[i]);
        }
        if (mpk > g_eng.master_vu) g_eng.master_vu = mpk;
        if (red > g_eng.lim_red) g_eng.lim_red = red;
    }
    double dt = (double)(SDL_GetPerformanceCounter() - t0) / SDL_GetPerformanceFrequency();
    double blk = (double)frames / g_eng.rate;
    g_eng.cb_load = g_eng.cb_load * 0.95 + 0.05 * (dt / blk);

    /* publish positions for the display, seqlock style */
    atomic_fetch_add_explicit(&g_eng.ui_seq, 1, memory_order_acq_rel);
    for (int k = 0; k < 2; k++) {
        Deck *d = &g_eng.deck[k];
        d->ui_pos = d->pos;
        d->ui_speed = d->playing || fabs(d->cur_speed) > 0 ? d->cur_speed : 0;
    }
    g_eng.ed_ui_pos = g_eng.ed_pos;
    g_eng.ui_time = now_seconds();
    atomic_fetch_add_explicit(&g_eng.ui_seq, 1, memory_order_acq_rel);
}

/* the editor's display clock: same idea as the decks, speed is 1 or 0 */
double editor_display_pos(double now) {
    static double disp, last_now; static int last_j = -1;
    double p, ts; unsigned s0, s1; int tries = 0;
    do {
        s0 = atomic_load_explicit(&g_eng.ui_seq, memory_order_acquire);
        p = g_eng.ed_ui_pos; ts = g_eng.ui_time;
        s1 = atomic_load_explicit(&g_eng.ui_seq, memory_order_acquire);
    } while ((s0 != s1 || (s0 & 1)) && ++tries < 8);
    int j = atomic_load(&g_eng.ed_jumps);
    if (!g_eng.ed_playing || g_eng.offline || !g_eng.dev || j != last_j) {
        disp = g_eng.ed_playing && g_eng.dev && !g_eng.offline ? p : g_eng.ed_pos;
        last_j = j; last_now = now;
        return disp;
    }
    double age = now - ts; if (age < 0) age = 0; if (age > 0.25) age = 0.25;
    double est = p + g_eng.rate * age;
    double dt = now - last_now; last_now = now; if (dt < 0 || dt > 0.25) dt = 0;
    double pred = disp + g_eng.rate * dt, err = est - pred;
    disp = fabs(err) > g_eng.rate * 0.15 ? est : pred + err * 0.12;
    return disp;
}

/* ---- smooth display clock --------------------------------------------------
 * PulseAudio hands us audio blocks in bursts, so the raw deck position moves
 * in uneven steps. The display runs its own clock at the deck's exact speed
 * and is gently pulled toward the audio estimate; real jumps (cue, loop wrap,
 * beat jump, play/stop) snap. */
double deck_display_pos(int k, double now) {
    static double disp[2], last_now[2];
    static int    last_jumps[2] = { -1, -1 };
    static const Track *last_track[2];
    Deck *d = &g_eng.deck[k];
    double p, sp, ts; unsigned s0, s1; int tries = 0;
    do {
        s0 = atomic_load_explicit(&g_eng.ui_seq, memory_order_acquire);
        p = d->ui_pos; sp = d->ui_speed; ts = g_eng.ui_time;
        s1 = atomic_load_explicit(&g_eng.ui_seq, memory_order_acquire);
    } while ((s0 != s1 || (s0 & 1)) && ++tries < 8);
    if (g_eng.offline || !g_eng.dev || !d->track) { disp[k] = d->pos; last_now[k] = now; return d->pos; }
    int j = atomic_load(&d->jumps);
    double age = now - ts; if (age < 0) age = 0; if (age > 0.25) age = 0.25;
    double est = p + sp * d->track->rate * age;
    double dt = now - last_now[k]; last_now[k] = now;
    if (dt < 0 || dt > 0.25) dt = 0;
    if (j != last_jumps[k] || d->track != last_track[k] || sp == 0) {
        disp[k] = sp == 0 ? d->pos : est;
        last_jumps[k] = j; last_track[k] = d->track;
        return disp[k];
    }
    double pred = disp[k] + sp * d->track->rate * dt;
    double err = est - pred;
    if (fabs(err) > d->track->rate * 0.15) pred = est;       /* lost: snap */
    else pred += err * 0.12;                                  /* gentle pull */
    disp[k] = pred;
    return pred;
}

/* Flush denormals to zero in the audio thread: echo / reverb tails and
 * filter states decay through the subnormal range, where some FPUs crawl. */
static void audio_thread_fp_setup(void) {
#if defined(__aarch64__)
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    fpcr |= (1ull << 24);                            /* FZ */
    __asm__ volatile("msr fpcr, %0" :: "r"(fpcr));
#elif defined(__x86_64__)
    unsigned csr; __asm__ volatile("stmxcsr %0" : "=m"(csr));
    csr |= 0x8040;                                   /* FTZ | DAZ */
    __asm__ volatile("ldmxcsr %0" :: "m"(csr));
#endif
}

/* ---- routing ---------------------------------------------------------------
 * Lay the master (m) and the headphone cue (c) out for the device:
 *   STEREO  master L/R (or mono)
 *   SPLIT   left = master in mono, right = cue in mono (one jack + splitter)
 *   QUAD    channels 1-2 master, 3-4 cue (DJ interfaces with two outputs)
 *   TWO     master here; the cue goes to a second device through a ring */
void engine_arrange(float *dst, const float *m, const float *c, int frames, int ch) {
    int mode = g_eng.out_mode, mono = g_eng.master_mono;
    if (mode == OUT_QUAD && ch < 4) mode = OUT_STEREO;
    for (int i = 0; i < frames; i++) {
        float ml = m[2 * i], mr = m[2 * i + 1], *o = dst + i * ch;
        if (mono || mode == OUT_SPLIT) ml = mr = 0.5f * (ml + mr);
        if (mode == OUT_SPLIT) { o[0] = ml; o[1] = 0.5f * (c[2 * i] + c[2 * i + 1]); }
        else { o[0] = ml; o[1] = mr; }
        if (ch >= 4) {
            if (mode == OUT_QUAD) { o[2] = c[2 * i]; o[3] = c[2 * i + 1]; } else o[2] = o[3] = 0;
            for (int k = 4; k < ch; k++) o[k] = 0;
        } else if (ch == 3) o[2] = 0;
    }
}

static void to_device(Uint8 *stream, const float *src, int samples, int is_float) {
    if (is_float) { memcpy(stream, src, (size_t)samples * 4); return; }
    int16_t *s = (int16_t *)stream;
    for (int i = 0; i < samples; i++) {
        float v = src[i] * 32767.f;
        s[i] = v > 32767.f ? 32767 : v < -32768.f ? -32768 : (int16_t)lrintf(v);
    }
}

/* cue ring for TWO DEVICES: one writer (master callback), one reader (cue callback) */
#define CR_N 16384
static float g_cr[CR_N * 2];
static _Atomic uint64_t g_cr_w, g_cr_r;
static int g_cue_block = 512;

static void cue_push(const float *c, int frames) {
    uint64_t w = atomic_load_explicit(&g_cr_w, memory_order_relaxed), r = atomic_load_explicit(&g_cr_r, memory_order_acquire);
    int space = CR_N - (int)(w - r);
    if (frames > space) frames = space;                       /* reader stalled: drop the newest */
    for (int i = 0; i < frames; i++) { uint64_t p = (w + i) & (CR_N - 1); g_cr[2 * p] = c[2 * i]; g_cr[2 * p + 1] = c[2 * i + 1]; }
    atomic_store_explicit(&g_cr_w, w + frames, memory_order_release);
}

static void cue_cb(void *ud, Uint8 *stream, int len) {
    (void)ud;
    static float buf[8192 * 2];
    static int fp_ready;
    if (!fp_ready) { audio_thread_fp_setup(); fp_ready = 1; }
    int frames = len / (g_eng.cue_float ? 8 : 4); if (frames > 8192) frames = 8192;
    uint64_t w = atomic_load_explicit(&g_cr_w, memory_order_acquire), r = atomic_load_explicit(&g_cr_r, memory_order_relaxed);
    int avail = (int)(w - r), target = 2 * g_cue_block;
    if (avail > target * 3) { r = w - (uint64_t)target; avail = target; }   /* clocks drifted: cut the latency back */
    int n = avail < frames ? avail : frames;
    for (int i = 0; i < n; i++) { uint64_t p = (r + i) & (CR_N - 1); buf[2 * i] = g_cr[2 * p]; buf[2 * i + 1] = g_cr[2 * p + 1]; }
    memset(buf + 2 * n, 0, sizeof(float) * 2 * (size_t)(frames - n));
    atomic_store_explicit(&g_cr_r, r + n, memory_order_release);
    to_device(stream, buf, frames * 2, g_eng.cue_float);
}

static void audio_cb(void *ud, Uint8 *stream, int len) {
    (void)ud;
    static int fp_ready;
    if (!fp_ready) { audio_thread_fp_setup(); fp_ready = 1; }
    int ch = g_eng.out_channels > 0 ? g_eng.out_channels : 2;
    int frames = len / ((g_eng.float_out ? 4 : 2) * ch);
    if (frames > 8192) frames = 8192;
    engine_render(g_mix, frames);
    if (ch == 2 && g_eng.out_mode != OUT_SPLIT && !g_eng.master_mono) {
        to_device(stream, g_mix, frames * 2, g_eng.float_out);          /* the plain case: no copy */
    } else {
        engine_arrange(g_out, g_mix, g_cue, frames, ch);
        to_device(stream, g_out, frames * ch, g_eng.float_out);
    }
    if (g_eng.out_mode == OUT_TWO && g_eng.cue_dev) cue_push(g_cue, frames);
}

static SDL_AudioDeviceID open_out(const char *name, int channels, SDL_AudioCallback cb, SDL_AudioSpec *have) {
    SDL_AudioSpec want; SDL_zero(want);
    want.freq = g_eng.rate; want.format = AUDIO_F32SYS; want.channels = (Uint8)channels;
    want.samples = (Uint16)(g_eng.block > 0 ? g_eng.block : 512); want.callback = cb;
    /* the rate stays fixed (tracks are decoded at it); SDL resamples if needed */
    int fl = SDL_AUDIO_ALLOW_FORMAT_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE | (channels > 2 ? SDL_AUDIO_ALLOW_CHANNELS_CHANGE : 0);
    SDL_AudioDeviceID d = SDL_OpenAudioDevice(name && *name ? name : NULL, 0, &want, have, fl);
    if (d && have->format != AUDIO_F32SYS && have->format != AUDIO_S16SYS) {
        SDL_CloseAudioDevice(d);
        want.format = AUDIO_S16SYS;
        d = SDL_OpenAudioDevice(name && *name ? name : NULL, 0, &want, have, fl & ~SDL_AUDIO_ALLOW_FORMAT_CHANGE);
    }
    return d;
}

void engine_routing_apply(const char *master, const char *cue) {
    if (g_eng.offline) { snprintf(g_eng.dev_name, sizeof g_eng.dev_name, "%s", master ? master : ""); g_eng.out_channels = g_eng.out_mode == OUT_QUAD ? 4 : 2; return; }
    if (g_eng.cue_dev) { SDL_CloseAudioDevice(g_eng.cue_dev); g_eng.cue_dev = 0; }
    if (g_eng.dev) { SDL_CloseAudioDevice(g_eng.dev); g_eng.dev = 0; }
    limiter_init(&g_lim, g_eng.rate); limiter_init(&g_lim_cue, g_eng.rate);   /* no callback runs here: nothing of the old device's sound is left */
    SDL_AudioSpec have;
    int chans = g_eng.out_mode == OUT_QUAD ? 4 : 2;
    g_eng.dev = open_out(master, chans, audio_cb, &have);
    if (!g_eng.dev && master && *master) {
        od2_log("audio: cannot open \"%s\" (%s) -- using the system default", master, SDL_GetError());
        msg("AUDIO: %s not available -- system default", master);
        master = NULL;
        g_eng.dev = open_out(NULL, chans, audio_cb, &have);
    }
    if (!g_eng.dev) { od2_log("audio: no output device: %s", SDL_GetError()); g_eng.dev_name[0] = 0; return; }
    g_eng.out_channels = have.channels;
    g_eng.float_out = have.format == AUDIO_F32SYS;
    snprintf(g_eng.dev_name, sizeof g_eng.dev_name, "%s", master && *master ? master : "");
    od2_log("audio: master on %s -- %d ch, %d Hz, %s, block %d, mode %s", master && *master ? master : "system default",
            have.channels, have.freq, g_eng.float_out ? "f32" : "s16", have.samples, OUT_MODE_NAMES[g_eng.out_mode]);
    if (g_eng.out_mode == OUT_QUAD && have.channels < 4) {
        od2_log("audio: the device has only %d channels -- 4-channel routing needs a DJ interface", have.channels);
        msg("AUDIO: this output has %d channels, not 4", have.channels);
    }
    g_eng.cue_name[0] = 0;
    if (g_eng.out_mode == OUT_TWO) {
        SDL_AudioSpec ch;
        atomic_store(&g_cr_w, 0); atomic_store(&g_cr_r, 0);
        g_eng.cue_dev = open_out(cue, 2, cue_cb, &ch);
        if (g_eng.cue_dev) {
            g_eng.cue_float = ch.format == AUDIO_F32SYS; g_cue_block = ch.samples;
            snprintf(g_eng.cue_name, sizeof g_eng.cue_name, "%s", cue && *cue ? cue : "");
            od2_log("audio: cue on %s -- %d Hz, block %d", cue && *cue ? cue : "system default", ch.freq, ch.samples);
            SDL_PauseAudioDevice(g_eng.cue_dev, 0);
        } else {
            od2_log("audio: cannot open the cue device \"%s\": %s", cue ? cue : "", SDL_GetError());
            msg("AUDIO: cue device not available");
        }
    }
    SDL_PauseAudioDevice(g_eng.dev, 0);
}

static void fx_setup(void) {
    for (int k = 0; k < 2; k++)
        for (int s = 0; s < 2; s++) fx_init(&g_eng.deck[k].fx[s], g_eng.rate);
    for (int k = 0; k < 2; k++) fx_init_beat(&g_eng.deck[k].bfx, g_eng.rate);
    for (int k = 0; k < 2; k++)                        /* the key engine: all its memory, before the audio starts */
        if (!(g_eng.deck[k].kr = kr_new(g_eng.rate))) od2_log("key engine: Rubber Band could not start on deck %c, using CLASSIC", 'A' + k);
    g_eng.fx_type[0][0] = g_eng.fx_type[1][0] = FX_HPF;
    g_eng.fx_type[0][1] = g_eng.fx_type[1][1] = FX_LPF;
    g_eng.bfx_type = FX_ECHO; g_eng.bfx_beat = 1; g_eng.bfx_route = 3; g_eng.bfx_tails = 1; g_eng.bfx_level = 0.5f;
}

int engine_limiter_info(int cue, float *over, float *gain) {   /* tests */
    const Limiter *l = cue ? &g_lim_cue : &g_lim;
    *over = l->over; *gain = (float)(l->fast < l->slow ? l->fast : l->slow);
    return l->delay;
}

int engine_open(int want_rate, int block, int offline) {
    memset(&g_eng, 0, sizeof g_eng);
    for (int i = 0; i < WS_N; i++) g_win[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / WS_N);
    for (int k = 0; k < 2; k++) {
        Deck *d = &g_eng.deck[k];
        d->id = k; d->volume = 1.f; d->trim = 0.5f; d->trim_g = 1.f; d->range = 0.16; d->loop_beats = 4; d->keylock = 1;
        for (int b = 0; b < 3; b++) { d->eq[b] = 0.5f; d->eq_g[b] = 1.f; }
        d->pll = 1; d->declick = 1.f;
    }
    g_eng.xfade = 0.5f; g_eng.xf_s = 0.5f; g_eng.quantize = 1;
    g_eng.hpf_hz = 600.f; g_eng.master_gain = 1.f; g_eng.limiter = 1;
    g_eng.cue_mix = 0.f; g_eng.cue_level = 0.8f; g_eng.out_channels = 2; g_eng.hp_mix = 1.f; g_eng.hp_auto = 1;
    g_eng.offline = offline;
    if (offline) { g_eng.rate = want_rate; g_eng.block = block; g_eng.float_out = 1; fx_setup(); return 0; }

    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = want_rate; want.format = AUDIO_F32SYS; want.channels = 2;
    want.samples = (Uint16)block; want.callback = audio_cb;
    g_eng.dev = SDL_OpenAudioDevice(NULL, 0, &want, &have,
                                    SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_FORMAT_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE);
    if (!g_eng.dev) { od2_log("audio: %s", SDL_GetError()); return -1; }
    if (have.format != AUDIO_F32SYS && have.format != AUDIO_S16SYS) {
        SDL_CloseAudioDevice(g_eng.dev);
        want.format = AUDIO_S16SYS;
        g_eng.dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE);
        if (!g_eng.dev) { od2_log("audio: %s", SDL_GetError()); return -1; }
    }
    g_eng.rate = have.freq; g_eng.block = have.samples;
    g_eng.float_out = have.format == AUDIO_F32SYS;
    g_eng.out_channels = have.channels;
    fx_setup();
    od2_log("audio: driver %s, %d Hz, %s, block %d (%.1f ms)", SDL_GetCurrentAudioDriver(), have.freq,
            g_eng.float_out ? "f32" : "s16", have.samples, 1000.0 * have.samples / have.freq);
    SDL_PauseAudioDevice(g_eng.dev, 0);
    return 0;
}

void engine_close(void) {
    if (g_eng.cue_dev) SDL_CloseAudioDevice(g_eng.cue_dev);
    g_eng.cue_dev = 0;
    if (g_eng.dev) SDL_CloseAudioDevice(g_eng.dev);
    g_eng.dev = 0;
    for (int k = 0; k < 2; k++) { track_release(g_eng.deck[k].track); g_eng.deck[k].track = NULL; kr_free(g_eng.deck[k].kr); g_eng.deck[k].kr = NULL; }
}

/* ---- commands (UI thread) ---------------------------------------------- */

static void jump_to_r(Deck *d, double pos, int why) {   /* why: JR_ reason, for the jog log */
    atomic_fetch_add(&d->jumps, 1);
    d->pos = pos < 0 ? 0 : pos; d->pre = 0;
    d->ws_heard_set = 0;                         /* (a jump wins over where WSOLA was) */
    d->mj_target = d->pos;                       /* a platter being turned continues from here */
    if (d->mj_coast) { coast_end(d, why); if (!d->mj_touch) d->mj_follow = 0; }   /* hot cue / jump / CUE: the coast ends */
    d->ws_active = 0;
    d->declick = 0;
}

void deck_load(Deck *d, Track *t) {                  /* (SYNC: sync_roles() keeps a playing deck the leader) */
    engine_lock();
    Track *old = d->track;
    d->track = t;
    d->load_seq++;
    d->pos = 0; d->pre = 0; d->cue = 0; d->playing = 0; d->cue_preview = 0; d->hc_preview = 0; d->brake = 0;
    d->loop_on = 0; d->ws_active = 0; d->pll = 1; d->declick = 0; d->play_align = 0; d->ws_heard_set = 0;
    atomic_store(&d->mj_ticks, 0);                    /* jog state belongs to the old track */
    coast_end(d, JR_LOAD);                            /* (logged with the speed it had) */
    d->mj_follow = 0; d->mj_target = 0; d->mj_speed = 0; d->mj_vel = 0; d->mj_was = 0;
    d->mj_dc[0] = d->mj_dc[1] = 0; d->mj_last[0] = d->mj_last[1] = 0; d->mj_last2[0] = d->mj_last2[1] = 0;
    d->mj_idle = 0; d->mj_touch_was = d->mj_touch;
    memset(d->mj_hist_m, 0, sizeof d->mj_hist_m); atomic_store(&d->mj_msgs, 0);
    memset(d->mj_hist, 0, sizeof d->mj_hist); d->mj_hist_i = 0; d->mj_hist_t = 0;
    d->brake_cut = 0;
    d->key_shift = 0; d->ks_path = 0; d->ks_still = 0;               /* a new track starts in its own key */
    engine_unlock();
    track_release(old);
}

/* under engine_lock(): the audio thread runs the ramp and pauses the deck at the end */
static void brake_start(Deck *d, int ms) {
    double v = d->cur_speed > 0.01 ? d->cur_speed : (1 + d->tempo) * d->pll;
    d->brake = 1; d->brake_t = 0; d->brake_len = ms / 1000.f; d->brake_v0 = v; d->brake_gain = 1.f;
}
void deck_brake(Deck *d) {
    engine_lock();
    if (d->pre > 0) { d->playing = 0; d->pre = 0; atomic_fetch_add(&d->jumps, 1); }   /* nothing sounds yet: stop at once */
    int coasting = d->mj_coast && !d->mj_touch && d->playing && !d->cue_preview && !d->brake && !d->spin;
    if (coasting) { coast_end(d, JR_BRAKE); d->mj_follow = 0; }   /* BRAKE during a coast: power off from the coast's speed */
    if (d->playing && !d->cue_preview && !d->brake && !d->spin && !d->mj_follow) brake_start(d, g_eng.brake_ms > 0 ? g_eng.brake_ms : 1000);
    if (coasting) d->brake_v0 = d->cur_speed;            /* (brake_start takes play speed for a deck going backwards) */
    engine_unlock();
}

void deck_play(Deck *d) {
    if (!deck_ready(d)) { msg("DECK %c: load a track first", 'A' + d->id); return; }
    engine_lock();
    int pcoast = d->mj_coast && d->mj_coast_p && !d->playing;   /* PLAY on a paused deck's spin: play on from it, already sounding */
    int coast = d->mj_coast;
    if (d->mj_coast) {                                  /* PLAY ends a coast: pausing, the platter comes to rest just ahead */
        coast_end(d, JR_PLAY);
        d->mj_target = d->pos + d->mj_speed * JOG_FOLLOW_SEC * g_eng.rate;   /* where the follow would be at this speed: no pull back */
    }
    if (d->brake && !d->playing) d->brake = 0;          /* stale: stopped some other way */
    d->play_align = 0;
    if (d->cue_preview) { d->cue_preview = 0; d->hc_preview = 0; }   /* CUE (or a hot cue pad) held + PLAY: keep going */
    else if (d->brake) { d->brake = 0; d->brake_cut = 1; }   /* braking: back to full speed at once, joined on smoothly */
    else if (d->playing && g_eng.brake_ms > 0 && !(d->pre > 0) && !d->spin && !d->mj_follow) brake_start(d, g_eng.brake_ms);
    else {
        if (!d->playing && d->track->total_frames > 0 && d->pos >= d->track->total_frames - 1) jump_to_r(d, d->cue, JR_PLAY);
        d->playing = !d->playing; d->pre = 0;
        atomic_fetch_add(&d->jumps, 1);
        if (d->playing && !pcoast) d->declick = 0;   /* (out of a spin: the release glide joins it to play speed) */
        d->play_align = d->playing && !coast && g_eng.play_quant;   /* the audio thread lines it up (play_align_apply) */
    }
    engine_unlock();
}

void deck_cue_down(Deck *d) {
    if (!deck_ready(d)) return;
    engine_lock();
    d->play_align = 0;
    if (d->playing && !d->cue_preview) {               /* back-cue */
        d->playing = 0; d->brake = 0;
        jump_to_r(d, d->cue, JR_CUE);
    } else if (!d->playing) {
        if (fabs(d->pos - d->cue) > d->track->rate * 0.004) {
            d->cue = snap_beat(d, d->pos);
            msg("DECK %c: CUE set", 'A' + d->id);
        }
        jump_to_r(d, d->cue, JR_CUE);
        d->playing = 1; d->cue_preview = 1; d->hc_preview = 0;
    }
    engine_unlock();
}

void deck_cue_up(Deck *d) {
    engine_lock();
    if (d->cue_preview && !d->hc_preview) { d->playing = 0; d->cue_preview = 0; jump_to_r(d, d->cue, JR_CUE); }   /* a hot cue pad's preview ends with its pad */
    engine_unlock();
}

void deck_hpf_toggle(Deck *d) {
    d->hpf_lock = !d->hpf_lock;
    msg("DECK %c: HPF %d Hz %s", 'A' + d->id, (int)g_eng.hpf_hz, d->hpf_lock ? "LOCKED" : "off");
}

/* SYNC pressed on the playing deck while the other one is stopped or stopping switches the
 * other deck's SYNC, on or off: the playing deck leads and is never moved. */
void deck_sync_toggle(Deck *d) {
    Deck *o = &g_eng.deck[!d->id];
    engine_lock();
    sync_roles();
    if (on_air(d) > on_air(o)) { d = o; o = &g_eng.deck[!d->id]; }
    if (d->sync) { d->sync = 0; d->pll = 1; engine_unlock(); msg("DECK %c: SYNC off", 'A' + d->id); return; }
    if (!deck_has_grid(d) || !deck_has_grid(o)) { engine_unlock(); msg("SYNC needs both decks analysed"); return; }
    o->sync = 0; o->pll = 1;
    d->sync = 1;
    /* match tempo now and snap the phase if it is clearly off */
    double lead_bpm = o->track->bpm * (1 + o->tempo);
    double r = lead_bpm / d->track->bpm;
    double best = r;
    if (fabs(r * 2 - 1) < fabs(best - 1)) best = r * 2;
    if (fabs(r / 2 - 1) < fabs(best - 1)) best = r / 2;
    int out_of_range = fabs(best - 1) > d->range;
    d->tempo = best - 1 > d->range ? d->range : best - 1 < -d->range ? -d->range : best - 1;
    if (best == r && d->playing && o->playing && !d->loop_on && !d->brake && !d->spin) {
        double e = deck_beat_phase(o) - deck_beat_phase(d);
        e -= floor(e + 0.5);
        double np = d->pos - d->pre + e * beat_frames(d);
        if (fabs(e) > 0.06) { if (d->pre > 0 && np < 0) d->pre = -np; else jump_to_r(d, np, JR_SYNC); }   /* (still waiting to start) */
    }
    engine_unlock();
    if (out_of_range) msg("DECK %c: SYNC -- tempo outside +/-%.0f%%", 'A' + d->id, d->range * 100);
    else msg("DECK %c: SYNC to %.2f BPM", 'A' + d->id, lead_bpm);
}

/* Is d a stopped (or stopping) deck that SYNC keeps on the playing one? Then its tempo
 * controls do nothing and SYNC stays on; only the SYNC button switches it off. Not when
 * SYNC cannot work: a track without a BPM. Under engine_lock. */
int deck_sync_held(const Deck *d) {
    const Deck *o = &g_eng.deck[!d->id];
    sync_roles();
    return d->sync && on_air(d) < on_air(o)
        && !(d->track && atomic_load(&d->track->analysed) < 0) && !(o->track && atomic_load(&o->track->analysed) < 0);
}
static void msg_follows(const Deck *d) { msg("DECK %c follows deck %c", 'A' + d->id, 'A' + !d->id); }

/* UI thread, every frame: once per load, when both tracks have their BPM, say so
 * if the follower cannot reach the leader's tempo */
void deck_sync_poll(void) {
    static int judged;
    const Deck *a = &g_eng.deck[0], *b = &g_eng.deck[1];
    int seq = a->load_seq + b->load_seq;
    if (seq == judged || !deck_has_grid(a) || !deck_has_grid(b)) return;
    judged = seq;
    engine_lock(); sync_roles(); engine_unlock();
    const Deck *d = a->sync ? a : b->sync ? b : NULL;
    double mult;
    if (!d || fabs(sync_tempo(d, &g_eng.deck[!d->id], &mult)) <= d->range + SYNC_EPS) return;
    msg("DECK %c: SYNC -- tempo outside +/-%.0f%%", 'A' + d->id, d->range * 100);
    od2_log("sync: deck %c cannot reach the other deck's tempo within +/-%.0f%%", 'A' + d->id, d->range * 100);
}

/* A loop that would end after the file never comes round (the song just ends): move it back by
 * whole beats, or whole lengths of a shorter loop, so it still lies on the beat. The playhead
 * stays; past the loop's end it wraps. Not while the file's length is still unknown, nor for
 * a loop longer than the file. Under engine_lock. */
static void loop_fit_end(Deck *d) {
    if (atomic_load_explicit(&d->track->decode_state, memory_order_acquire) != 1) return;
    double over = d->loop_end - (double)total_frames(d->track), bf = beat_frames(d), len = d->loop_end - d->loop_start;
    if (over <= 0) return;
    double back = ceil(over / fmin(bf, len)) * fmin(bf, len);
    if (d->loop_start - back < 0) return;
    d->loop_start -= back; d->loop_end -= back;
}

void deck_loop_toggle(Deck *d) {
    if (!deck_ready(d)) return;
    if (d->loop_on) { engine_lock(); d->loop_on = 0; engine_unlock(); msg("DECK %c: LOOP exit", 'A' + d->id); return; }
    if (!deck_has_grid(d)) { msg("DECK %c: no beat grid yet", 'A' + d->id); return; }
    engine_lock();
    double s = g_eng.quantize ? beat_floor(d, d->pos) : d->pos;
    d->loop_start = s;
    d->loop_end = s + d->loop_beats * beat_frames(d);
    loop_fit_end(d);
    d->loop_on = 1;
    engine_unlock();
    msg("DECK %c: LOOP %g", 'A' + d->id, d->loop_beats);
}

void deck_loop_scale(Deck *d, float f) {
    float nb = d->loop_beats * f;
    if (nb < 0.125f) nb = 0.125f; if (nb > 32) nb = 32;
    engine_lock();
    d->loop_beats = nb;
    if (d->loop_on && deck_has_grid(d)) {
        double len = nb * beat_frames(d);
        d->loop_end = d->loop_start + len;
        loop_fit_end(d);
        if (d->pos >= d->loop_end) jump_to_r(d, d->loop_start + fmod(d->pos - d->loop_start, len), JR_LOOP);
    }
    engine_unlock();
    msg("DECK %c: LOOP %s%g beats", 'A' + d->id, nb < 1 ? "1/" : "", nb < 1 ? 1 / nb : nb);
}

void deck_keylock_toggle(Deck *d) {
    engine_lock(); d->keylock = !d->keylock; d->ws_active = 0; engine_unlock();
    msg("DECK %c: KEY LOCK %s", 'A' + d->id, d->keylock ? "on" : "off");
    key_action_log(d, d->keylock ? "KEY LOCK on" : "KEY LOCK off", d->key_shift);
}

void deck_tempo_nudge(Deck *d, double delta) {
    engine_lock();
    if (deck_sync_held(d)) { engine_unlock(); msg_follows(d); return; }
    int unsynced = d->sync;                /* audio thread writes tempo while synced */
    if (unsynced) { d->sync = 0; d->pll = 1; }
    double t = d->tempo + delta;
    if (t > d->range) t = d->range; if (t < -d->range) t = -d->range;
    d->tempo = t;
    engine_unlock();
    if (unsynced) msg("DECK %c: SYNC off (tempo moved)", 'A' + d->id);
}

void deck_tempo_reset(Deck *d) {
    engine_lock();
    if (deck_sync_held(d)) { engine_unlock(); msg_follows(d); return; }
    d->sync = 0; d->pll = 1; d->tempo = 0;
    engine_unlock();
    msg("DECK %c: TEMPO 0", 'A' + d->id);
}

/* BPM_UP / BPM_DOWN: the effective BPM (track BPM x (1 + tempo)) moves by
 * exactly 1.0, clamped to the pitch range. A synced follower has its tempo
 * rewritten by sync_update() every block, so -- like a tempo fader move on a
 * follower (deck_tempo_nudge) -- its SYNC goes off first and the step starts
 * from the tempo it was following at. A leader just moves; its follower follows.
 * A stopped deck that follows the playing one stays as it is (deck_sync_held). */
void deck_bpm_step(Deck *d, int dir) {
    engine_lock();
    int held = deck_sync_held(d);
    engine_unlock();
    if (held) { msg_follows(d); return; }
    if (!deck_has_grid(d)) { msg("DECK %c: no BPM yet", 'A' + d->id); return; }
    double bpm = d->track->bpm;
    engine_lock();
    sync_roles();
    int unsynced = d->sync;
    if (unsynced) { d->sync = 0; d->pll = 1; }
    double t = (bpm * (1 + d->tempo) + (dir > 0 ? 1.0 : -1.0)) / bpm - 1;
    int clamped = t > d->range + 1e-12 || t < -d->range - 1e-12;
    if (t > d->range) t = d->range; if (t < -d->range) t = -d->range;
    d->tempo = t;
    engine_unlock();
    msg("DECK %c: %.2f BPM%s%s", 'A' + d->id, bpm * (1 + t), clamped ? " (range limit)" : "", unsynced ? " -- SYNC off" : "");
}

void deck_beat_jump(Deck *d, int beats) {
    if (!deck_has_grid(d)) { msg("DECK %c: no beat grid yet", 'A' + d->id); return; }
    engine_lock();
    double delta = beats * beat_frames(d);
    double from = d->pos - d->pre, np = from + delta;        /* (waiting to start: from before 0:00, so the beats stay lined up) */
    double len = (double)total_frames(d->track);
    if (d->loop_on) {                                        /* the loop moves along: only as many whole beats as keep it (and the playhead) inside the file */
        int known = atomic_load_explicit(&d->track->decode_state, memory_order_acquire) == 1;
        double bf = beat_frames(d), lo = fmin(d->loop_start, from), hi = known ? fmax(d->loop_end, from + 1) : from + 1;
        double room = floor((beats < 0 ? lo : len - hi) / bf + 1e-9);
        if (room < 0) room = 0;
        if (room < abs(beats)) beats = beats < 0 ? -(int)room : (int)room;
        if (!beats) { engine_unlock(); msg("DECK %c: no room to move the loop", 'A' + d->id); return; }
        np = from + beats * bf;
    }
    if (d->pre > 0 && np < 0) { engine_unlock(); return; }
    if (np < 0) np = 0; if (np > len - 1) np = len - 1;
    delta = np - from;
    if (d->loop_on) { d->loop_start += delta; d->loop_end += delta; if (d->loop_start < 0) d->loop_start = 0; }   /* (a rounding error below) */
    jump_to_r(d, np, JR_JUMP);
    engine_unlock();
    msg("DECK %c: JUMP %+d", 'A' + d->id, beats);
}

/* hot cues (CDJ style): an empty one is set at the playhead (on the beat with
 * quantize), a set one jumps there and keeps the play state */
void deck_hotcue(Deck *d, int i) {
    if (i < 0 || i > 7 || !deck_ready(d)) return;
    Track *t = d->track;
    double len = deck_length(d);
    if (t->hotcue[i] < 0) {
        t->hotcue[i] = snap_beat(d, d->pos) / t->rate;
        cues_save(t);
        msg("DECK %c: HOT CUE %d set", 'A' + d->id, i + 1);
        return;
    }
    engine_lock();
    d->play_align = 0;
    d->brake = 0;                                       /* slam back in: plays on from the hot cue at full speed */
    jump_to_r(d, (t->hotcue[i] < len ? t->hotcue[i] : len) * t->rate, JR_HOTCUE);   /* (jump_to fades in) */
    if (!d->playing || d->cue_preview) {               /* stopped (or already previewing): play while the pad is held, as CUE does */
        d->playing = 1; d->cue_preview = 1; d->hc_preview = i + 1;
    }
    engine_unlock();
}

/* The pad of a hot cue preview let go: stop back on that hot cue, exactly as
 * CUE's release does (no vinyl brake). PLAY pressed meanwhile cleared
 * cue_preview, so the deck plays on (CDJ style); another pad or CUE having
 * taken the preview over leaves it alone. */
void deck_hotcue_up(Deck *d, int i) {
    engine_lock();
    if (d->cue_preview && d->hc_preview == i + 1 && d->track) {
        double len = deck_length(d), c = d->track->hotcue[i];
        d->playing = 0; d->cue_preview = 0;
        if (c >= 0) jump_to_r(d, (c < len ? c : len) * d->track->rate, JR_HOTCUE);
        else jump_to_r(d, d->cue, JR_HOTCUE);                        /* the pad was deleted mid-preview: the main cue, as CUE's release */
    }
    if (d->hc_preview == i + 1) d->hc_preview = 0;
    engine_unlock();
}

void deck_hotcue_delete(Deck *d, int i) {
    if (i < 0 || i > 7 || !d->track || d->track->hotcue[i] < 0) return;
    d->track->hotcue[i] = -1;
    cues_save(d->track);
    msg("DECK %c: HOT CUE %d deleted", 'A' + d->id, i + 1);
}

/* jog diagnostics, main thread only: wheel activity per ~100 ms, and touch changes (these in every build) */
static struct { int ticks, msgs, maxmsg, touched_in; double t0; int touch_lines; double touch_t0; int touch_quiet; int ign_ticks, ign_msgs, ign_coast, ign_seen; double ign_t0; } g_jd[2];
static double g_jog_now;                              /* main thread's clock (set by jogdiag_poll) */
static double g_jog_rel_t[2] = { -1e9, -1e9 };        /* when each platter was last let go */
/* untouched wheel ticks during a coast or just after a release: the platter spinning on by
 * itself (the FLX4 keeps sending them), not a nudge, scrub or search; the coast is the spin */
static int jog_ignore(Deck *d, int ticks) {
    int k = d->id & 1;
    if (d->mj_touch || !(d->mj_coast || g_jog_now - g_jog_rel_t[k] < JOG_GRACE_SEC)) return 0;
    if (!g_jd[k].ign_msgs) g_jd[k].ign_t0 = g_jog_now;
    g_jd[k].ign_ticks += ticks; g_jd[k].ign_msgs++; if (d->mj_coast) g_jd[k].ign_coast = 1;
    return 1;
}
void deck_jog_ticks(Deck *d, int ticks) {
    if (jog_ignore(d, ticks)) return;
    if (g_jogdiag) {
        int k = d->id & 1, a = ticks < 0 ? -ticks : ticks;
        g_jd[k].ticks += ticks; g_jd[k].msgs++; if (a > g_jd[k].maxmsg) g_jd[k].maxmsg = a;
        if (d->mj_touch) g_jd[k].touched_in = 1;
        atomic_fetch_add_explicit(&d->mj_msgs, 1, memory_order_relaxed);
    }
    atomic_fetch_add_explicit(&d->mj_ticks, ticks, memory_order_release);
}
void deck_jog_touch(Deck *d, int on) {
    if (!d->mj_touch != !on) {                          /* always logged: a deck held still is silent and refuses to load */
        int k = d->id & 1;
        if (++g_jd[k].touch_lines <= 20) od2_log("jog %c: touch %s", 'A' + k, on ? "on" : "off");   /* at most 20 lines per second */
        else g_jd[k].touch_quiet++;
    }
    if (d->mj_touch && !on) g_jog_rel_t[d->id & 1] = g_jog_now;
    d->mj_touch = on;
}

void jogdiag_poll(double now) {
    g_jog_now = now;
    for (int k = 0; k < 2; k++)
        if (now - g_jd[k].touch_t0 >= 1.0) {
            if (g_jd[k].touch_quiet) od2_log("jog %c: %d more touch changes not logged", 'A' + k, g_jd[k].touch_quiet);
            g_jd[k].touch_t0 = now; g_jd[k].touch_lines = 0; g_jd[k].touch_quiet = 0;
        }
    if (!g_jogdiag) { g_jd[0].ign_msgs = g_jd[1].ign_msgs = 0; return; }   /* (counts only matter for the log) */
    for (unsigned r = atomic_load_explicit(&g_je_r, memory_order_relaxed); r != atomic_load_explicit(&g_je_w, memory_order_acquire); r++) {
        JogEv e = g_je[r % JE_N];
        atomic_store_explicit(&g_je_r, r + 1, memory_order_release);
        char c = 'A' + (e.deck & 1);
        if (e.type == JE_RELEASE) {
            static const char *const D[] = { "COAST", "no coast (below 4.0x)", "COAST (paused)", "no coast (braking)", "no coast (not in platter mode)" };
            od2_log("coast %c: release %s v0=%.2fx (ticks %+d in %d batches/%.0fms) -> %s", c, e.playing ? "playing" : "paused",
                    e.v0, e.ticks, e.msgs, e.win * 1000, D[e.why < 5 ? e.why : 4]);
        } else
            od2_log("coast %c: end after %.2f s at %.2fx (%s)", c, e.dur, e.speed, e.why < JR_N ? JR_NAME[e.why] : "?");
    }
    unsigned lost = atomic_exchange_explicit(&g_je_lost, 0, memory_order_relaxed);
    if (lost) od2_log("coast: %u events lost (log ring full)", lost);
    for (int k = 0; k < 2; k++) {
        if (now - g_jd[k].t0 < 0.1) continue;
        double dt = now - g_jd[k].t0;
        if (g_jd[k].msgs && (g_jd[k].touched_in || g_eng.deck[k].mj_touch))   /* only while the platter top is touched */
            od2_log("jog %c: %3.0f ms  ticks %+4d in %2d msgs (max %d/msg) = %+.2fx", 'A' + k, dt * 1000, g_jd[k].ticks, g_jd[k].msgs,
                    g_jd[k].maxmsg, dt > 0 && dt < 1 ? g_jd[k].ticks * JOG_SEC_PER_TICK / dt : 0.0);
        if (g_jd[k].ign_msgs && g_jd[k].ign_msgs == g_jd[k].ign_seen) {   /* one line per spin-on, once the ticks stop */
            od2_log("jog %c: ignored %+d ticks in %d msgs over %.1f s %s (platter spinning on by itself)", 'A' + k, g_jd[k].ign_ticks,
                    g_jd[k].ign_msgs, now - g_jd[k].ign_t0, g_jd[k].ign_coast ? "during coast" : "after release");
            g_jd[k].ign_ticks = g_jd[k].ign_msgs = g_jd[k].ign_coast = 0;
        }
        g_jd[k].ign_seen = g_jd[k].ign_msgs;
        g_jd[k].t0 = now; g_jd[k].ticks = g_jd[k].msgs = g_jd[k].maxmsg = g_jd[k].touched_in = 0;
    }
}
void deck_jog_search(Deck *d, int ticks) {
    if (!deck_ready(d) || jog_ignore(d, ticks)) return;
    double s = d->pos / d->track->rate + ticks * JOG_SEARCH_SEC, len = deck_length(d);
    deck_seek_seconds(d, s < 0 ? 0 : s > len ? len : s);
}

double deck_jog_sec_per_tick(void) { return JOG_SEC_PER_TICK; }

void deck_seek_seconds(Deck *d, double s) {
    if (!d->track) return;
    engine_lock(); jump_to_r(d, s * d->track->rate, JR_SEEK); engine_unlock();
}
