/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Red Wave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* Streaming track analysis: 3-band waveform, tempo, beat grid, auto cue.
 *
 * Fed with the decoded stereo stream (any rate). Nothing keeps the PCM:
 * memory is the waveform (3 bytes per 1/150 s) plus two envelopes.
 *
 * Tempo:  onset curve (log-energy flux of a kick band and a high band at
 *         100 Hz) -> autocorrelation peaks as candidates (60-260 BPM) ->
 *         the octave family whose beats fold sharpest -> the octave, by
 *         checking whether the off-beat holds the same kick (see below).
 * Refine: fold the onset curve over the WHOLE track at candidate tempos and
 *         keep the one whose folded histogram is sharpest. A tempo that is
 *         0.01 BPM off drifts ~25 ms across 700 beats and smears the peak,
 *         so this pins the tempo far below the 10 ms envelope resolution.
 *         Snap to an integer (or .5) BPM when it scores as well.
 * Phase:  peak of the folded histogram, then each beat is pulled onto the
 *         steepest rise of a 1 kHz kick-band envelope; the median offset is
 *         applied. Grid lands on kick attacks to ~1-2 ms.
 */
#include "od2.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double b0, b1, b2, a1, a2, z1, z2; } Biquad;

static void bq_lp(Biquad *q, double f, double rate, double Q) {
    double w = 2 * M_PI * f / rate, c = cos(w), al = sin(w) / (2 * Q), a0 = 1 + al;
    q->b0 = (1 - c) / 2 / a0; q->b1 = (1 - c) / a0; q->b2 = q->b0;
    q->a1 = -2 * c / a0; q->a2 = (1 - al) / a0; q->z1 = q->z2 = 0;
}
static void bq_hp(Biquad *q, double f, double rate, double Q) {
    double w = 2 * M_PI * f / rate, c = cos(w), al = sin(w) / (2 * Q), a0 = 1 + al;
    q->b0 = (1 + c) / 2 / a0; q->b1 = -(1 + c) / a0; q->b2 = q->b0;
    q->a1 = -2 * c / a0; q->a2 = (1 - al) / a0; q->z1 = q->z2 = 0;
}
static inline double bq_run(Biquad *q, double x) {
    double y = q->b0 * x + q->z1;
    q->z1 = q->b1 * x - q->a1 * y + q->z2;
    q->z2 = q->b2 * x - q->a2 * y;
    return y;
}

typedef struct { float *v; int n, cap; } FVec;
static void fv_push(FVec *f, float x) {
    if (f->n == f->cap) { f->cap = f->cap ? f->cap * 2 : 4096; f->v = realloc(f->v, f->cap * sizeof(float)); }
    f->v[f->n++] = x;
}

struct Analyzer {
    int     rate;
    Track  *pub;
    Biquad  w_lp, w_hp;          /* waveform bands: <250 Hz, >2.5 kHz */
    Biquad  k_lp1, k_lp2;        /* kick band, 4th order ~120 Hz */
    Biquad  h_hp;                /* onset high band > 3 kHz */

    /* waveform */
    double  col_len, col_acc;
    float   pk[NBANDS];
    uint8_t *wave; int wcols, wcap;

    /* onset envelope */
    double  hop_len, hop_acc;
    double  e_low, e_hi; int e_n;
    FVec    env_low, env_hi;

    /* fine kick envelope */
    double  fine_len, fine_acc, f_sum; int f_n;
    FVec    fine;

    int64_t frames;
    int64_t first_audible;       /* -1 until found */
    KeyDet *kd;                  /* key detection, when wanted (analyzer_want_key) */
};

Analyzer *analyzer_new(int rate, Track *publish_to) {
    Analyzer *a = calloc(1, sizeof *a);
    a->rate = rate; a->pub = publish_to;
    bq_lp(&a->w_lp, 250, rate, 0.707);
    bq_hp(&a->w_hp, 2500, rate, 0.707);
    bq_lp(&a->k_lp1, 120, rate, 0.707);
    bq_lp(&a->k_lp2, 120, rate, 0.707);
    bq_hp(&a->h_hp, 3000, rate, 0.707);
    a->col_len  = rate / WAVE_CPS;
    a->hop_len  = rate / ENV_RATE;
    a->fine_len = rate / FINE_RATE;
    a->first_audible = -1;
    return a;
}

static void wave_push(Analyzer *a) {
    if (a->wcols == a->wcap) {
        a->wcap = a->wcap ? a->wcap * 2 : 16384;
        a->wave = realloc(a->wave, (size_t)a->wcap * NBANDS);
    }
    uint8_t *c = a->wave + (size_t)a->wcols * NBANDS;
    for (int b = 0; b < NBANDS; b++) {
        float v = a->pk[b] * 170.f;                          /* 1.5 FS -> 255 */
        c[b] = v > 255.f ? 255 : (uint8_t)v;
        a->pk[b] = 0;
    }
    if (a->pub && a->pub->wave && a->wcols < MAX_WAVE_COLS) {
        memcpy(a->pub->wave + (size_t)a->wcols * NBANDS, c, NBANDS);
        atomic_store_explicit(&a->pub->wave_cols, a->wcols + 1, memory_order_release);
    }
    a->wcols++;
}

