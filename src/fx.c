/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* Stick FX: one slot for stick UP and one for stick DOWN on each deck.
 *
 * Every effect here is cheap on purpose (a Cortex-A35 runs two decks of
 * WSOLA key lock beside them): a handful of multiply-adds per sample, no FFT,
 * no oversampling. A slot costs nothing while it is at rest; echo and reverb
 * keep ringing after the stick springs back (spill-over) and then go quiet.
 *
 * amount 0..1 comes from the stick (already scaled to the stick's real reach).
 * Tempo-based effects follow the deck's effective BPM and beat grid.
 */
#include "od2.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

const char *FX_NAMES[NFX] = { "OFF", "LOW-PASS", "HIGH-PASS", "ECHO", "REVERB", "ROLL", "GATE", "CRUSH", "FLANGER", "NOISE" };
const char *FX_SHORT[NFX] = { "OFF", "LPF", "HPF", "ECHO", "VERB", "ROLL", "GATE", "CRUSH", "FLANGE", "NOISE" };

#define ECHO_MAX (48000 * 3)
#define ROLL_MAX (48000 * 2)
static const int RV_COMB[4] = { 1116, 1188, 1277, 1356 };
static const int RV_AP[2]   = { 556, 441 };
#define RV_SPREAD 23

static void slot_init(FxSlot *s, int rate, int echo_max, int roll_max) {
    memset(s, 0, sizeof *s);
    s->type = -1; s->clear_pos = -1; s->f_fade = 1.f;
    s->eb_max = echo_max; s->ro_max = roll_max; s->bx_clr = -1; s->bx_type = -1;
    s->eb = calloc((size_t)echo_max * 2, sizeof(float));
    s->ro = calloc((size_t)roll_max * 2, sizeof(float));
    float sc = rate / 44100.f;
    int total = 0;
    for (int i = 0; i < 4; i++) { s->rc_len[i] = (int)(RV_COMB[i] * sc); total += s->rc_len[i]; }
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < 2; i++) { s->ra_len[c][i] = (int)((RV_AP[i] + c * RV_SPREAD) * sc); total += s->ra_len[c][i]; }
    s->rb = calloc((size_t)total + 8, sizeof(float));
    s->rng = 0x12345678u ^ (uint32_t)(uintptr_t)s;
}
void fx_init(FxSlot *s, int rate) { slot_init(s, rate, ECHO_MAX, ROLL_MAX); }

/* cutoff for the two filter effects; shared with the UI label */
float fx_filter_hz(int type, float a) {
    if (a < 0) a = 0; if (a > 1) a = 1;
    return type == FX_HPF ? 20.f * powf(800.f, a)          /* 20 Hz .. 16 kHz */
                          : 18000.f * powf(1.f / 900.f, a);  /* 18 kHz .. 20 Hz */
}

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float frand(uint32_t *r) {
    *r ^= *r << 13; *r ^= *r >> 17; *r ^= *r << 5;
    return (int32_t)*r * (1.0f / 2147483648.0f);
}
/* stick depth -> beat division, shared by ROLL and GATE */
static float division(float a) { return a < 0.35f ? 0.5f : a < 0.6f ? 0.25f : a < 0.85f ? 0.125f : 0.0625f; }
float fx_division(float a) { return division(a); }

/* zero big buffers a slice per block after a tail dies, so the next use
 * starts clean without a millisecond-long memset in one callback */
static void sweep_clear(FxSlot *s) {
    if (s->clear_pos < 0) return;
    int step = 8192, total = s->eb_max * 2;
    int e = s->clear_pos + step; if (e > total) e = total;
    memset(s->eb + s->clear_pos, 0, sizeof(float) * (size_t)(e - s->clear_pos));
    s->clear_pos = e >= total ? -1 : e;
}

static void reset_state(FxSlot *s, int type) {
    s->type = type; s->amt = 0; s->peak = 0; s->tail = 0;
    memset(s->f_ic, 0, sizeof s->f_ic); s->f_cut = 0; s->f_fade = 1.f; s->clear_pos = -1; s->send = 0;
    s->ed = 0; s->elp[0] = s->elp[1] = 0; s->ed_old = 0; s->exf = 0; s->e_div = 0; s->e_pend = 0; s->e_cnt = 0;
    memset(s->rc_lp, 0, sizeof s->rc_lp);
    s->r_state = 0; s->r_xf = 0;
    s->g_env = 1; s->c_ph = 0; s->fw = 0; s->n_ic[0] = s->n_ic[1] = 0;
    memset(s->fl, 0, sizeof s->fl);
    if (type == FX_ECHO) s->clear_pos = 0;          /* stale echo: clear lazily */
    if (type == FX_REVERB) {
        int total = 0; for (int i = 0; i < 4; i++) total += s->rc_len[i];
        for (int c = 0; c < 2; c++) for (int i = 0; i < 2; i++) total += s->ra_len[c][i];
        memset(s->rb, 0, sizeof(float) * (size_t)total);
    }
}

