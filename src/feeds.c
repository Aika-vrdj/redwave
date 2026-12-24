/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* Stream feeds: four loopMIDI streams with deck state, compatible with the
 * Mixxx controller scripts that send the same messages, so stream overlays and
 * lights that read loopMIDI (BPM display, sampler notes, HUD, lights) work with
 * either app. Off by default (Settings > Send stream feeds); only one app should
 * feed the ports at a time. Main thread only: feeds_frame() runs once per frame
 * and reads deck state the way the UI does; nothing here touches the audio thread.
 *
 * Port names: settings.conf feed_port_bpm / feed_port_samplers / feed_port_hud /
 * feed_port_lights (defaults "RedWave BPM", "RedWave Samplers", "RedWave HUD",
 * "RedWave Lights"; plat_midi_feed_name()).
 *
 *   BPM       ch 1: CC20/52 BPM x 10 (14 bit, LSB last), CC22/54 on-air track
 *             length in whole seconds, CC21 on-air deck (1 A, 2 B, 0 none;
 *             last = commit). 100 ms tick, each pair on change or every 10 ticks.
 *   Samplers  note on 0x90, note = sampler 1..64 (bank b, pad p -> 16 b + p + 1),
 *             velocity 0x7F when it starts sounding, 0x00 when it stops
 *             (Mixxx's default "off").
 *   HUD       ch 1 deck A, ch 2 deck B: CC1 filter, CC2/3/4 EQ low/mid/high,
 *             CC5 trim, round(normalized x 127); CC6 play 127 / 0. On change;
 *             all once when enabled and on a track load.
 *   Lights    note 36 on / off on each beat of the deck on air, CC21 deck on
 *             air, note 37 on / off when a deck has newly been on air for 1.5 s.
 *
 * Ports open output-only by name (plat_midi_feed_open: allow-list, never an
 * input); a missing one is said once in a toast and retried every 5 s. Tests
 * use feedfake=1: a fake sink that logs every message ("feedout: ..."). */
#define _GNU_SOURCE
#include "od2.h"
#include "plat.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { P_BPM, P_SMP, P_HUD, P_LIGHTS };
#define PORT(p) plat_midi_feed_name(p)            /* the configured name (feed_port_* setting) */

static int    g_on, g_fake, g_open[PLAT_FEEDS], g_fake_miss[PLAT_FEEDS], g_said;
static double g_next_try, g_next_tick, g_now;
static long   g_sent[PLAT_FEEDS];

/* BPM feed state */
static int g_bpm_last = -1, g_bpm_ticks, g_air_last_deck = -1, g_air_last_dur = -1, g_air_ticks;
/* HUD feed: last value per deck and CC 1..6, -1 = send */
static int g_hud[2][7];
static int g_load_seq[2];
/* sampler feed */
static uint64_t g_smp_mask;
/* lights feed */
static int g_l_onair, g_l_cand, g_l_cand_ms;
static double g_l_beat[2]; static int g_l_beat_ok[2];

static void out(int p, uint8_t st, uint8_t d1, uint8_t d2) {
    if (!g_open[p]) return;
    g_sent[p]++;
    if (g_fake) { od2_log("feedout: t %.3f  %-13s %02X %02X %02X", g_now, PORT(p), st, d1, d2); return; }
    uint8_t b[3] = { st, d1, d2 };
    if (plat_midi_feed_send(p, b, 3) != 0) {           /* gone (loopMIDI port removed): reopen later */
        od2_log("feeds: %s: send failed -- closing, retrying every 5 s", PORT(p));
        plat_midi_feed_close(p); g_open[p] = 0; g_said &= ~(1 << p);
    }
}

static void try_open(void) {
    char miss[PLAT_FEEDS * (PLAT_FEED_NAME_MAX + 2)] = "";
    for (int p = 0; p < PLAT_FEEDS; p++) {
        if (g_open[p]) continue;
        char nm[160] = "";
        int ok = g_fake ? !g_fake_miss[p] : plat_midi_feed_open(p, PORT(p), nm, sizeof nm);
        if (ok) {
            g_open[p] = 1;
            od2_log("feeds: %s open%s%s", PORT(p), g_fake ? " (fake)" : " as ", g_fake ? "" : nm);
            if (p == P_HUD) for (int k = 0; k < 2; k++) for (int c = 0; c < 7; c++) g_hud[k][c] = -1;   /* full state when it (re)appears */
            if (p == P_LIGHTS && g_l_onair) out(P_LIGHTS, 0xB0, 21, (uint8_t)(g_l_onair & 0x7F));   /* came back: who is on air */
        } else if (!(g_said & (1 << p))) {
            g_said |= 1 << p;
            snprintf(miss + strlen(miss), sizeof miss - strlen(miss), "%s%s", miss[0] ? ", " : "", PORT(p));
        }
    }
    if (miss[0]) {
        ui_toast("Feed port(s) %s not found", miss);
        od2_log("feeds: port %s not found -- retrying every 5 s", miss);
    }
}

/* ---- BPM feed -------------------------------------------------------------------- */
/* On air (CC21): the loudest audible deck by deck_air_level() (fader^2 x crossfader x TRIM,
 * the rule of nowplaying.json), ties to A, 0 when none is audible. The deck on air stays
 * while it is audible, until the other one has been clearly louder (AIR_SWITCH_RATIO) for
 * AIR_SWITCH_TICKS: a TRIM swap or a crossfader move takes it over within about a second,
 * a knob passing by on the way does not. Grace: when the deck on air stops (pause, cue
 * tap, a loop stopped and restarted) it stays on air for AIR_GRACE_TICKS, measured
 * against its last audible level, unless a new track is loaded on it. The BPM (CC20/52)
 * is the on-air deck's; with none on air, the loudest playing deck that makes any sound
 * at all. The lights feed takes its on air from here too (with its own 1.5 s hold). */
#define AIR_SWITCH_TICKS 10                        /* 100 ms ticks */
#define AIR_GRACE_TICKS  40                        /* 4 s: NP_GRACE_SECONDS */
static int g_air_cur, g_air_over, g_air_quiet, g_air_seq, g_air_said = -1;
static float g_air_ref;                            /* the on-air deck's level, its last audible one while quiet */
static int air_deck(void) {
    float l[2] = { deck_air_level(0), deck_air_level(1) };
    int c = g_air_cur - 1;
    if (c >= 0 && l[c] < 0 && !g_eng.deck[c].playing && g_eng.deck[c].load_seq == g_air_seq && ++g_air_quiet <= AIR_GRACE_TICKS) {
        /* stopped, held: the other one still has to beat its last level. A deck that
         * plays on but is turned down (fader, crossfader, TRIM) is a mix move: no grace */
    } else if (c >= 0 && l[c] >= 0 && g_eng.deck[c].load_seq == g_air_seq) {
        g_air_quiet = 0; g_air_ref = l[c];
    } else {
        g_air_over = 0; g_air_quiet = 0;
        g_air_cur = l[0] < 0 && l[1] < 0 ? 0 : l[1] > l[0] ? 2 : 1;
        c = g_air_cur - 1;
        if (c >= 0) { g_air_ref = l[c]; g_air_seq = g_eng.deck[c].load_seq; }
        c = -1;
    }
    if (c >= 0) {
        int o = !c;
        g_air_over = l[o] >= 0 && l[o] > g_air_ref * AIR_SWITCH_RATIO ? g_air_over + 1 : 0;
        if (g_air_over >= AIR_SWITCH_TICKS) {
            g_air_cur = o + 1; g_air_over = 0; g_air_quiet = 0; g_air_ref = l[o]; g_air_seq = g_eng.deck[o].load_seq;
        }
    }
    if (g_air_cur != g_air_said) {
        g_air_said = g_air_cur;
        od2_log("feeds: on air %s (level A %.3f, B %.3f)", g_air_cur ? (g_air_cur == 1 ? "A" : "B") : "none", l[0], l[1]);
    }
    return g_air_cur;
}
static int bpm_deck(int air) {
    if (air) return air;
    int best = 0; double bv = 0;
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        if (!d->playing || !d->track) continue;
        float a, b; xfade_gains(g_eng.xcurve, g_eng.xf_s, &a, &b);
        double v = (double)d->volume * d->volume * (k ? b : a) * trim_gain(d->trim);
        if (v > bv) { bv = v; best = k + 1; }
    }
    return best;
}
static void bpm_tick(void) {
    int air = air_deck(), k = bpm_deck(air);
    double bpm = k ? deck_bpm(&g_eng.deck[k - 1]) : 0;
    int value = (int)lround(bpm * 10);
    if (value < 0) value = 0; if (value > 16383) value = 16383;
    g_bpm_ticks++;
    if (value != g_bpm_last || g_bpm_ticks >= 10) {
        g_bpm_last = value; g_bpm_ticks = 0;
        out(P_BPM, 0xB0, 20, (value >> 7) & 0x7F);
        out(P_BPM, 0xB0, 52, value & 0x7F);
    }
    int deck = air, dur = 0;
    if (deck) {                                       /* the track length, as nowplaying.json's "duration" */
        double len = deck_length(&g_eng.deck[deck - 1]);
        dur = len > 0 ? (int)lround(len) : 0;
        if (dur > 16383) dur = 16383;
    }
    g_air_ticks++;
    if (deck != g_air_last_deck || dur != g_air_last_dur || g_air_ticks >= 10) {
        g_air_last_deck = deck; g_air_last_dur = dur; g_air_ticks = 0;
        out(P_BPM, 0xB0, 22, (dur >> 7) & 0x7F);
        out(P_BPM, 0xB0, 54, dur & 0x7F);
        out(P_BPM, 0xB0, 21, deck & 0x7F);
    }
}