void analyzer_feed(Analyzer *a, const int16_t *s, int frames) {
    const float thr = 0.004f * 32768.f;                     /* -48 dBFS */
    for (int i = 0; i < frames; i++) {
        float l = s[2 * i], r = s[2 * i + 1];
        if (a->first_audible < 0 && (fabsf(l) > thr || fabsf(r) > thr)) a->first_audible = a->frames;
        double x = (l + r) * (0.5 / 32768.0);

        /* waveform bands */
        double lo = bq_run(&a->w_lp, x), hi = bq_run(&a->w_hp, x), mid = x - lo - hi;
        float alo = fabs(lo), ami = fabs(mid), ahi = fabs(hi);
        if (alo > a->pk[BAND_LOW])  a->pk[BAND_LOW]  = alo;
        if (ami > a->pk[BAND_MID])  a->pk[BAND_MID]  = ami;
        if (ahi > a->pk[BAND_HIGH]) a->pk[BAND_HIGH] = ahi;
        if (++a->col_acc >= a->col_len) { a->col_acc -= a->col_len; wave_push(a); }

        /* onset bands */
        double k = bq_run(&a->k_lp2, bq_run(&a->k_lp1, x));
        double h = bq_run(&a->h_hp, x);
        a->e_low += k * k; a->e_hi += h * h; a->e_n++;
        if (++a->hop_acc >= a->hop_len) {
            a->hop_acc -= a->hop_len;
            fv_push(&a->env_low, (float)log(1e-9 + a->e_low / a->e_n));
            fv_push(&a->env_hi,  (float)log(1e-9 + a->e_hi  / a->e_n));
            a->e_low = a->e_hi = 0; a->e_n = 0;
        }
        a->f_sum += x * x; a->f_n++;                         /* full-band energy */
        if (++a->fine_acc >= a->fine_len) {
            a->fine_acc -= a->fine_len;
            fv_push(&a->fine, (float)(a->f_sum / a->f_n));
            a->f_sum = 0; a->f_n = 0;
        }
        a->frames++;
    }
    if (a->kd) keydet_feed(a->kd, s, frames);
}

void analyzer_want_key(Analyzer *a, int on) {
    if (on && !a->kd && a->frames == 0) a->kd = keydet_new(a->rate);
    else if (!on && a->kd) { keydet_free(a->kd); a->kd = NULL; }
}

/* ---- tempo ------------------------------------------------------------- */

/* Sharpness of the onset curve folded at period P (in envelope samples):
 * peak of a smoothed phase histogram over its mean. Also returns the peak
 * phase in samples. */
/* smoothed onset histogram over one period P (bins <= 256) */
static void fold_hist(const float *o, int n, double P, int bins, double *s) {
    double h[256] = {0};
    double inv = bins / P;
    for (int t = 0; t < n; t++) {
        if (o[t] <= 0) continue;
        double pos = fmod(t * inv, bins);
        int b0 = (int)pos; double fr = pos - b0;
        h[b0] += o[t] * (1 - fr);
        h[(b0 + 1) % bins] += o[t] * fr;
    }
    for (int b = 0; b < bins; b++) s[b] = 0.25 * h[(b + bins - 1) % bins] + 0.5 * h[b] + 0.25 * h[(b + 1) % bins];
}

static double fold_score(const float *o, int n, double P, int bins, double *phase_out) {
    double h[256] = {0};
    double inv = bins / P;
    for (int t = 0; t < n; t++) {
        if (o[t] <= 0) continue;
        double pos = fmod(t * inv, bins);
        int b0 = (int)pos; double fr = pos - b0;
        h[b0] += o[t] * (1 - fr);
        h[(b0 + 1) % bins] += o[t] * fr;
    }
    double best = -1, mean = 0; int bi = 0;
    double s[256];
    for (int b = 0; b < bins; b++) {
        s[b] = 0.25 * h[(b + bins - 1) % bins] + 0.5 * h[b] + 0.25 * h[(b + 1) % bins];
        mean += s[b];
    }
    mean /= bins;
    for (int b = 0; b < bins; b++) if (s[b] > best) { best = s[b]; bi = b; }
    if (phase_out) {
        /* parabolic interpolation around the peak bin */
        double ym = s[(bi + bins - 1) % bins], y0 = s[bi], yp = s[(bi + 1) % bins];
        double den = ym - 2 * y0 + yp, d = den != 0 ? 0.5 * (ym - yp) / den : 0;
        if (d > 0.5) d = 0.5; if (d < -0.5) d = -0.5;
        *phase_out = (bi + d) / bins * P;
    }
    return mean > 0 ? best / mean : 0;
}


