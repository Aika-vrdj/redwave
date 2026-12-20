/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* The limiter: a stereo-linked lookahead peak limiter, last in the chain, so hot
 * trims get turned down instead of distorted. The engine runs two: one on the
 * master (after the samples), one on the headphone cue bus.
 * Audio thread only: no locks, no allocation, fixed buffers.
 *
 * How it works, per sample:
 *   want   the gain that puts this sample's peak (the louder of L / R) on the ceiling, 1 below it
 *   held   the smallest want of the last lookahead + hold samples
 *   gain   follows held down at once, and up again in two stages (below)
 *   smooth gain averaged over the lookahead (two box averages, so no corners)
 * and the output is the signal, late by the lookahead, times smooth. Every gain
 * averaged for a peak is already at or below what the peak needs, so the output
 * cannot pass the ceiling; the clamp at the end is a safety that never acts.
 *
 * Hold: longer than half a period of 42 Hz, so the gain stands still through a
 * steady bass note (a gain that moves within the wave is distortion).
 * Release: fast, so one hit doesn't leave a hole; but a slow follower learns the
 * reduction of a loud passage and holds it there, so the level doesn't pump
 * between kicks.
 *
 * Nothing over the ceiling: the gain is exactly 1 and the samples come out bit for
 * bit, only late. Both limiters are late by the same, so headphones and speakers
 * stay aligned. */
#include "od2.h"
#include <math.h>
#include <string.h>

#define LOOKAHEAD_SEC 0.0018
#ifndef HOLD_SEC                /* (#ifndef: for tuning) */
#define HOLD_SEC      0.012
#define FAST_REL_SEC  0.080     /* release after a short peak */
#define SLOW_ATT_SEC  0.080     /* how fast the slow stage learns a loud passage */
#define SLOW_REL_SEC  0.800     /* and forgets it */
#endif
#define SWITCH_SEC    0.020     /* ON / OFF crossfade */
#define TARGET        (LIM_CEILING * 0.999999f)  /* a hair under, so rounding never reaches the clamp */
#define SNAP          0.9999    /* a gain this close to 1 (0.001 dB) is 1 */
#define SANE          1e6f      /* anything past this (or NaN, Inf) is a fault, not audio: silence */

/* as new: the next limiter_run() starts ON or OFF at once, without a crossfade */
void limiter_init(Limiter *l, int rate) {
    memset(l, 0, sizeof *l);
    l->rate = rate;
    int d = (int)(LOOKAHEAD_SEC * rate + 0.5), h = (int)(HOLD_SEC * rate + 0.5);
    if (d < 2) d = 2;
    if (d > LIM_RING - 1) d = LIM_RING - 1;           /* past 284 kHz: shorter, never out of bounds */
    if (h > LIM_HOLD - 2 - d) h = LIM_HOLD - 2 - d;   /* the queue holds d + h + 2 for a moment */
    l->delay = d; l->hold = d + h + 1;
    l->n1 = (d + 1) / 2; l->n2 = d + 2 - l->n1;       /* together they span exactly the lookahead */
    l->k_fast = 1 - exp(-1 / (FAST_REL_SEC * rate));
    l->k_satt = 1 - exp(-1 / (SLOW_ATT_SEC * rate));
    l->k_srel = 1 - exp(-1 / (SLOW_REL_SEC * rate));
    l->k_switch = 1.f / (float)(SWITCH_SEC * rate);
    l->fast = l->slow = 1;
    for (int i = 0; i < LIM_RING; i++) l->b1[i] = l->b2[i] = 1.f;
    l->sum1 = l->n1; l->sum2 = l->n2;
    l->ones = d + 1;
}

static inline float sane(float x) { return fabsf(x) <= SANE ? x : 0.f; }   /* (false for NaN) */

