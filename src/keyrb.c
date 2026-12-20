/* Redwave -- Copyright (C) 2026 Aika
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Key engine RUBBER BAND: feeds one deck's pitch shifter and keeps its timeline.
 *
 * The track is read at the deck's own speed (a sinc resampler, loop wraps included),
 * so tempo, SYNC corrections and jog bends are in the feed, exact to the sample, and
 * the shifter only has to put the pitch right: one frame out per frame in, always
 * `delay` frames late. Every fed frame's place in the track is kept, so the position
 * of what is heard is known, not estimated. The delay is hidden by reading ahead.
 * The state machine (warm-up, crossfades) is in engine.c, see key_plan(). */
#include "keyrb.h"
#include "rbshift.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TAPS 32
#define PHASES 256
static float g_sinc[PHASES + 1][TAPS];             /* windowed sinc, by fraction of a frame */

static double bessel0(double x) { double s = 1, t = 1; for (int k = 1; k < 40; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; }
static void sinc_init(void) {
    const double beta = 9, fc = 0.95;              /* of Nyquist */
    for (int p = 0; p <= PHASES; p++) {
        double sum = 0;
        for (int i = 0; i < TAPS; i++) {
            double x = i - (TAPS / 2 - 1) - (double)p / PHASES, w = x / (TAPS / 2);
            double s = fabs(x) < 1e-9 ? fc : sin(M_PI * fc * x) / (M_PI * x);
            s *= fabs(w) < 1 ? bessel0(beta * sqrt(1 - w * w)) / bessel0(beta) : 0;
            g_sinc[p][i] = (float)s; sum += s;
        }
        for (int i = 0; i < TAPS; i++) g_sinc[p][i] /= (float)sum;
    }
}

KeyRb *kr_new(int rate) {
    KeyRb *k = calloc(1, sizeof *k);
    if (!k) return NULL;
    if (!(k->sh = rbs_new(rate))) { free(k); return NULL; }
    sinc_init();
    k->rate = rate; k->p = 1; k->delay = rbs_delay1(k->sh);
    return k;
}
void kr_free(KeyRb *k) { if (k) { rbs_free(k->sh); free(k); } }

/* The shifter's delay at pitch p, measured on clicks from 0.75 to 1.6 (44.1 and 48 kHz) and
 * checked on kick and hi-hat attacks in the app's own output: within 0.5 ms. Its own
 * getStartDelay() is right near 1 and 2-3 ms off further out. */
static double delay_at(const KeyRb *k, double p) {
    double x = p > 1 ? p - 1 : 1 / p - 1;
    return rbs_delay1(k->sh) * (1 + (p > 1 ? (0.48 - 0.117 * x) * x : 0.496 * x));
}

void kr_begin(KeyRb *k, const Deck *d, double pos) {
    k->in_n = 0; k->reserve = 0;
    k->nomu = pos; k->fu = k->fw = pos - KR_PRE * k->speed;
    k->l_on = d->loop_on; k->l_s = d->loop_start; k->l_e = d->loop_end;
    k->p = k->lock ? k->shift / k->speed : k->shift;
    k->delay = delay_at(k, k->p);
    k->rd = (int64_t)llround(KR_PRE + k->delay);   /* the output frame that belongs to now */
    k->n_warm++;
}
int kr_level(const KeyRb *k) { return (int)(k->in_n - k->rd); }
int kr_ready(const KeyRb *k) { return kr_level(k) >= 64; }

double kr_heard(const KeyRb *k, double *u) {
    double q = k->rd - k->delay; if (q < 0) q = 0;
    int64_t i = (int64_t)q; if (i > k->in_n - 1) i = k->in_n - 1; if (i < 0) i = 0;
    double fr = (q - i) * k->blk_fs[(i >> 9) & (KR_RING / 512 - 1)];
    if (u) *u = k->ring_u[i & (KR_RING - 1)] + fr;
    return k->ring_w[i & (KR_RING - 1)] + fr;
}

int kr_loop_ok(KeyRb *k, const Deck *d) {
    if (d->loop_on == k->l_on && (!d->loop_on || (d->loop_start == k->l_s && d->loop_end == k->l_e))) return 1;
    double u, w = kr_heard(k, &u);
    if (fabs((k->fu - k->fw) - (u - w)) > 0.5) return 0;   /* the feed already wrapped: not any more, or elsewhere */
    if (d->loop_on && k->fw >= d->loop_end) return 0;
    k->l_on = d->loop_on; k->l_s = d->loop_start; k->l_e = d->loop_end;
    return 1;
}

/* A place at or past a loop's end, back inside by whole loop lengths: pressed late in the beat, a
 * short loop can end several lengths behind the playhead, and it must come out on the beat. */
static double loop_back(double p, double s, double e) {
    double len = e - s < 1 ? 1 : e - s;
    p -= len * floor((p - s) / len);
    return p >= e ? s : p;
}

/* the track from p on, at step fs, n frames without a wrap, into l / r */
static void read_rs(const Track *t, double p, double fs, int n, float *l, float *r) {
    static float b[(RBS_BLOCK * 2 + TAPS + 8) * 2];   /* (one audio thread) */
    int64_t i0 = (int64_t)floor(p) - (TAPS / 2 - 1);
    int span = (int)((int64_t)floor(p + (n - 1) * fs) - i0) + TAPS / 2 + 1;
    if (span > (int)(sizeof b / sizeof b[0] / 2)) span = sizeof b / sizeof b[0] / 2;
    track_read_stereo(t, i0, span, b);
    for (int i = 0; i < n; i++) {
        double q = p + i * fs, fl = floor(q), ph = (q - fl) * PHASES;
        const float *s = b + 2 * ((int64_t)fl - (TAPS / 2 - 1) - i0);
        int pi = (int)ph; float f = (float)(ph - pi);
        if (pi == 0 && f == 0) { l[i] = s[2 * (TAPS / 2 - 1)]; r[i] = s[2 * (TAPS / 2 - 1) + 1]; continue; }   /* on a sample */
        const float *c0 = g_sinc[pi], *c1 = g_sinc[pi + 1];
        float a = 0, c = 0;
        for (int j = 0; j < TAPS; j++) { float w = c0[j] + (c1[j] - c0[j]) * f; a += w * s[2 * j]; c += w * s[2 * j + 1]; }
        l[i] = a; r[i] = c;
    }
}

void kr_block(KeyRb *k, const Deck *d) {
    static float in[2][RBS_BLOCK];
    float o[2][RBS_BLOCK];
    enum { NB = KR_RING / 512 };
    /* Read at the deck's speed, steered (at most 1 %, inaudible: the pitch follows the true
     * step) so that this frame will be heard when the playhead is there. That takes back what
     * a tempo move or a new key (the delay depends on it) did to the frames already read. */
    double lead = k->in_n + k->delay - k->rd, err = k->nomu + k->speed * lead - k->fu;
    double lim = k->lock ? 0.01 : 0.003, c = err / (k->speed * 8192);
    if (fabs(err) < 0.05) c = 0;
    double fs = k->speed * (1 + (c > lim ? lim : c < -lim ? -lim : c));
    int b = (int)(k->in_n >> 9) & (NB - 1);
    k->blk_fs[b] = fs; k->blk_sp[b] = k->speed;
    for (int i = 0; i < RBS_BLOCK; ) {
        int n = RBS_BLOCK - i;
        if (k->l_on) {                             /* up to the loop's end, then on from its start */
            double left = (k->l_e - k->fw) / fs;
            if (left <= 0) { k->fw = loop_back(k->fw, k->l_s, k->l_e); left = (k->l_e - k->fw) / fs; }
            if (left < n) { n = (int)ceil(left); if (n < 1) n = 1; }
        }
        read_rs(d->track, k->fw, fs, n, in[0] + i, in[1] + i);
        for (int j = 0; j < n; j++) {
            int64_t q = (k->in_n + i + j) & (KR_RING - 1);
            k->ring_u[q] = k->fu + j * fs; k->ring_w[q] = k->fw + j * fs;
        }
        k->fu += n * fs; k->fw += n * fs; i += n;
    }
    /* The pitch that makes up for the step: the shifter resamples what comes in when the
     * pitch goes up, and what goes out when it goes down, so it is the step of the frames
     * coming in or of those coming out that counts. */
    int64_t ho = k->in_n + RBS_BLOCK / 2 - (int64_t)k->delay;
    int bo = ho < 0 ? 0 : (int)(ho >> 9) & (NB - 1);
    double pi = (k->lock ? k->shift : k->shift * k->speed) / fs;
    double po = (k->lock ? k->shift : k->shift * k->blk_sp[bo]) / k->blk_fs[bo];
    double p = po < 1 ? po : pi > 1 ? pi : 1;
    /* (a new shift on frames fed at an old speed can ask for more than either: for those few
     * frames the pitch stops at the limit the shifter was warmed up for) */
    p = p < KR_MIN ? KR_MIN : p > KR_MAX ? KR_MAX : p;
    /* In steps of 1/4096 (0.4 cent), moved only when it is off by more than that: the
     * library's resampler rebuilds a table as long as the ratio's denominator at each
     * change (up to 96000 entries for an arbitrary one). */
    if (fabs(p / k->p - 1) > 1.0 / 4096 || p == 1) k->p = p;
    k->p = 4096.0 / rint(4096.0 / k->p);
    k->delay += (delay_at(k, k->p) - k->delay) * 0.3;
    const float *pin[2] = { in[0], in[1] }; float *pout[2] = { o[0], o[1] };
    rbs_run(k->sh, pin, pout, k->p);
    int at = (int)(k->in_n & (KR_RING - 1));       /* (the ring is a whole number of blocks) */
    memcpy(k->out[0] + at, o[0], sizeof o[0]); memcpy(k->out[1] + at, o[1], sizeof o[1]);
    k->in_n += RBS_BLOCK; k->n_blocks++;
}

void kr_start(KeyRb *k, double nominal) {
    double u, w = kr_heard(k, &u), e = nominal - w, len = k->l_e - k->l_s;
    if (k->l_on && len > 0) e -= len * floor(e / len + 0.5);
    k->nomu = u + (fabs(e) < 0.02 * k->rate ? e : 0);
}

void kr_pull(KeyRb *k, const Deck *d, float *o, int n) {
    while (kr_level(k) < n + k->reserve) kr_block(k, d);
    for (int i = 0; i < n; i++) {
        int q = (int)((k->rd + i) & (KR_RING - 1));
        o[2 * i] = k->out[0][q]; o[2 * i + 1] = k->out[1][q];
    }
    k->rd += n;
    k->nomu += k->speed * n;
}

int kr_plain(const Deck *d, double *pos, double speed, float *o, int n) {
    float l[64], r[64]; double p = *pos; int wrapped = 0, loop = d->loop_on && speed > 0 && !(d->kr && d->kr->no_wrap);
    for (int i = 0; i < n; ) {
        int m = n - i;
        if (loop) {
            if (p >= d->loop_end) { p = loop_back(p, d->loop_start, d->loop_end); wrapped = 1; }
            double left = (d->loop_end - p) / speed;
            if (left < m) { m = (int)ceil(left); if (m < 1) m = 1; }
        }
        read_rs(d->track, p, speed, m, l, r);
        for (int j = 0; j < m; j++) { o[2 * (i + j)] = l[j]; o[2 * (i + j) + 1] = r[j]; }
        p += m * speed; i += m;
    }
    if (loop && p >= d->loop_end) { p = loop_back(p, d->loop_start, d->loop_end); wrapped = 1; }
    *pos = p;
    return wrapped;
}