/* best fold score near T: a 0.05 BPM sweep over T +-span, then +-0.08 in 0.004 steps */
static double refine_t(const float *o, int n, double T, double span, double *score) {
    double best = -1, bt = T;
    for (double b = T * (1 - span); b < T * (1 + span); b += 0.05) {
        double sc = fold_score(o, n, 60 * ENV_RATE / b, 64, NULL);
        if (sc > best) { best = sc; bt = b; }
    }
    double b0 = bt;
    for (double b = b0 - 0.08; b < b0 + 0.08; b += 0.004) {
        double sc = fold_score(o, n, 60 * ENV_RATE / b, 64, NULL);
        if (sc > best) { best = sc; bt = b; }
    }
    if (score) *score = best;
    return bt;
}

/* how much of the beat's onset energy sits on the off-beat (half a beat later) */
static double offbeat_ratio(const float *o, int n, double T) {
    double s[96]; fold_hist(o, n, 60 * ENV_RATE / T, 96, s);
    int i = 0; for (int b = 1; b < 96; b++) if (s[b] > s[i]) i = b;
    double off = 0; for (int d = -3; d <= 3; d++) { double v = s[(i + 48 + d + 96) % 96]; if (v > off) off = v; }
    return s[i] > 0 ? off / s[i] : 0;
}

_Atomic int g_bpm_lo;                                     /* 0 = AUTO */

static double acf_at(const double *acf, int len, double L) {      /* linear interpolation */
    int i = (int)L; double f = L - i;
    return i + 1 < len ? acf[i] * (1 - f) + acf[i + 1] * f : 0;
}