/* ---- HUD feed -------------------------------------------------------------------- */
static int n127(double x) { if (x < 0) x = 0; if (x > 1) x = 1; return (int)floor(x * 127 + 0.5); }   /* JS Math.round */
static void hud_frame(void) {
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        if (d->load_seq != g_load_seq[k]) { g_load_seq[k] = d->load_seq; for (int c = 1; c < 7; c++) g_hud[k][c] = -1; }
        int v[7];
        v[1] = n127(0.5 + 0.5 * (d->fx_amt[0] - d->fx_amt[1]));   /* QuickEffect super1: centre off, right = HPF (stick UP) */
        v[2] = n127(d->eq[2]); v[3] = n127(d->eq[1]); v[4] = n127(d->eq[0]);   /* low, mid, high: 0.5 = unity, as Mixxx */
        v[5] = n127(d->trim);                                      /* pregain: 0.5 = 0 dB, as Mixxx */
        v[6] = d->playing ? 127 : 0;
        for (int c = 1; c < 7; c++)
            if (v[c] != g_hud[k][c] && g_open[P_HUD]) { g_hud[k][c] = v[c]; out(P_HUD, (uint8_t)(0xB0 + k), (uint8_t)c, (uint8_t)v[c]); }
    }
}

/* ---- sampler feed ---------------------------------------------------------------- */
static void sampler_feed_frame(void) {
    uint64_t m = sampler_playing_mask(), ch = m ^ g_smp_mask;
    g_smp_mask = m;
    for (int i = 0; ch && i < 64; i++)
        if (ch & ((uint64_t)1 << i)) out(P_SMP, 0x90, (uint8_t)(i + 1), (m >> i) & 1 ? 0x7F : 0x00);
}