/* ---- filters: 24 dB/oct, the last 12 % of travel fades to silence --------- */
static void run_filter(FxSlot *s, int hp, float *buf, int n, int rate) {
    float a = s->amt;
    float wet = clampf((a - 0.02f) / 0.10f, 0, 1);
    float cut = fx_filter_hz(hp ? FX_HPF : FX_LPF, a);
    if (s->f_cut <= 0) s->f_cut = cut;
    s->f_cut = expf(logf(s->f_cut) + (logf(cut) - logf(s->f_cut)) * 0.3f);   /* glide */
    float fc = s->f_cut, nyq = rate * 0.45f; if (fc > nyq) fc = nyq;
    float g = tanf((float)M_PI * fc / rate);
    /* two stages: Q 0.54 and Q 1.5 -- Butterworth-ish with a little bite */
    const float K[2] = { 1.85f, 0.66f };
    float A1[2], A2[2], A3[2];
    for (int st = 0; st < 2; st++) { A1[st] = 1.f / (1.f + g * (g + K[st])); A2[st] = g * A1[st]; A3[st] = g * A2[st]; }
    float fade0 = s->f_fade, fade1 = a > 0.88f ? 1.f - (a - 0.88f) / 0.12f : 1.f;
    if (fade1 < 0) fade1 = 0;
    float fs = (fade1 - fade0) / n;
    for (int i = 0; i < n; i++) {
        float fade = fade0 + fs * (i + 1);
        for (int ch = 0; ch < 2; ch++) {
            float v = buf[2 * i + ch], x = v;
            for (int st = 0; st < 2; st++) {
                float *ic = s->f_ic[st][ch];
                float v3 = x - ic[1];
                float v1 = A1[st] * ic[0] + A2[st] * v3;
                float v2 = ic[1] + A2[st] * ic[0] + A3[st] * v3;
                ic[0] = 2 * v1 - ic[0]; ic[1] = 2 * v2 - ic[1];
                x = hp ? x - K[st] * v1 - v2 : v2;
            }
            buf[2 * i + ch] = (v + (x - v) * wet) * fade;
        }
    }
    s->f_fade = fade1;
}

/* ---- echo: ping-pong, beat-synced like ROLL, spill-over -------------------
 * Stick depth picks the delay: 1/2, 1/4, 1/8 or 1/16 of a beat at the deck's
 * current BPM. A new division must hold for ~70 ms before it takes over (so
 * the stick springing back does not sweep the tail through every division);
 * the switch crossfades two read taps over ~20 ms, so it never zips. Small
 * tempo moves (sync, nudges) glide the delay instead. */
static inline void echo_tap(const FxSlot *s, float d, float *yl, float *yr) {
    float rp = s->ew - d; if (rp < 0) rp += s->eb_max;
    int r0 = (int)rp; float fr = rp - r0; int r1 = r0 + 1 == s->eb_max ? 0 : r0 + 1;
    *yl = s->eb[2 * r0] + (s->eb[2 * r1] - s->eb[2 * r0]) * fr;
    *yr = s->eb[2 * r0 + 1] + (s->eb[2 * r1 + 1] - s->eb[2 * r0 + 1]) * fr;
}