static int cmp_f(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

int analyzer_finish(Analyzer *a, AnalysisResult *r) {
    memset(r, 0, sizeof *r);
    if (a->kd) { r->key = keydet_finish(a->kd, &r->key_conf); r->key_done = 1; }
    if (a->col_acc > 0) wave_push(a);
    r->duration = (double)a->frames / a->rate;
    r->audio_start = a->first_audible >= 0 ? (double)a->first_audible / a->rate : 0;

    /* waveform gain from the 99.5th percentile column */
    if (a->wcols > 0) {
        int n = a->wcols; float *mx = malloc(n * sizeof(float));
        for (int i = 0; i < n; i++) {
            uint8_t *c = a->wave + (size_t)i * NBANDS;
            int m = c[0]; if (c[1] > m) m = c[1]; if (c[2] > m) m = c[2];
            mx[i] = m;
        }
        qsort(mx, n, sizeof(float), cmp_f);
        float p = mx[(int)(n * 0.995)];
        free(mx);
        r->wave_gain = p > 1 ? 235.f / p : 1.f;
        if (r->wave_gain > 8.f) r->wave_gain = 8.f;
        if (r->wave_gain < 0.8f) r->wave_gain = 0.8f;
        r->wave = a->wave; r->wave_cols = a->wcols;
        a->wave = NULL;
    }

    int n = a->env_low.n;
    if (n < (int)(ENV_RATE * 8)) return -1;                 /* < 8 s: no tempo */

    /* onset curve: rectified log-energy flux, local mean removed */
    float *o = calloc(n, sizeof(float));
    for (int t = 1; t < n; t++) {
        float dl = a->env_low.v[t] - a->env_low.v[t - 1];
        float dh = a->env_hi.v[t]  - a->env_hi.v[t - 1];
        o[t] = (dl > 0 ? dl : 0) + 0.5f * (dh > 0 ? dh : 0);
    }
    {
        int W = (int)(ENV_RATE * 0.5);
        float *m = calloc(n, sizeof(float));
        double acc = 0;
        for (int t = 0; t < n; t++) {
            acc += o[t]; if (t >= W) acc -= o[t - W];
            m[t] = acc / (t < W ? t + 1 : W);
        }
        for (int t = 0; t < n; t++) { float v = o[t] - m[t]; o[t] = v > 0 ? v : 0; }
        free(m);
    }

    if (getenv("OD2_DUMP_ONSET")) {                        /* analysis research: dump the onset curves */
        FILE *df = fopen(getenv("OD2_DUMP_ONSET"), "wb");
        if (df) {
            fwrite(&n, sizeof n, 1, df); fwrite(o, sizeof(float), n, df);
            for (int t = 0; t < n; t++) { float dl = t ? a->env_low.v[t] - a->env_low.v[t - 1] : 0; float v = dl > 0 ? dl : 0; fwrite(&v, sizeof v, 1, df); }
            fclose(df);
        }
    }
    /* kick-band onsets alone (same treatment): used to tell the octave */
    float *ol = calloc(n, sizeof(float));
    for (int t = 1; t < n; t++) { float dl = a->env_low.v[t] - a->env_low.v[t - 1]; ol[t] = dl > 0 ? dl : 0; }
    {
        int W = (int)(ENV_RATE * 0.5);
        float *m = calloc(n, sizeof(float));
        double acc = 0;
        for (int t = 0; t < n; t++) {
            acc += ol[t]; if (t >= W) acc -= ol[t - W];
            m[t] = acc / (t < W ? t + 1 : W);
        }
        for (int t = 0; t < n; t++) { float v = ol[t] - m[t]; ol[t] = v > 0 ? v : 0; }
        free(m);
    }

    /* Tempo, 60-260 BPM, in three steps (tuned on house, techno, psytrance,
     * hardstyle, hardcore / frenchcore up to 245, drum & bass, dubstep, hip-hop):
     * 1. candidates: the strongest autocorrelation peaks, with their doubles
     *    and halves, each refined to its sharpest fold over the whole track;
     * 2. family: candidates an octave apart are one family; the family whose
     *    beats line up sharpest wins (this rejects the 2/3 and 4/3 tempos that
     *    off-beat hats and bass create);
     * 3. octave: start in 88-176 BPM and double while the off-beat holds the
     *    same kick (kick-band onsets on the half beat >= 70 % of the beat, and
     *    the kick pattern folds >= 1.2x sharper at the double) -- that is a
     *    fast track (hardstyle, hardcore, frenchcore), not off-beat bass. */
    const double TMIN = 60, TMAX = 262;
    int lacf = (int)(60 * ENV_RATE / TMIN) + 3;
    double *acf = calloc(lacf + 1, sizeof(double));
    for (int L = 1; L <= lacf && L < n; L++) {
        double sum = 0;
        for (int t = 0; t + L < n; t++) sum += o[t] * o[t + L];
        acf[L] = sum / (n - L);
    }
    enum { NG = 809, NPK = 6, NC = NPK * 3, NF = NC };
    double gv[NG], cand[NC]; int nc = 0;
    for (int g = 0; g < NG; g++) gv[g] = acf_at(acf, lacf + 1, 60 * ENV_RATE / (TMIN + g * 0.25));
    int pk[NPK]; int np = 0;
    for (int k = 0; k < NPK; k++) {                         /* top local maxima, best first */
        int bi = -1;
        for (int g = 1; g < NG - 1; g++) {
            if (gv[g] < gv[g - 1] || gv[g] < gv[g + 1]) continue;
            int used = 0; for (int q = 0; q < np; q++) if (pk[q] == g) used = 1;
            if (!used && (bi < 0 || gv[g] > gv[bi])) bi = g;
        }
        if (bi < 0) break;
        pk[np++] = bi;
    }
    free(acf);
    for (int k = 0; k < np; k++)
        for (int m = 0; m < 3; m++) {
            double t = (TMIN + pk[k] * 0.25) * (m == 0 ? 0.5 : m == 1 ? 1 : 2);
            if (t < TMIN || t > TMAX - 2) continue;
            int dup = 0; for (int q = 0; q < nc; q++) if (fabs(cand[q] / t - 1) < 0.001) dup = 1;
            if (!dup) cand[nc++] = t;
        }
    double fam_b[NF], fam_s[NF]; int nf = 0;
    for (int q = 0; q < nc; q++) {
        double sc, t = refine_t(o, n, cand[q], 0.012, &sc), b = t;
        while (b < 88) b *= 2;
        while (b >= 176) b /= 2;
        int f = 0; while (f < nf && fabs(fam_b[f] / b - 1) >= 0.01) f++;
        if (f == nf) { fam_b[nf] = b; fam_s[nf] = sc; nf++; } else if (sc > fam_s[f]) fam_s[f] = sc;
    }
    double bb = 120;
    if (nf) {
        int f = 0; for (int q = 1; q < nf; q++) if (fam_s[q] > fam_s[f]) f = q;
        bb = refine_t(o, n, fam_b[f], 0.006, NULL);
        int lo = atomic_load(&g_bpm_lo);
        if (lo > 0) {                                   /* a range chosen in Settings: put it there */
            double b0 = bb;
            while (bb < lo) bb *= 2;
            while (bb >= 2 * lo) bb /= 2;
            if (bb != b0) bb = refine_t(o, n, bb, 0.003, NULL);
        } else while (2 * bb <= TMAX) {
            double sl, sl2, rl = offbeat_ratio(ol, n, bb);
            refine_t(ol, n, bb, 0.003, &sl); refine_t(ol, n, 2 * bb, 0.003, &sl2);
            if (getenv("OD2_DEBUG_TEMPO")) fprintf(stderr, "  octave check %.2f: off-beat kick %.2f, gain %.2f\n", bb, rl, sl > 0 ? sl2 / sl : 0);
            if (rl >= 0.7 && sl > 0 && sl2 / sl >= 1.2) bb = refine_t(o, n, 2 * bb, 0.003, NULL);
            else break;
        }
    }
    free(ol);
    double bpm0 = bb;
    double fb = bb, fs = -1;
    for (double b = bb - 0.08; b <= bb + 0.08; b += 0.002) {
        double sc = fold_score(o, n, 60 * ENV_RATE / b, 64, NULL);
        if (sc > fs) { fs = sc; fb = b; }
    }
    /* Snap to an integer (or .5) BPM when the difference could not be told
     * apart over this track anyway: total drift across all its beats under
     * 0.04 beats (~18 ms). A real 127.5 drifts by beats, so it never snaps.
     * Comparing fold scores instead is unreliable: the score ripples as the
     * peak straddles histogram bins. */
    double nbeats = (r->duration * fb) / 60.0;
    double snaps[2] = { round(fb), round(fb * 2) / 2 };
    for (int i = 0; i < 2; i++) {
        double drift = fabs(snaps[i] - fb) * nbeats / fb;
        if (drift < 0.04) { fb = snaps[i]; fs = fold_score(o, n, 60 * ENV_RATE / fb, 64, NULL); break; }
    }
    if (getenv("OD2_DEBUG_TEMPO"))
        fprintf(stderr, "  coarse %.2f, fold %.3f, final %.4f score %.3f\n", bpm0, bb, fb, fs);
    r->bpm = fb;
    r->confidence = fs;

    /* phase: peak of the folded histogram (the MODE of the onsets -- robust
     * to side-chain pumping that drags any mean-based phase) */
    double P = 60 * ENV_RATE / fb, ph = 0;
    fold_score(o, n, P, 128, &ph);
    free(o);
    double period = 60.0 / fb;
    /* flux at hop t marks energy that arrived during hop t: centre of hop */
    double t0 = ph / ENV_RATE + 0.5 / ENV_RATE;

    /* Pull onto the attacks. A kick's low band keeps building for ~40 ms
     * after the hit, so its steepest rise is the BODY, not the beat. The hit
     * itself is a broadband click: the steepest rise of log full-band energy
     * at 1 ms resolution. Median over all beats. */
    if (a->fine.n > 100) {
        int fn = a->fine.n;
        float *f = malloc(fn * sizeof(float));
        for (int i = 0; i < fn; i++) f[i] = logf(a->fine.v[i] + 1e-6f);
        for (int pass = 0; pass < 2; pass++) {
            int nb = 0, cap = (int)(r->duration / period) + 8;
            float *offs = malloc(cap * sizeof(float));
            for (double t = fmod(t0, period); t < r->duration && nb < cap; t += period) {
                int c = (int)(t * FINE_RATE);
                int lo = c - 40, hi = c + 40;
                if (lo < 2 || hi >= fn - 1) continue;
                float bd = 0; int bi = -1; float peak = -99;
                for (int i = lo; i <= hi; i++) {
                    float d = f[i + 1] - f[i - 2];
                    if (d > bd) { bd = d; bi = i; }
                    if (f[i] > peak) peak = f[i];
                }
                /* a real hit: > -40 dB and a jump of > ~6 dB */
                if (bi >= 0 && peak > -9.2f && bd > 1.4f) offs[nb++] = (float)(bi / FINE_RATE - t);
            }
            if (nb > 16) {
                qsort(offs, nb, sizeof(float), cmp_f);
                t0 += offs[nb / 2];
            }
            free(offs);
        }
        free(f);
    }
    t0 = fmod(t0, period); if (t0 < 0) t0 += period;

    if (getenv("OD2_DEBUG_DRIFT") && a->fine.n > 100) {
        /* median attack offset per third of the track, with the final grid */
        int fn = a->fine.n;
        for (int third = 0; third < 3; third++) {
            double from = r->duration * third / 3, to = r->duration * (third + 1) / 3;
            float offs[4096]; int nb = 0;
            for (double t = t0; t < r->duration && nb < 4096; t += period) {
                if (t < from || t >= to) continue;
                int c = (int)(t * FINE_RATE), lo = c - 40, hi = c + 40;
                if (lo < 2 || hi >= fn - 1) continue;
                float bd = 0; int bi = -1; float peak = -99;
                for (int i = lo; i <= hi; i++) {
                    float d = logf(a->fine.v[i + 1] + 1e-6f) - logf(a->fine.v[i - 2] + 1e-6f);
                    if (d > bd) { bd = d; bi = i; }
                    float lv = logf(a->fine.v[i] + 1e-6f); if (lv > peak) peak = lv;
                }
                if (bi >= 0 && peak > -9.2f && bd > 1.4f) offs[nb++] = (float)(bi / FINE_RATE - t);
            }
            qsort(offs, nb, sizeof(float), cmp_f);
            fprintf(stderr, "  third %d: %3d beats, median attack offset %+6.1f ms (IQR %+.1f..%+.1f)\n", third, nb,
                    nb ? offs[nb / 2] * 1000 : 0, nb ? offs[nb / 4] * 1000 : 0, nb ? offs[3 * nb / 4] * 1000 : 0);
        }
    }

    /* bar origin: first grid beat at or after the first sound */
    double fbt = t0;
    while (fbt < r->audio_start - 0.03) fbt += period;
    r->first_beat = fbt;
    r->default_cue = (fbt - r->audio_start < 4 * period) ? fbt : r->audio_start;
    return 0;
}

void analyzer_free(Analyzer *a) {
    if (!a) return;
    free(a->wave); free(a->env_low.v); free(a->env_hi.v); free(a->fine.v);
    keydet_free(a->kd);
    free(a);
}

/* ---- musical key ------------------------------------------------------------
 * Fed the same decoded stream as the tempo analysis (or on its own for a
 * track whose analysis is cached but has no key yet). Nothing keeps the PCM:
 * memory is one FFT frame plus the averaged spectrum.
 *
 *  1. mono, decimated to ~5.5 kHz in two steps: sums of 4 samples (cheap,
 *     -10 dB and more where it folds), then a 4th-order Butterworth low-pass
 *     at 0.42 x the final rate and every 2nd sample (44.1 kHz / 8);
 *  2. 8192-point Hann frames (1.5 s, hop 0.74 s), magnitude spectrum
 *     50-1800 Hz (A1 .. A6 and a bit: 5.2 octaves, 0.67 Hz per bin);
 *     frames under -55 dBFS are skipped (silence, fades);
 *  3. each frame is whitened (minus the local mean over +-1/6 octave,
 *     so drums and noise do not count, peaks do) and normalised, so loud
 *     and quiet parts weigh the same; the frames are summed per bin;
 *  4. at the end the bins fold into 120 pitch-class bins (10 cents each),
 *     the tuning is taken as the circular mean of where the energy sits
 *     inside the semitone (+-50 cents), and the 120 bins fold into a
 *     12-bin chroma centred on that tuning (cosine weights, +-50 cents);
 *  5. the chroma, squared (the strongest pitch classes count most), is
 *     correlated (Pearson) with 24 rotated key profiles: Temperley's revised
 *     Kostka-Payne profiles as Essentia ships them ("temperley"), minor
 *     scores x 1.02. Tried on a 300-track test library against Mixxx's keys:
 *     Essentia "edma", Shaath (libKeyFinder) and Krumhansl agreed less
 *     (see docs/ARCHITECTURE.md). Best correlation < 0.35, or < 0.45 on a
 *     flat chroma (drums, noise, speech): no key.
 * Keys are Mixxx's ChromaticKey numbers: 1-12 C..B major, 13-24 C..B minor. */
#define KD_N    8192
#define KD_H    4096
#define KD_FLO  50.0
#define KD_FHI  1800.0
#define KD_FINE 120                            /* pitch-class bins of 10 cents */

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } BqF;
static void bqf_lp(BqF *q, double f, double rate, double Q) {
    double w = 2 * M_PI * f / rate, c = cos(w), al = sin(w) / (2 * Q), a0 = 1 + al;
    q->b0 = (float)((1 - c) / 2 / a0); q->b1 = (float)((1 - c) / a0); q->b2 = q->b0;
    q->a1 = (float)(-2 * c / a0); q->a2 = (float)((1 - al) / a0); q->z1 = q->z2 = 0;
}
static inline float bqf_run(BqF *q, float x) {
    float y = q->b0 * x + q->z1;
    q->z1 = q->b1 * x - q->a1 * y + q->z2;
    q->z2 = q->b2 * x - q->a2 * y;
    return y;
}