/* ---- lights feed ----------------------------------------------------------------- */
static void lights_tick(void) {                       /* after bpm_tick: the deck on air of this tick, held 1.5 s */
    int d = g_air_cur;
    if (d != g_l_cand) { g_l_cand = d; g_l_cand_ms = 0; return; }
    g_l_cand_ms += 100;
    if (d == g_l_onair || g_l_cand_ms < 1500) return;
    g_l_onair = d;
    out(P_LIGHTS, 0xB0, 21, (uint8_t)(d & 0x7F));
    if (d > 0) { out(P_LIGHTS, 0x90, 37, 0x7F); out(P_LIGHTS, 0x80, 37, 0x00); }
}
/* Mixxx's beat_active rises when the play position passes a beat of the grid;
 * here: the beat number of the deck's position (deck_beat_phase) went up by
 * one or two since the last frame while playing. Jumps, scratching back and
 * loops wrapping just resync. Only the deck on air sends. */
static void beats_frame(void) {
    static const Track *trk[2]; static double fbs[2];   /* the grid g_l_beat was counted on */
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        if (!d->playing || !deck_has_grid(d)) { g_l_beat_ok[k] = 0; continue; }
        double b = floor(deck_beat_phase(d) + 1e-9), fb = d->track->first_beat;
        if (d->track == trk[k] && fb != fbs[k]) g_l_beat[k] += round((fbs[k] - fb) * d->track->bpm / 60.0);   /* GRID SNAP numbered the beats anew */
        trk[k] = d->track; fbs[k] = fb;
        if (g_l_beat_ok[k] && b > g_l_beat[k] && b - g_l_beat[k] <= 2 && g_l_onair == k + 1) {
            out(P_LIGHTS, 0x90, 36, 0x7F); out(P_LIGHTS, 0x80, 36, 0x00);
        }
        g_l_beat[k] = b; g_l_beat_ok[k] = 1;
    }
}