/* the smoothed gain for the sample that entered `delay` samples ago */
static inline float gain_step(Limiter *l, float peak) {
    uint32_t t = l->t;
    const uint32_t HM = LIM_HOLD - 1, RM = LIM_RING - 1;
    /* held: sliding minimum (a queue of rising gains; only gains below 1 go in) */
    if (peak > TARGET) {
        float want = TARGET / peak;
        while (l->tail != l->head && l->qv[(l->tail - 1) & HM] >= want) l->tail--;
        l->qv[l->tail & HM] = want; l->qt[l->tail & HM] = t; l->tail++;
    }
    while (l->tail != l->head && t - l->qt[l->head & HM] >= (uint32_t)l->hold) l->head++;
    if (l->tail == l->head && l->ones > l->delay) return 1.f;   /* nothing over the ceiling for a while */
    float held = l->tail != l->head ? l->qv[l->head & HM] : 1.f;
    /* two stages of release */
    if (held < l->fast) l->fast = held; else l->fast += (held - l->fast) * l->k_fast;
    l->slow += (held - l->slow) * (held < l->slow ? l->k_satt : l->k_srel);
    if (held >= 1.f) { if (l->fast > SNAP) l->fast = 1; if (l->slow > SNAP) l->slow = 1; }
    float g = (float)(l->fast < l->slow ? l->fast : l->slow);
    /* smooth: two running averages (the sums of floats are exact in a double) */
    l->sum1 += (double)g - l->b1[(t - l->n1) & RM]; l->b1[t & RM] = g;
    float m = (float)(l->sum1 / l->n1);
    l->sum2 += (double)m - l->b2[(t - l->n2) & RM]; l->b2[t & RM] = m;
    float s = (float)(l->sum2 / l->n2);
    if (g < 1.f) l->ones = 0;
    else if (++l->ones > l->delay) {                  /* all back at 1: exactly 1 from here on */
        for (int i = 0; i < LIM_RING; i++) l->b1[i] = l->b2[i] = 1.f;
        l->sum1 = l->n1; l->sum2 = l->n2;
        return 1.f;
    }
    return s;
}

/* One sub-block x, limited in place. w[i]: how much of it to play, 0..1; switching ON or
 * OFF moves it over 20 ms, and the caller crossfades with what it plays when OFF.
 * *red: the largest reduction in the block, 1 - gain.
 * Returns 0 when it is OFF and settled: nothing done, x and w untouched. */
int limiter_run(Limiter *l, float *x, float *w, int n, int on, int rate, float *red) {
    *red = 0;
    if (!on && l->w <= 0) { l->used = 1; l->on = 0; return 0; }
    if (l->rate != rate || !l->on) {                  /* ON again after a pause: a clean start, faded in from w */
        float k = l->w; int used = l->used;
        limiter_init(l, rate);
        l->w = k; l->used = used; l->on = 1;
    }
    if (!l->used) { l->used = 1; l->w = 1; }          /* ON from the very first block: no fade */
    const uint32_t RM = LIM_RING - 1;
    float low = 1.f;
    for (int i = 0; i < n; i++) {
        float x0 = sane(x[2 * i]), x1 = sane(x[2 * i + 1]), a0 = fabsf(x0), a1 = fabsf(x1);
        uint32_t p = l->t & RM, q = (l->t - (uint32_t)l->delay) & RM;
        l->ring[p][0] = x0; l->ring[p][1] = x1;
        float g = gain_step(l, a0 > a1 ? a0 : a1);
        l->t++;
        if (g < low) low = g;
        float y0 = l->ring[q][0] * g, y1 = l->ring[q][1] * g;
        float yp = fabsf(y0) > fabsf(y1) ? fabsf(y0) : fabsf(y1);
        if (yp > LIM_CEILING) {                       /* safety: should never happen */
            if (yp > l->over) l->over = yp;
            y0 = y0 > LIM_CEILING ? LIM_CEILING : y0 < -LIM_CEILING ? -LIM_CEILING : y0;
            y1 = y1 > LIM_CEILING ? LIM_CEILING : y1 < -LIM_CEILING ? -LIM_CEILING : y1;
        }
        if (!on) { l->w -= l->k_switch; if (l->w < 0) l->w = 0; }
        else if (l->w < 1) {
            if (l->warm < l->delay) l->warm++;        /* first fill the delay */
            else { l->w += l->k_switch; if (l->w > 1) l->w = 1; }
        }
        x[2 * i] = y0; x[2 * i + 1] = y1; w[i] = l->w;
    }
    *red = (1.f - low) * l->w;
    return 1;
}