struct KeyDet {
    int     d1, d2, ph1, ph2;                  /* decimation: box sums of d1 samples, then every d2-th */
    float   box;
    double  fs;                                /* decimated rate */
    BqF     lp[2];
    float   buf[KD_N]; int fill;
    float   win[KD_N];
    float   cs[KD_N / 4], sn[KD_N / 4];        /* twiddles of the N/2 complex FFT */
    float  *pc, *ps;                           /* per used bin: the real-FFT post twiddle */
    int     rev[KD_N / 2];
    float   zr[KD_N / 2], zi[KD_N / 2];
    int     kmin, kmax, nb;                    /* spectrum bins used */
    float  *mag, *pre, *wh, *acc, *acc_raw;    /* per bin: this frame, prefix sums, whitened, sum of whitened frames, of raw frames */
    int    *wlo, *whi;                         /* whitening window per bin */
    int     frames, used;
};

KeyDet *keydet_new(int rate) {
    KeyDet *k = calloc(1, sizeof *k);
    if (!k) return NULL;
    int dec = (int)lround(rate / 5512.5); if (dec < 1) dec = 1;
    k->d1 = dec >= 8 ? dec / 2 : 1; k->d2 = dec / k->d1;    /* 44.1 kHz: 4 x 2, 48 kHz: 4 x 2 (6 kHz) */
    k->fs = (double)rate / (k->d1 * k->d2);
    double fc = 0.42 * k->fs, r1 = (double)rate / k->d1;
    bqf_lp(&k->lp[0], fc, r1, 0.5412); bqf_lp(&k->lp[1], fc, r1, 1.3066);   /* 4th-order Butterworth */
    for (int i = 0; i < KD_N; i++) k->win[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / KD_N);
    int M = KD_N / 2, bits = 0; while ((1 << bits) < M) bits++;
    for (int i = 0; i < M; i++) { int r = 0; for (int b = 0; b < bits; b++) if (i >> b & 1) r |= 1 << (bits - 1 - b); k->rev[i] = r; }
    for (int i = 0; i < M / 2; i++) { k->cs[i] = cosf(2 * (float)M_PI * i / M); k->sn[i] = -sinf(2 * (float)M_PI * i / M); }
    k->kmin = (int)ceil(KD_FLO * KD_N / k->fs);
    double fhi = KD_FHI < 0.45 * k->fs ? KD_FHI : 0.45 * k->fs;
    k->kmax = (int)floor(fhi * KD_N / k->fs);
    k->nb = k->kmax - k->kmin + 1;
    k->mag = calloc(k->nb, sizeof(float)); k->pre = calloc(k->nb + 1, sizeof(float)); k->wh = calloc(k->nb, sizeof(float));
    k->acc = calloc(k->nb, sizeof(float)); k->acc_raw = calloc(k->nb, sizeof(float));
    k->wlo = calloc(k->nb, sizeof(int)); k->whi = calloc(k->nb, sizeof(int));
    k->pc = calloc(k->nb, sizeof(float)); k->ps = calloc(k->nb, sizeof(float));
    if (!k->pc || !k->ps || !k->mag || !k->pre || !k->wh || !k->acc || !k->acc_raw || !k->wlo || !k->whi) { keydet_free(k); return NULL; }
    const double r6 = pow(2.0, 1.0 / 6);
    for (int b = 0; b < k->nb; b++) {
        double kk = k->kmin + b;
        int lo = (int)floor(kk / r6) - k->kmin, hi = (int)ceil(kk * r6) - k->kmin;
        k->wlo[b] = lo < 0 ? 0 : lo; k->whi[b] = hi >= k->nb ? k->nb - 1 : hi;
        double ang = -2 * M_PI * kk / KD_N;
        k->pc[b] = (float)cos(ang); k->ps[b] = (float)sin(ang);
    }
    return k;
}