static void run_echo(FxSlot *s, float *buf, int n, double bpm, int rate) {
    /* division: from the stick, debounced; kept as is once the stick is released
     * (Beat FX: from the BEAT buttons, at once -- the two taps crossfade) */
    if (s->div_fix > 0) s->e_div = s->div_fix;
    else if (s->target >= 0.04f) {
        float want = division(s->target);
        if (s->e_div <= 0) { s->e_div = want; s->e_cnt = 0; }
        else if (want != s->e_div) {
            if (want != s->e_pend) { s->e_pend = want; s->e_cnt = 0; }
            else if ((s->e_cnt += n) > rate * 0.07f) { s->e_div = want; s->e_cnt = 0; }
        } else s->e_cnt = 0;
    }
    float div = s->e_div > 0 ? s->e_div : 0.25f;
    float D = (float)(div * 60.0 / (bpm > 0 ? bpm : 120.0) * rate);
    if (D < 64) D = 64; if (D > s->eb_max - 4) D = s->eb_max - 4;
    if (s->ed <= 0) s->ed = D;
    if (s->exf <= 0 && fabsf(D - s->ed) > 0.03f * s->ed) { s->ed_old = s->ed; s->ed = D; s->exf = 1.f; }
    else if (s->exf <= 0) s->ed += (D - s->ed) * 0.08f;
    float xstep = 1.f / (0.02f * rate);
    /* send comes in over the first part of the push; repeats keep their level */
    float send0 = s->send, send1 = clampf((s->amt - 0.03f) / 0.15f, 0, 1);
    const float fb = 0.55f;
    for (int i = 0; i < n; i++) {
        float send = send0 + (send1 - send0) * (i + 1) / n;
        float yl, yr;
        echo_tap(s, s->ed, &yl, &yr);
        if (s->exf > 0) {
            float ol, orr; echo_tap(s, s->ed_old, &ol, &orr);
            yl = yl + (ol - yl) * s->exf; yr = yr + (orr - yr) * s->exf;
            s->exf -= xstep; if (s->exf < 0) s->exf = 0;
        }
        s->elp[0] += (yl - s->elp[0]) * 0.55f;                  /* darker repeats */
        s->elp[1] += (yr - s->elp[1]) * 0.55f;
        float in = (buf[2 * i] + buf[2 * i + 1]) * 0.5f * send;
        s->eb[2 * s->ew] = in + s->elp[1] * fb;                 /* L <- input + R */
        s->eb[2 * s->ew + 1] = s->elp[0] * fb;                  /* R <- L */
        if (++s->ew >= s->eb_max) s->ew = 0;
        buf[2 * i] += yl * 0.75f; buf[2 * i + 1] += yr * 0.75f;
    }
    s->send = send1;
}

/* ---- reverb: Freeverb-lite (4 combs, 2 allpasses per side), mono send ----- */
static void run_reverb(FxSlot *s, float *buf, int n) {
    float send0 = s->send, send1 = s->amt;
    float fb = 0.80f + 0.06f * s->peak, damp = 0.32f;
    if (s->div_fix > 0) {                              /* Beat FX: a longer beat, a longer reverb */
        fb = 0.85f + 0.035f * log2f(s->div_fix);       /* 1/4: 0.78 .. 1: 0.85 .. 4: 0.92 */
        if (fb < 0.76f) fb = 0.76f; if (fb > 0.93f) fb = 0.93f;
    }
    float *cb[4], *ab[2][2];
    float *p = s->rb;
    for (int i = 0; i < 4; i++) { cb[i] = p; p += s->rc_len[i]; }
    for (int c = 0; c < 2; c++) for (int i = 0; i < 2; i++) { ab[c][i] = p; p += s->ra_len[c][i]; }
    for (int i = 0; i < n; i++) {
        float send = send0 + (send1 - send0) * (i + 1) / n;
        float in = (buf[2 * i] + buf[2 * i + 1]) * 0.5f * send * 0.12f;
        float sum = 0;
        for (int k = 0; k < 4; k++) {
            int pos = s->rc_pos[k];
            float y = cb[k][pos];
            s->rc_lp[k] = y * (1 - damp) + s->rc_lp[k] * damp;
            cb[k][pos] = in + s->rc_lp[k] * fb;
            if (++pos >= s->rc_len[k]) pos = 0;
            s->rc_pos[k] = pos;
            sum += y;
        }
        for (int c = 0; c < 2; c++) {
            float x = sum;
            for (int k = 0; k < 2; k++) {
                int pos = s->ra_pos[c][k];
                float b = ab[c][k][pos];
                ab[c][k][pos] = x + b * 0.5f;
                x = b - x;
                if (++pos >= s->ra_len[c][k]) pos = 0;
                s->ra_pos[c][k] = pos;
            }
            buf[2 * i + c] = buf[2 * i + c] * (1.f - 0.2f * send) + x * 0.9f;
        }
    }
    s->send = send1;
}