/* ---- on / off, every frame ----------------------------------------------------------- */
static void state_reset(void) {
    g_bpm_last = -1; g_bpm_ticks = 0; g_air_cur = 0; g_air_over = 0; g_air_quiet = 0; g_air_seq = 0; g_air_ref = 0; g_air_said = -1; g_air_last_deck = -1; g_air_last_dur = -1; g_air_ticks = 0;
    for (int k = 0; k < 2; k++) { for (int c = 0; c < 7; c++) g_hud[k][c] = -1; g_load_seq[k] = g_eng.deck[k].load_seq; g_l_beat_ok[k] = 0; }
    g_smp_mask = sampler_playing_mask();               /* only samples that start from now on */
    g_l_onair = 0; g_l_cand = 0; g_l_cand_ms = 0;
}
static void nothing_on_air(void) {                     /* when turned off or at quit */
    out(P_BPM, 0xB0, 20, 0); out(P_BPM, 0xB0, 52, 0);
    out(P_BPM, 0xB0, 22, 0); out(P_BPM, 0xB0, 54, 0); out(P_BPM, 0xB0, 21, 0);
    for (int k = 0; k < 2; k++) out(P_HUD, (uint8_t)(0xB0 + k), 6, 0);
    if (g_l_onair) out(P_LIGHTS, 0xB0, 21, 0);
}

void feeds_enable(int on, double now) {
    on = !!on;
    if (on == g_on) return;
    g_now = now;
    if (on) {
        g_on = 1; g_said = 0;
        state_reset();
        try_open();
        g_next_try = now + 5; g_next_tick = now + 0.1;
        od2_log("feeds: on");
        hud_frame();                                   /* the HUD gets everything at once */
    } else {
        nothing_on_air();
        for (int p = 0; p < PLAT_FEEDS; p++) { if (g_open[p] && !g_fake) plat_midi_feed_close(p); g_open[p] = 0; }
        g_on = 0;
        od2_log("feeds: off (sent %ld / %ld / %ld / %ld)", g_sent[0], g_sent[1], g_sent[2], g_sent[3]);
    }
}
int feeds_on(void) { return g_on; }

void feeds_frame(double now) {
    if (!g_on) return;
    g_now = now;
    if (now >= g_next_try) {
        g_next_try = now + 5;
        for (int p = 0; p < PLAT_FEEDS; p++) if (!g_open[p]) { try_open(); break; }
    }
    beats_frame();
    sampler_feed_frame();
    hud_frame();
    if (now >= g_next_tick) {                          /* the scripts' 100 ms timers: after a stall, one tick, */
        g_next_tick += 0.1;                            /* then on from now, as a Mixxx timer does */
        if (g_next_tick <= now) g_next_tick = now + 0.1;
        bpm_tick();
        lights_tick();
    }
}

/* tests: feedfake=1 (every port a fake that logs), feedmiss=PORT (that fake port is missing) */
void feeds_fake(int on, double now) {
    if (g_on) feeds_enable(0, now);
    g_fake = on;
}
void feeds_fake_missing(const char *port) {
    for (int p = 0; p < PLAT_FEEDS; p++) g_fake_miss[p] = port && strstr(port, PORT(p)) != NULL;
}
void feeds_stats(void) {
    od2_log("feeds: %s%s, open %d%d%d%d, sent %ld / %ld / %ld / %ld, on air (lights) %d",
            g_on ? "on" : "off", g_fake ? " (fake)" : "", g_open[0], g_open[1], g_open[2], g_open[3],
            g_sent[0], g_sent[1], g_sent[2], g_sent[3], g_l_onair);
}