void keydet_free(KeyDet *k) {
    if (!k) return;
    free(k->mag); free(k->pre); free(k->wh); free(k->acc); free(k->acc_raw); free(k->wlo); free(k->whi); free(k->pc); free(k->ps);
    free(k);
}

/* in-place radix-2 complex FFT of size KD_N/2 */
static void kd_fft(KeyDet *k) {
    int M = KD_N / 2;
    float *re = k->zr, *im = k->zi;
    for (int i = 0; i < M; i++) { int j = k->rev[i]; if (j > i) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; } }
    for (int len = 2; len <= M; len <<= 1) {
        int half = len >> 1, step = M / len;
        for (int s = 0; s < M; s += len)
            for (int j = 0; j < half; j++) {
                float wr = k->cs[j * step], wi = k->sn[j * step];
                int a = s + j, b = a + half;
                float tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
            }
    }
}

static void kd_frame(KeyDet *k) {
    k->frames++;
    double e = 0;
    for (int i = 0; i < KD_N; i++) e += (double)k->buf[i] * k->buf[i];
    if (e / KD_N < 3.2e-6) return;                       /* < -55 dBFS: silence */
    int M = KD_N / 2;
    for (int i = 0; i < M; i++) { k->zr[i] = k->buf[2 * i] * k->win[2 * i]; k->zi[i] = k->buf[2 * i + 1] * k->win[2 * i + 1]; }
    kd_fft(k);
    /* the real spectrum from the packed complex one */
    double tot = 0;
    for (int b = 0; b < k->nb; b++) {
        int q = k->kmin + b, p = (M - q) & (M - 1);
        float ar = k->zr[q], ai = k->zi[q], br = k->zr[p], bi = -k->zi[p];   /* Z[q], conj(Z[M-q]) */
        float er = 0.5f * (ar + br), ei = 0.5f * (ai + bi);                    /* even part */
        float orr = 0.5f * (ai - bi), oi = -0.5f * (ar - br);                  /* odd part: (Z - conj) / 2i */
        float c = k->pc[b], s = k->ps[b];
        float xr = er + orr * c - oi * s, xi = ei + orr * s + oi * c;
        float m = sqrtf(xr * xr + xi * xi);
        k->mag[b] = m; tot += m;
    }
    if (tot <= 0) return;
    k->pre[0] = 0;
    for (int b = 0; b < k->nb; b++) k->pre[b + 1] = k->pre[b] + k->mag[b];
    double wt = 0;
    for (int b = 0; b < k->nb; b++) {                    /* whitened: what stands above its neighbourhood */
        float mean = (k->pre[k->whi[b] + 1] - k->pre[k->wlo[b]]) / (k->whi[b] - k->wlo[b] + 1);
        float v = k->mag[b] - mean; if (v < 0) v = 0;
        k->wh[b] = v;
        wt += v;
    }
    if (wt <= 0) return;
    float inv = (float)(1.0 / wt), invr = (float)(1.0 / tot);
    for (int b = 0; b < k->nb; b++) { k->acc[b] += k->wh[b] * inv; k->acc_raw[b] += k->mag[b] * invr; }
    k->used++;
}