/* ---- roll: loop a beat slice from the next grid line; deck keeps running -- */
static void run_roll(FxSlot *s, float *buf, int n, double bpm, double phase0, int rate) {
    float a = s->amt;
    double b = bpm > 0 ? bpm : 120.0;
    double bpf = b / 60.0 / rate;                     /* beats per output frame */
    float div = s->div_fix > 0 ? s->div_fix : division(a);
    int len = (int)(div * 60.0 / b * rate); if (len < 64) len = 64; if (len > s->ro_max) len = s->ro_max;
    if (a < 0.04f) { if (s->r_state == 3) s->r_xf = 1; s->r_state = 0; }
    else if (s->r_state == 0) { s->r_state = 1; s->r_div = div; s->r_slot = -1e18; }
    else if (div != s->r_div) {
        if (s->r_state == 3 && len <= s->r_cap) { s->r_len = len; s->r_div = div; if (s->r_pos >= len) s->r_pos %= len; }
        else { s->r_state = 1; s->r_div = div; s->r_slot = -1e18; }
    }
    for (int i = 0; i < n; i++) {
        float l = buf[2 * i], r = buf[2 * i + 1];
        if (s->r_state == 1) {
            /* start capturing on the next division line of the grid */
            int go = phase0 < -1e8;
            if (!go) {
                double slot = floor((phase0 + i * bpf) / s->r_div);
                if (s->r_slot > -1e17 && slot != s->r_slot) go = 1;
                s->r_slot = slot;
            }
            if (go) { s->r_state = 2; s->r_pos = 0; s->r_len = len; }
        }
        if (s->r_state == 2) {
            s->ro[2 * s->r_pos] = l; s->ro[2 * s->r_pos + 1] = r;
            if (++s->r_pos >= s->r_len) { s->r_state = 3; s->r_cap = s->r_len; s->r_pos = 0; }
        } else if (s->r_state == 3) {
            int fl = 48, p = s->r_pos;
            float e = p < fl ? (float)p / fl : p > s->r_len - fl ? (float)(s->r_len - p) / fl : 1.f;
            buf[2 * i] = s->ro[2 * p] * e; buf[2 * i + 1] = s->ro[2 * p + 1] * e;
            s->r_last[0] = buf[2 * i]; s->r_last[1] = buf[2 * i + 1];
            if (++s->r_pos >= s->r_len) s->r_pos = 0;
        }
        if (s->r_xf > 0) {                             /* back to the live deck */
            buf[2 * i] = l * (1 - s->r_xf) + s->r_last[0] * s->r_xf;
            buf[2 * i + 1] = r * (1 - s->r_xf) + s->r_last[1] * s->r_xf;
            s->r_xf -= 1.f / 96; if (s->r_xf < 0) s->r_xf = 0;
        }
    }
}

/* ---- gate: tempo-synced chop, depth grows with the stick ------------------- */
static void run_gate(FxSlot *s, float *buf, int n, double bpm, double phase0, int rate) {
    float a = s->amt, div = s->div_fix > 0 ? s->div_fix : division(a), depth = clampf(a * 1.6f, 0, 1);
    double b = bpm > 0 ? bpm : 120.0, bpf = b / 60.0 / rate;
    double ph = phase0 > -1e8 ? phase0 : s->g_ph;
    double x = ph / div; x -= floor(x);
    double inc = bpf / div;
    for (int i = 0; i < n; i++) {
        float open = x < 0.5 ? 1.f : 0.f;
        s->g_env += (open - s->g_env) * 0.08f;
        float gn = 1.f - depth * (1.f - s->g_env);
        buf[2 * i] *= gn; buf[2 * i + 1] *= gn;
        x += inc; if (x >= 1) x -= 1;
    }
    s->g_ph = ph + n * bpf;
}

/* ---- crush: bit depth and sample-rate reduction ---------------------------- */
static void run_crush(FxSlot *s, float *buf, int n) {
    float a = s->amt;
    float wet = clampf(a * 8, 0, 1);
    float q = powf(2.f, 15.f - 12.f * a), iq = 1.f / q;
    float hold = 1.f + 22.f * a * a;
    for (int i = 0; i < n; i++) {
        s->c_ph += 1.f;
        if (s->c_ph >= hold) {
            s->c_ph -= hold;
            s->c_hold[0] = roundf(buf[2 * i] * q) * iq;
            s->c_hold[1] = roundf(buf[2 * i + 1] * q) * iq;
        }
        buf[2 * i] += (s->c_hold[0] - buf[2 * i]) * wet;
        buf[2 * i + 1] += (s->c_hold[1] - buf[2 * i + 1]) * wet;
    }
}