void keydet_feed(KeyDet *k, const int16_t *s, int frames) {
    const float sc = 0.5f / 32768.f;
    for (int i = 0; i < frames; i++) {
        k->box += s[2 * i] + s[2 * i + 1];
        if (++k->ph1 < k->d1) continue;
        float x = k->box * (sc / k->d1);
        k->box = 0; k->ph1 = 0;
        x = bqf_run(&k->lp[1], bqf_run(&k->lp[0], x));
        if (++k->ph2 < k->d2) continue;
        k->ph2 = 0;
        k->buf[k->fill++] = x;
        if (k->fill == KD_N) {
            kd_frame(k);
            memmove(k->buf, k->buf + KD_H, sizeof(float) * (KD_N - KD_H));
            k->fill = KD_N - KD_H;
        }
    }
}

/* Temperley's revised profiles, as in Essentia's Key algorithm ("temperley"), tonic first */
static const double KP_MAJ[12] = { 5.0, 2.0, 3.5, 2.0, 4.5, 4.0, 2.0, 4.5, 2.0, 3.5, 1.5, 4.0 };
static const double KP_MIN[12] = { 5.0, 2.0, 3.5, 4.5, 2.0, 4.0, 2.0, 4.5, 3.5, 2.0, 1.5, 4.0 };
#define KP_MINOR_BIAS 1.02
#define KP_MIN_CORR   0.35

static double pearson(const double *x, const double *p, int rot) {
    double mx = 0, mp = 0;
    for (int i = 0; i < 12; i++) { mx += x[i]; mp += p[i]; }
    mx /= 12; mp /= 12;
    double sxy = 0, sxx = 0, spp = 0;
    for (int i = 0; i < 12; i++) {
        double a = x[(i + rot) % 12] - mx, b = p[i] - mp;
        sxy += a * b; sxx += a * a; spp += b * b;
    }
    return sxx > 0 && spp > 0 ? sxy / sqrt(sxx * spp) : 0;
}

/* the 12-bin chroma (C = 0) of a summed spectrum, tuning-corrected */
static void kd_chroma(const KeyDet *k, const float *acc, double *chroma, double *tuning_cents) {
    double fine[KD_FINE] = { 0 };
    for (int b = 0; b < k->nb; b++) {
        double f = (k->kmin + b) * k->fs / KD_N;
        double p = 12 * log2(f / 440.0) + 69;            /* MIDI pitch */
        double pc = fmod(p, 12.0) * (KD_FINE / 12); if (pc < 0) pc += KD_FINE;
        int i0 = (int)pc; double fr = pc - i0;
        fine[i0 % KD_FINE] += acc[b] * (1 - fr);
        fine[(i0 + 1) % KD_FINE] += acc[b] * fr;
    }
    /* tuning: circular mean of the position inside the semitone */
    double sx = 0, sy = 0;
    for (int i = 0; i < KD_FINE; i++) {
        double a = 2 * M_PI * (i % (KD_FINE / 12)) / (KD_FINE / 12.0);
        sx += fine[i] * cos(a); sy += fine[i] * sin(a);
    }
    double off = atan2(sy, sx) / (2 * M_PI) * (KD_FINE / 12.0);   /* fine bins, -5 .. +5 */
    if (tuning_cents) *tuning_cents = off * 1200.0 / KD_FINE;
    for (int c = 0; c < 12; c++) {
        double s = 0, centre = c * (KD_FINE / 12) + off;
        for (int d = -KD_FINE / 24; d <= KD_FINE / 24; d++) {
            double pos = centre + d;
            int i = (int)floor(pos); double fr = pos - i;
            double v = fine[((i % KD_FINE) + KD_FINE) % KD_FINE] * (1 - fr) + fine[(((i + 1) % KD_FINE) + KD_FINE) % KD_FINE] * fr;
            s += v * (0.5 + 0.5 * cos(M_PI * d / (KD_FINE / 24.0 + 1)));
        }
        chroma[c] = s;
    }
}

int keydet_finish(KeyDet *k, double *confidence) {
    if (confidence) *confidence = 0;
    if (!k || k->used < 4) return 0;                    /* < ~4 s of sound */
    double ch[12];
    kd_chroma(k, k->acc, ch, NULL);
    double cmax = 0, csum = 0;                          /* how far the strongest pitch class stands out */
    for (int c = 0; c < 12; c++) { csum += ch[c]; if (ch[c] > cmax) cmax = ch[c]; }
    double peak = csum > 0 ? cmax * 12 / csum : 0;
    for (int c = 0; c < 12; c++) ch[c] *= ch[c];
    int best = 0; double bs = -2, second = -2;
    for (int r = 0; r < 12; r++)
        for (int m = 0; m < 2; m++) {
            double s = pearson(ch, m ? KP_MIN : KP_MAJ, r) * (m ? KP_MINOR_BIAS : 1.0);
            if (s > bs) { second = bs; bs = s; best = m ? 13 + r : 1 + r; }
            else if (s > second) second = s;
        }
    if (getenv("OD2_DEBUG_KEY")) fprintf(stderr, "  key: best %.3f, second %.3f, chroma peak %.3f\n", bs, second, peak);
    /* no tonal centre: a weak match on a flat chroma (drums only, noise, speech);
     * no real track of the 300 tried went below 0.45 */
    if (bs < KP_MIN_CORR || (bs < 0.45 && peak < 1.8)) return 0;
    if (confidence) *confidence = bs - second;
    return best;
}

/* research: the summed spectra, for tuning the key detection offline (keytest in main.c) */
void keydet_dump(const KeyDet *k, FILE *f) {
    int32_t h[4] = { k->kmin, k->nb, KD_N, k->used };
    double fs = k->fs;
    fwrite(h, sizeof h, 1, f); fwrite(&fs, sizeof fs, 1, f);
    fwrite(k->acc, sizeof(float), k->nb, f); fwrite(k->acc_raw, sizeof(float), k->nb, f);
}