/* ---- flanger: slow tempo LFO (2 bars), short modulated delay --------------- */
static void run_flanger(FxSlot *s, float *buf, int n, double bpm, int rate) {
    float a = s->amt;
    double b = bpm > 0 ? bpm : 120.0;
    double per = s->div_fix > 0 ? 8.0 * s->div_fix : 8.0;   /* one sweep per 8 beats (Beat FX: 8 x the beat) */
    double inc = (b / 60.0) / per / rate;
    float mix = clampf(a * 2, 0, 1) * 0.5f, fb = 0.25f + 0.5f * a;
    float l0 = sinf((float)(2 * M_PI * s->lfo)), l1 = sinf((float)(2 * M_PI * (s->lfo + inc * n)));
    for (int i = 0; i < n; i++) {
        float lf = l0 + (l1 - l0) * i / n;
        float dms = 0.6f + (2.0f + 3.0f * a) * (0.5f + 0.5f * lf);
        float d = dms * 0.001f * rate; if (d > FL_MAX - 4) d = FL_MAX - 4;
        float rp = s->fw - d; if (rp < 0) rp += FL_MAX;
        int r0 = (int)rp; float fr = rp - r0; int r1 = (r0 + 1) & (FL_MAX - 1);
        for (int c = 0; c < 2; c++) {
            float y = s->fl[c][r0] + (s->fl[c][r1] - s->fl[c][r0]) * fr;
            s->fl[c][s->fw] = buf[2 * i + c] + y * fb;
            buf[2 * i + c] = buf[2 * i + c] * (1 - mix) + y * mix * 1.4f;
        }
        s->fw = (s->fw + 1) & (FL_MAX - 1);
    }
    s->lfo += inc * n; s->lfo -= floor(s->lfo);
}

/* ---- noise: a filtered white-noise sweep laid over the track ---------------- */
static void run_noise(FxSlot *s, float *buf, int n, int rate) {
    float a = s->amt;
    float fc = 400.f * powf(30.f, a), nyq = rate * 0.45f; if (fc > nyq) fc = nyq;
    float g = tanf((float)M_PI * fc / rate), k = 1.2f;
    float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    float lvl = 0.22f * a;
    for (int i = 0; i < n; i++) {
        float v0 = frand(&s->rng);
        float v3 = v0 - s->n_ic[1];
        float v1 = a1 * s->n_ic[0] + a2 * v3;
        float v2 = s->n_ic[1] + a2 * s->n_ic[0] + a3 * v3;
        s->n_ic[0] = 2 * v1 - s->n_ic[0]; s->n_ic[1] = 2 * v2 - s->n_ic[1];
        float hp = (v0 - k * v1 - v2) * lvl;
        buf[2 * i] += hp; buf[2 * i + 1] += hp * 0.9f;
    }
}

/* ---- dispatcher ----------------------------------------------------------- */
void fx_process(FxSlot *s, int type, float target, float *buf, int n, double bpm, double phase0, int rate) {
    if (type != s->type) reset_state(s, type);
    if (s->clear_pos >= 0 && type == FX_ECHO && s->amt <= 0 && target <= 0 && s->tail <= 0) { sweep_clear(s); return; }
    if (type == FX_OFF) return;
    if (target < 0) target = 0; if (target > 1) target = 1;
    s->target = target;
    s->amt += (target - s->amt) * 0.3f;               /* ~5 ms smoothing */
    if (s->amt < 1e-4f && target == 0) s->amt = 0;
    int spill = type == FX_ECHO || type == FX_REVERB;
    if (s->amt > 0) {
        s->clear_pos = -1;
        if (s->amt > s->peak) s->peak = s->amt;
        s->tail = spill ? 6.0f : 0.05f;
    } else {
        if (s->tail <= 0 && s->r_xf <= 0 && s->f_fade >= 1.f) {
            if (spill && s->peak > 0) { s->peak = 0; if (type == FX_ECHO) { s->clear_pos = 0; s->e_div = 0; } }
            if (s->f_cut > 0) { memset(s->f_ic, 0, sizeof s->f_ic); s->f_cut = 0; }
            return;                                    /* at rest: costs nothing */
        }
        s->tail -= (float)n / rate;
        if (s->tail <= 0 && type != FX_ROLL && !(type == FX_LPF || type == FX_HPF)) return;
    }
    s->peak *= 0.9995f;
    switch (type) {
    case FX_LPF:     run_filter(s, 0, buf, n, rate); break;
    case FX_HPF:     run_filter(s, 1, buf, n, rate); break;
    case FX_ECHO:    run_echo(s, buf, n, bpm, rate); break;
    case FX_REVERB:  run_reverb(s, buf, n); break;
    case FX_ROLL:    run_roll(s, buf, n, bpm, phase0, rate); break;
    case FX_GATE:    run_gate(s, buf, n, bpm, phase0, rate); break;
    case FX_CRUSH:   run_crush(s, buf, n); break;
    case FX_FLANGER: run_flanger(s, buf, n, bpm, rate); break;
    case FX_NOISE:   run_noise(s, buf, n, rate); break;
    }
}

/* =====================================================================================
 * Beat FX: one effect unit, routed to deck A, deck B or both (the controller's channel
 * switch). Each routed deck runs its own slot on its own BPM and beat grid. The same
 * effects as above, with two differences: the beat division comes from the BEAT
 * buttons (div_fix) instead of the amount, and LEVEL / DEPTH is a wet / dry mix --
 * each effect runs at a fixed strength and the depth crossfades its output with the
 * dry signal (smoothed, ~20 ms).
 *
 * ON / OFF: the output fades in / out over 12 ms (no click). After OFF, echo and
 * reverb stop taking new input but keep ringing (tails, as on Pioneer gear) until
 * the tail has been quiet for 0.3 s (or 30 s at most); with tails off, and on RELEASE
 * FX, they fade out like the others. Changing the effect fades the old one out first.
 * Audio thread only, no locks, no allocation (the buffers come from fx_init_beat).
 * ===================================================================================== */
const int   BFX_TYPES[NBFX] = { FX_ECHO, FX_REVERB, FX_ROLL, FX_GATE, FX_CRUSH, FX_FLANGER, FX_NOISE };
const float BFX_BEATS[NBFX_BEATS] = { 0.25f, 0.5f, 0.75f, 1.f, 2.f, 4.f };
const char *BFX_BEAT_NAMES[NBFX_BEATS] = { "1/4", "1/2", "3/4", "1", "2", "4" };

#define BX_ECHO_MAX (48000 * 5)       /* 4 beats down to ~48 BPM */
#define BX_ROLL_MAX (48000 * 5)
enum { BX_IDLE, BX_RUN, BX_TAIL, BX_FADE };

void fx_init_beat(FxSlot *s, int rate) { slot_init(s, rate, BX_ECHO_MAX, BX_ROLL_MAX); }

/* each effect's strength inside the unit (LEVEL / DEPTH mixes it with the dry signal) */
static float bx_strength(int type) {
    switch (type) {
    case FX_CRUSH: return 0.75f;
    case FX_FLANGER: return 0.85f;
    case FX_NOISE: return 0.8f;
    default: return 1.f;
    }
}

static void bx_sweep(FxSlot *s) {                    /* zero the echo buffer, a 128 KB slice per block (~20 ms in all) */
    if (s->bx_clr < 0) return;
    int total = s->eb_max * 2, e = s->bx_clr + 32768;
    if (e > total) e = total;
    memset(s->eb + s->bx_clr, 0, sizeof(float) * (size_t)(e - s->bx_clr));
    s->bx_clr = e >= total ? -1 : e;
}

int  fx_beat_busy(const FxSlot *s) { return s->bx_mode != BX_IDLE; }
void fx_beat_idle(FxSlot *s) { if (s->bx_mode == BX_IDLE && s->bx_clr >= 0) bx_sweep(s); }

static void bx_run(FxSlot *s, int t, float *w, int n, double bpm, double phase0, int rate) {
    switch (t) {
    case FX_ECHO:    run_echo(s, w, n, bpm, rate); break;
    case FX_REVERB:  run_reverb(s, w, n); break;
    case FX_ROLL:    run_roll(s, w, n, bpm, phase0, rate); break;
    case FX_GATE:    run_gate(s, w, n, bpm, phase0, rate); break;
    case FX_CRUSH:   run_crush(s, w, n); break;
    case FX_FLANGER: run_flanger(s, w, n, bpm, rate); break;
    case FX_NOISE:   run_noise(s, w, n, rate); break;
    }
}

void fx_beat_process(FxSlot *s, int type, int active, int cut, int tails, float div, float depth,
                     float lv0, float lv1, float *buf, int n, double bpm, double phase0, int rate) {
    if (depth < 0) depth = 0; if (depth > 1) depth = 1;
    if (cut && s->bx_mode != BX_IDLE) s->bx_mode = BX_FADE;           /* RELEASE FX: no tail */
    if (s->bx_mode == BX_IDLE) {
        if (!active || type < FX_ECHO || type >= NFX) { fx_beat_idle(s); return; }
        /* ECHO while its buffer is still being cleared: wait for the sweep (at most ~20 ms, only
         * right after an echo ran), never clear 2 MB in one callback */
        if (type == FX_ECHO && s->bx_clr >= 0) { bx_sweep(s); if (s->bx_clr >= 0) return; }
        reset_state(s, type);                                           /* a fresh start */
        s->clear_pos = -1;
        s->bx_type = type; s->bx_mode = BX_RUN; s->bx_mix = depth; s->bx_quiet = 0;
        s->bx_g = type == FX_FLANGER ? -0.6f : 0.f;                     /* flanger: its delay line fills first (7 ms) */
    }
    int t = s->bx_type, spill = t == FX_ECHO || t == FX_REVERB;
    if (t != FX_ECHO && s->bx_clr >= 0) bx_sweep(s);                   /* an old echo's buffer: keep clearing */
    if (type != t) s->bx_mode = BX_FADE;                                /* another effect: this one fades out first */
    else if (s->bx_mode == BX_RUN && !active) { s->bx_mode = spill && tails ? BX_TAIL : BX_FADE; s->bx_tail = 30.f; s->bx_quiet = 0; }
    else if (s->bx_mode != BX_RUN && active && !cut) s->bx_mode = BX_RUN;   /* on again during the tail / fade */
    if (s->bx_mode == BX_TAIL) {
        s->bx_tail -= (float)n / rate;
        if (!tails || s->bx_tail <= 0 || s->bx_quiet >= 0.3f) s->bx_mode = BX_FADE;
    }
    s->div_fix = div > 0 ? div : 1.f;
    /* echo / reverb take input only while on; the others keep running while they fade */
    s->amt = s->bx_mode == BX_RUN || !spill ? bx_strength(t) : 0.f;
    s->target = s->amt;
    float g = s->bx_g, gt = s->bx_mode == BX_FADE ? 0.f : 1.f, gs = 1.f / (0.012f * rate);
    float m0 = s->bx_mix, m1 = m0 + (depth - m0) * (1.f - expf(-(float)n / (0.02f * rate)));
    if (fabsf(depth - m1) < 1e-4f) m1 = depth;
    float w[256 * 2], pk = 0;
    double en = 0;
    for (int off = 0; off < n; off += 256) {                            /* the engine sends 64 frames; any n works */
        int c = n - off < 256 ? n - off : 256;
        float *b = buf + 2 * off;
        memcpy(w, b, sizeof(float) * 2 * (size_t)c);
        bx_run(s, t, w, c, bpm, phase0 > -1e8 ? phase0 + off * (bpm > 0 ? bpm : 120.0) / 60.0 / rate : phase0, rate);
        for (int i = 0; i < c; i++) {
            if (g < gt) { g += gs; if (g > gt) g = gt; } else if (g > gt) { g -= gs; if (g < gt) g = gt; }
            float u = (float)(off + i + 1) / n, m = m0 + (m1 - m0) * u, k = (g > 0 ? g : 0) * m;
            if (t == FX_NOISE) k *= lv0 + (lv1 - lv0) * u;             /* its own sound: at the deck's level */
            float dl = w[2 * i] - b[2 * i], dr = w[2 * i + 1] - b[2 * i + 1];
            b[2 * i] += dl * k; b[2 * i + 1] += dr * k;
            float a = fabsf(dl) > fabsf(dr) ? fabsf(dl) : fabsf(dr);
            if (a > pk) pk = a;
            en += (double)(dl * k) * (dl * k) + (double)(dr * k) * (dr * k);
        }
    }
    s->bx_g = g; s->bx_mix = m1; s->bx_energy += en;
    s->bx_quiet = pk < 1e-4f ? s->bx_quiet + (float)n / rate : 0;
    if (s->bx_mode == BX_FADE && g <= 0) {                              /* faded out: at rest, costs nothing */
        s->bx_mode = BX_IDLE; s->bx_type = -1;
        if (t == FX_ECHO) s->bx_clr = 0;                                /* the echo buffer is cleared while idle */
    }
}

/* ---- Beat FX controls (main thread) ----------------------------------------------
 * Plain int / float fields of g_eng, written here and read by the audio thread
 * (the same pattern as the stick FX amounts and types); RELEASE FX is an atomic counter. */
static int g_bfx_flags = 3;                           /* the channel switch as reported: bit 0 deck 1, bit 1 deck 2 */

int bfx_index(int type) { for (int i = 0; i < NBFX; i++) if (BFX_TYPES[i] == type) return i; return -1; }
const char *bfx_route_name(int mask) { return mask == 1 ? "A" : mask == 2 ? "B" : "A+B"; }

void bfx_set_type(int type) { if (bfx_index(type) >= 0) g_eng.bfx_type = type; }
void bfx_set_beat(int i) { if (i >= 0 && i < NBFX_BEATS) g_eng.bfx_beat = i; }

void bfx_select(int dir) {
    int i = bfx_index(g_eng.bfx_type); if (i < 0) i = 0;
    i = ((i + dir) % NBFX + NBFX) % NBFX;
    g_eng.bfx_type = BFX_TYPES[i];
    ui_toast("BEAT FX: %s", FX_NAMES[g_eng.bfx_type]);
}
void bfx_beat(int dir) {
    int i = ((g_eng.bfx_beat + dir) % NBFX_BEATS + NBFX_BEATS) % NBFX_BEATS;
    g_eng.bfx_beat = i;
    ui_toast("BEAT FX: %s BEAT", BFX_BEAT_NAMES[i]);
}
void bfx_toggle(void) {
    g_eng.bfx_on = !g_eng.bfx_on;
    od2_log("bfx: %s %s %s on %s", g_eng.bfx_on ? "ON" : "OFF", FX_SHORT[g_eng.bfx_type], BFX_BEAT_NAMES[g_eng.bfx_beat], bfx_route_name(g_eng.bfx_route));
}
void bfx_release(void) {
    g_eng.bfx_on = 0;
    atomic_fetch_add(&g_eng.bfx_cut, 1);              /* after the store: the audio thread sees both */
    od2_log("bfx: RELEASE");
}
void bfx_level(float x) { g_eng.bfx_level = x < 0 ? 0 : x > 1 ? 1 : x; }

static int g_bfx_shown = 3, g_bfx_pending;            /* the route last toasted; a switch move to toast */
static double g_bfx_due = -1;
static void route_set(int mask, int toast) {
    mask &= 3; if (!mask) return;
    g_bfx_flags = mask;
    if (mask == g_eng.bfx_route) { if (toast) g_bfx_shown = mask; return; }
    g_eng.bfx_route = mask;                            /* the sound follows at once */
    od2_log("bfx: route %s", bfx_route_name(mask));
    if (toast) { g_bfx_shown = mask; g_bfx_pending = 0; ui_toast("BEAT FX ON DECK %s", bfx_route_name(mask)); }
}
void bfx_route(int mask) { route_set(mask, 1); }
void bfx_tick(double now) {                           /* one toast for where the switch ended up */
    if (!g_bfx_pending) return;
    if (g_bfx_due < 0) { g_bfx_due = now + 0.08; return; }
    if (now < g_bfx_due) return;
    g_bfx_pending = 0; g_bfx_due = -1;
    if (g_eng.bfx_route != g_bfx_shown) { g_bfx_shown = g_eng.bfx_route; ui_toast("BEAT FX ON DECK %s", bfx_route_name(g_bfx_shown)); }
}
/* Raw Beat FX section messages in log.txt, so a first run on the hardware shows what the
 * channel switch really sends (status 0x94..0x96, notes / CCs 0x10..0x14, 0x43, 0x47);
 * at most 40 lines a minute. */
void bfx_midi_log(int st, int d1, int d2) {
    static double t0 = -1e9; static int cnt;
    int lo = st & 0x0F, hi = st & 0xF0;
    if (lo < 4 || lo > 6 || (hi != 0x90 && hi != 0x80 && hi != 0xB0)) return;
    if (!((d1 >= 0x10 && d1 <= 0x14) || d1 == 0x43 || d1 == 0x47)) return;
    double now = now_seconds();
    if (now - t0 > 60) { t0 = now; cnt = 0; }
    if (++cnt > 40) { if (cnt == 41) od2_log("bfx midi: (more this minute not logged)"); return; }
    od2_log("bfx midi: %02x %02x %02x", st, d1, d2);
}
/* The DDJ-FLX4 reports its 1 / 2 / 1&2 switch as two flags (deck 1 on 0x94 0x10, deck 2 on
 * 0x95 0x11, 0x7F = on). A move can send both: the route follows once a flag is on (a
 * moment with none on keeps the last route). */
void bfx_channel(int k, int on) {
    /* k 2: a switch that sends its 1&2 position as a note of its own (DDJ-400 style, 0x96 0x14):
     * on = both decks; off = left that position, the next deck note says where to */
    int f = k == 2 ? (on ? 3 : 0) : on ? g_bfx_flags | 1 << k : g_bfx_flags & ~(1 << k);
    g_bfx_flags = f;
    if (f) route_set(f, 0);
    g_bfx_pending = 1; g_bfx_due = -1;                 /* the toast waits until the switch has settled */
}
