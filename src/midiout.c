/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* Controller lights (MIDI output), main thread only.
 *
 * Generic part: every button action learned on a NOTE gets its state sent back
 * to that same note (Pioneer convention: 0x7F on, 0x00 off), only when the
 * value changes (a cache per channel / note). A full refresh on connect, and a
 * slow sweep every few seconds that re-sends a handful of lights per frame,
 * in case the controller missed one. SHIFT layers and pad modes need nothing
 * special: each action lights the note it was learned on.
 *
 * Controller extras: one small table at the end (EXTRAS), matched on the
 * device name. Only the Pioneer DDJ-FLX4 so far: keep-alive sysex, channel
 * level meters, the sampler bank indicator, a few lights that have no action
 * of their own, and everything off at quit. Taken from the Mixxx DDJ-FLX4 mapping
 * (Pioneer-DDJ-FLX4.midi.xml / -script.js).
 *
 * Test mode never opens a port: ledfake=NAME connects a fake output that logs
 * every message ("ledout: ..."), with test time.
 */
#include "od2.h"
#include "plat.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define BLINK(now, period) (fmod((now), (period)) < (period) / 2 ? 0x7F : 0x00)

typedef struct {
    const char *match;                               /* part of the device name */
    void (*connect)(double now);
    void (*claim)(double now);                       /* mark the notes it drives this frame */
    void (*frame)(double now);
    void (*off)(void);                               /* quit: everything dark */
    const uint8_t (*never)[2];                       /* notes never sent to: { status, note }, 0-terminated */
    const uint8_t (*echo)[2];                        /* notes whose presses are echoed back 0x7F (and only that) */
} Extras;
static const Extras *find_extras(const char *name);

static int    g_on;                                  /* an output is connected */
static int    g_fake;                                /* test mode: log instead of sending */
static int    g_enabled = 1;                         /* settings: midi_leds */
static char   g_name[160];
static const Extras *g_ex;
static double g_now;                                 /* time of the current / last frame */
static short  g_cache[16][128];                      /* last value sent per channel / note, -1 unknown */
static unsigned char g_owned[16][128];               /* a learned action with a light uses this note */
static unsigned char g_claimed[16][128];             /* the extras drive this note this frame */
static double g_next_sweep;
static int    g_sweep = -1;                          /* next action of a running refresh sweep */
static long   g_sent, g_sysex;                       /* counters (test log) */
static int    g_forced;                              /* the message being sent is a re-send (test log: " re") */
static int    g_err_run, g_drop;                     /* send errors in a row; drop the output at 50 */
static long   g_errs;
static double g_next_try;                            /* retry opening the output while the input is open */
static int    g_try_logged;
static unsigned char g_off[16][128];                 /* quit: notes to turn off (each once) */
static unsigned char g_never[16][128];               /* the controller's "never send" notes (FLX4: pad-mode buttons) */
static double g_echo_next; static int g_echo;        /* keep-alive diagnostic: CCs right after it */
static int    g_fail_test;                           /* tests: fake output failing (ledfail=N) */
static int    g_fake_retry;                          /* tests: a dropped fake output comes back like a real one */
static char   g_fake_name[160];

/* ---- sending ------------------------------------------------------------------- */
/* a failed send is counted; the first one is logged; 50 in a row drop the output
 * (the frame closes it; it is opened again within ~2 s while the input is there) */
static int send_result(int r) {
    if (r < 0) {
        g_errs++;
        if (g_errs == 1) od2_log("midiout: %s: send failed (first error)", g_name);
        if (++g_err_run >= 50) g_drop = 1;
        return -1;
    }
    g_err_run = 0;
    return 0;
}
static int out_short(uint8_t st, uint8_t d1, uint8_t d2) {
    uint8_t b[3] = { st, d1, d2 };
    if (g_drop) return -1;
    g_sent++;
    if (g_fake) {
        if (g_fail_test > 0) { g_fail_test--; return send_result(-1); }
        od2_log("ledout: t %.3f  %02X %02X %02X%s", g_now, st, d1, d2, g_forced ? " re" : "");
        return send_result(0);
    }
    return send_result(plat_midi_send(b, 3));
}
static void out_sysex(const uint8_t *b, int n) {
    if (g_drop) return;
    g_sysex++;
    if (g_fake) { od2_log("ledout: t %.3f  sysex %d bytes %02X .. %02X", g_now, n, b[0], b[n - 1]); return; }
    int r = plat_midi_send_sysex(b, n);
    if (r != 1) send_result(r);                       /* 1 = the last one still going out: skipped */
}
/* a note light: only when it changes (force: always) */
static void note(int ch, int num, int val, int force) {
    ch &= 15; num &= 127;
    if (g_never[ch][num]) return;                     /* the one place every light goes through */
    if (!force && g_cache[ch][num] == val) return;
    g_forced = force && g_cache[ch][num] == val;
    if (out_short((uint8_t)(0x90 | ch), (uint8_t)num, (uint8_t)val) == 0) g_cache[ch][num] = (short)val;   /* failed: tried again next frame */
    g_forced = 0;
}
static void cache_reset(void) {
    for (int c = 0; c < 16; c++) for (int n = 0; n < 128; n++) g_cache[c][n] = -1;
}

/* ---- what each action's light shows ---------------------------------------------- */
/* 0..127, or -1: no light (momentary actions, knobs, ...) */
static int deck_play_led(const Deck *d, double now) {
    if (!d->track) return 0;
    if (d->brake) return BLINK(now, 0.5);               /* braking */
    return d->playing ? 0x7F : 0;
}
static int deck_cue_led(const Deck *d, double now) {
    if (!d->track) return 0;
    if (d->cue_preview && !d->hc_preview) return 0x7F;   /* a hot cue pad's preview: CUE dark, as while playing */
    if (d->playing) return 0;
    if (fabs(d->pos - d->cue) <= d->track->rate * 0.004) return 0x7F;   /* paused on the cue */
    return BLINK(now, 0.5);                                        /* paused elsewhere: CUE sets it here */
}
static int led_value(int a, double now) {
    int k = action_deck(a);
    const Deck *d = k >= 0 ? &g_eng.deck[k] : NULL;
    int on = 0;
    switch (a) {
    case ACT_A_PLAY: case ACT_B_PLAY: case ACT_A_BRAKE: case ACT_B_BRAKE: return deck_play_led(d, now);
    case ACT_A_CUE: case ACT_B_CUE: return deck_cue_led(d, now);
    case ACT_A_SYNC: case ACT_B_SYNC: on = d->sync; break;
    case ACT_A_KEY_SYNC: case ACT_B_KEY_SYNC: on = deck_key_matched(d); break;   /* shifted into the other deck's key */
    case ACT_A_LOOP: case ACT_B_LOOP: case ACT_A_LOOP_X2: case ACT_B_LOOP_X2:
    case ACT_A_LOOP_HALF: case ACT_B_LOOP_HALF: on = d->loop_on; break;
    case ACT_A_KEYLOCK: case ACT_B_KEYLOCK: on = d->keylock; break;
    case ACT_A_HPF: case ACT_B_HPF: on = d->hpf_lock; break;
    case ACT_A_TEMPO0: case ACT_B_TEMPO0: on = d->track && fabs(d->tempo) < 1e-6; break;
    case ACT_A_PFL: case ACT_B_PFL: on = g_eng.pfl[k]; break;
    case ACT_A_KILL_HI: case ACT_B_KILL_HI: on = d->eq_kill[0]; break;
    case ACT_A_KILL_MID: case ACT_B_KILL_MID: on = d->eq_kill[1]; break;
    case ACT_A_KILL_LOW: case ACT_B_KILL_LOW: on = d->eq_kill[2]; break;
    case ACT_LOAD_A: case ACT_LOAD_B: on = d->track != NULL; break;
    case ACT_QUANTIZE: on = g_eng.quantize; break;
    case ACT_SMP_STOP_ALL: on = sampler_playing_mask() != 0; break;
    /* Beat FX ON / OFF and RELEASE FX (SHIFT note): lit while the effect is on, as the Mixxx
     * DDJ-FLX4 script's toggleFxLight (solid). The second notes (0x95) get no light: the script never sent there */
    case ACT_BFX_ON: case ACT_BFX_RELEASE: on = g_eng.bfx_on; break;
    default:
        if (a >= ACT_A_HOTCUE_1 && a <= ACT_A_HOTCUE_8) { int i = a - ACT_A_HOTCUE_1; on = d->track && d->track->hotcue[i] >= 0; break; }
        if (a >= ACT_B_HOTCUE_1 && a <= ACT_B_HOTCUE_8) { int i = a - ACT_B_HOTCUE_1; on = d->track && d->track->hotcue[i] >= 0; break; }
        /* delete pads (learned on the SHIFT notes): mirror the hot cue, so SHIFT shows what can be deleted */
        if (a >= ACT_A_HOTCUE_DEL_1 && a <= ACT_A_HOTCUE_DEL_8) { int i = a - ACT_A_HOTCUE_DEL_1; on = d->track && d->track->hotcue[i] >= 0; break; }
        if (a >= ACT_B_HOTCUE_DEL_1 && a <= ACT_B_HOTCUE_DEL_8) { int i = a - ACT_B_HOTCUE_DEL_1; on = d->track && d->track->hotcue[i] >= 0; break; }
        if (a >= ACT_SMP_1 && a <= ACT_SMP_16) {      /* loaded: on; sounding: blinks */
            int s = a - ACT_SMP_1;
            if (!sampler_slot_name(g_smp_bank, s)) return 0;
            if (sampler_playing_mask() >> (g_smp_bank * 16 + s) & 1) return BLINK(now, 0.25);
            return 0x7F;
        }
        if (a >= ACT_SMP_BANK_1 && a <= ACT_SMP_BANK_4) { on = g_smp_bank == a - ACT_SMP_BANK_1; break; }
        return -1;
    }
    return on ? 0x7F : 0;
}
static int note_bound(int a) { return g_midi_map[a].type == 1 && !action_continuous(a); }

/* ---- public ------------------------------------------------------------------------ */
static void owned_update(void) {
    memset(g_owned, 0, sizeof g_owned);
    for (int a = 1; a < NACT; a++)
        if (note_bound(a) && led_value(a, g_now) >= 0 && !g_never[g_midi_map[a].ch][g_midi_map[a].num])
            g_owned[g_midi_map[a].ch][g_midi_map[a].num] = 1;
}

int midiout_known_controller(const char *name) { return find_extras(name) != NULL; }

static void start(const char *name, double now) {
    snprintf(g_name, sizeof g_name, "%s", name);
    g_on = 1; g_now = now; g_ex = find_extras(name);
    memset(g_never, 0, sizeof g_never);
    for (const uint8_t (*p)[2] = g_ex && g_ex->never ? g_ex->never : NULL; p && (*p)[0]; p++) g_never[(*p)[0] & 15][(*p)[1] & 127] = 1;
    for (int a = 1; a < NACT; a++)                    /* say so once: a learned button that gets no light */
        if (note_bound(a) && g_never[g_midi_map[a].ch][g_midi_map[a].num] && led_value(a, now) >= 0)
            od2_log("midiout: no light for %s (note %d ch %d is a %s mode button: sending it would switch the mode)",
                    action_name(a), g_midi_map[a].num, g_midi_map[a].ch + 1, g_ex->match);
    g_err_run = 0; g_drop = 0; g_errs = 0; g_echo = 0; g_echo_next = now + 10;   /* each connection logs its first error */
    cache_reset();                                    /* the first frame sends every light */
    g_sweep = -1; g_next_sweep = now + 5;
    od2_log("midiout: %s%s connected%s%s", g_fake ? "(fake) " : "", g_name,
            g_ex ? ", extras: " : "", g_ex ? g_ex->match : "");
    if (g_enabled && g_ex && g_ex->connect) g_ex->connect(now);
}

/* first: the input has just opened (logs a missing output once per input) */
void midiout_connect(const char *in_name, int first) {
    if (g_on) return;
    if (first) g_try_logged = 0;
    g_next_try = now_seconds() + 2;
    char nm[160];
    if (!plat_midi_out_open(in_name, nm, sizeof nm)) {
        if (!g_try_logged) { g_try_logged = 1; od2_log("midiout: no output port for %s (lights off; retried every 2 s)", in_name); }
        return;
    }
    g_fake = 0;
    start(nm, now_seconds());
}
/* every frame while the input is open: the output closed (dropped, or not there yet) -> retry every ~2 s.
 * Also with the lights OFF: the pad-mode echo needs the output (the lights stay off). */
void midiout_retry(const char *in_name, double now) {
    if (g_on || !in_name || now < g_next_try) return;
    midiout_connect(in_name, 0);
}

void midiout_fake(const char *name, double now) {
    if (g_on) midiout_disconnect(0);
    snprintf(g_fake_name, sizeof g_fake_name, "%s", name);
    g_fake = 1;
    start(name, now);
}

/* everything dark: learned lights, anything lit, and the extras' list -- each note once */
static void all_off(void) {
    owned_update();
    memset(g_off, 0, sizeof g_off);
    for (int c = 0; c < 16; c++)
        for (int n = 0; n < 128; n++)
            if (g_owned[c][n] || g_cache[c][n] > 0) g_off[c][n] = 1;
    if (g_ex && g_ex->off) g_ex->off();               /* marks its notes in g_off, sends its CCs */
    for (int c = 0; c < 16; c++)
        for (int n = 0; n < 128; n++)
            if (g_off[c][n]) note(c, n, 0, 1);
    cache_reset();
}

void midiout_disconnect(int lights_off) {
    if (!g_on) return;
    if (lights_off) g_fake_retry = 0;
    if (lights_off && g_enabled) all_off();
    if (!g_fake) plat_midi_out_close();
    od2_log("midiout: %s closed (%ld messages, %ld sysex, %ld errors)", g_name, g_sent, g_sysex, g_errs);
    g_on = 0; g_fake = 0; g_ex = NULL;
}

void midiout_enable(int on) {
    on = !!on;
    if (on == g_enabled) return;
    if (g_on && !on) all_off();                       /* dark, then silent */
    g_enabled = on;
    if (g_on && on) { cache_reset(); if (g_ex && g_ex->connect) g_ex->connect(g_now); }
}

const char *midiout_device(void) { return g_on ? g_name : NULL; }

/* Input side (mapping.c, as each note-on / note-off is parsed): a press or release
 * on one of the controller's echo notes is sent straight back with 0x7F. On the
 * FLX4 these are the pad-mode buttons: once a host talks to it, it only switches
 * the pad mode when the host echoes the button (the Mixxx DDJ-FLX4 script, padModeKeyPressed).
 * This is the ONLY message that may go to those notes, so it bypasses note(), the
 * cache, the sweep and the quit list. Sent whenever the output port is open, also
 * with the lights OFF and during MIDI learn, never at connect. */
void midiout_input_note(int status, int num) {
    if (!g_on || !g_ex || !g_ex->echo) return;
    int ch = status & 0x0F, hi = status & 0xF0;
    if (hi != 0x90 && hi != 0x80) return;
    uint8_t st = (uint8_t)(0x90 | ch);
    for (const uint8_t (*p)[2] = g_ex->echo; (*p)[0]; p++)
        if ((*p)[0] == st && (*p)[1] == num) { out_short(st, (uint8_t)num, 0x7F); return; }
}
void midiout_fail_test(int n) { g_fail_test = n; }
void midiout_stats(void) {
    od2_log("midiout: %s, %s, %ld messages, %ld sysex", g_on ? g_name : "not connected",
            g_enabled ? "lights on" : "lights off", g_sent, g_sysex);
}

void midiout_frame(double now) {
    g_now = now;
    if (!g_on) {                                      /* output closed while the input is open: retry */
        if (g_fake_retry && now >= g_next_try) { g_fake = 1; start(g_fake_name, now); }
        else if (!g_fake_retry) midiout_retry(mapping_midi_device(), now);
        return;
    }
    if (!g_enabled) return;
    owned_update();
    memset(g_claimed, 0, sizeof g_claimed);
    if (g_ex && g_ex->claim) g_ex->claim(now);
    for (int a = 1; a < NACT; a++) {                  /* changes only */
        if (!note_bound(a)) continue;
        const MidiBind *m = &g_midi_map[a];
        if (g_claimed[m->ch][m->num]) continue;
        int v = led_value(a, now);
        if (v >= 0) note(m->ch, m->num, v, 0);
    }
    if (g_ex && g_ex->frame) g_ex->frame(now);
    /* safety net: every 5 s, re-send every light sent so far (learned and extras), 6 per frame */
    if (g_sweep < 0 && now >= g_next_sweep) { g_sweep = 0; g_next_sweep = now + 5; }
    for (int sent = 0; g_sweep >= 0 && sent < 6 && !g_drop; ) {
        if (g_sweep >= 16 * 128) { g_sweep = -1; break; }
        int c = g_sweep / 128, n = g_sweep % 128;
        g_sweep++;
        if (g_cache[c][n] < 0) continue;
        note(c, n, g_cache[c][n], 1);
        sent++;
    }
    if (g_ex) {                                       /* keep-alive diagnostic, every 10 s */
        if (!g_fake) g_echo += plat_midi_echo_ccs();
        if (now >= g_echo_next) {
            g_echo_next = now + 10;
            od2_log("midiout: keepalive echo %d CCs", g_echo);
            g_echo = 0;
        }
    }
    if (g_drop) {
        od2_log("midiout: %s dropped after %d send errors in a row (retrying every 2 s)", g_name, g_err_run);
        int fake = g_fake;
        midiout_disconnect(0);
        g_fake_retry = fake;
        g_next_try = now + 2;
    }
}

/* =====================================================================================
 * Controller extras. To add a controller: write its functions and add a row to EXTRAS.
 * ===================================================================================== */

/* ---- Pioneer DDJ-FLX4 ---------------------------------------------------------------
 * From the Mixxx DDJ-FLX4 mapping: deck 1 / 2 buttons on 0x90 / 0x91, pads 0x97 / 0x99
 * (SHIFT 0x98 / 0x9A), level meters CC 0x02 on 0xB0 / 0xB1, track-loaded
 * animation 0x9F 0x00 / 0x01, keep-alive sysex every 200 ms. */
static const uint8_t FLX4_KEEPALIVE[12] = { 0xF0, 0x00, 0x40, 0x05, 0x00, 0x00, 0x04, 0x05, 0x00, 0x50, 0x02, 0xF7 };
static double g_fx_keep, g_fx_vu_next, g_fx_bank_until;
static int    g_fx_vu[2], g_fx_bank, g_fx_seq[2];

/* the bank indicator (the Mixxx DDJ-FLX4 script's updateBankLEDs): pads 1-4 in sampler mode, 0x96 and
 * 0x97 notes 0x30-0x33. When those notes are also learned sampler pads, it shows
 * for 1.5 s after a bank change and the pads show their samples again after. */
static int fx_bank_owns(int ch, int num, double now) { return !g_owned[ch][num] || now < g_fx_bank_until; }
static int fx_free(int ch, int num) { return !g_owned[ch & 15][num]; }

static void flx4_connect(double now) {
    if (mapping_midi_learning() <= 0) out_sysex(FLX4_KEEPALIVE, 12);   /* also asks for the knob positions */
    g_fx_keep = now + 0.2;
    out_short(0x9F, 0x00, 0x7F); out_short(0x9F, 0x01, 0x7F);   /* the script's init: track-loaded animation */
    for (int k = 0; k < 2; k++) { g_fx_seq[k] = g_eng.deck[k].load_seq; g_fx_vu[k] = -1; }
    g_fx_bank = g_smp_bank; g_fx_bank_until = now + 1.5;
    g_fx_vu_next = now;
}
static void flx4_claim(double now) {
    if (g_smp_bank != g_fx_bank) { g_fx_bank = g_smp_bank; g_fx_bank_until = now + 1.5; }
    for (int i = 0; i < 4; i++) {
        if (fx_bank_owns(6, 0x30 + i, now)) g_claimed[6][0x30 + i] = 1;
        if (fx_bank_owns(7, 0x30 + i, now)) g_claimed[7][0x30 + i] = 1;
    }
}
static void flx4_frame(double now) {
    if (now >= g_fx_keep && mapping_midi_learning() <= 0) {   /* keep-alive: every 200 ms (paused during MIDI learn) */
        out_sysex(FLX4_KEEPALIVE, 12);
        g_fx_keep += 0.2; if (g_fx_keep < now) g_fx_keep = now + 0.2;
    }
    if (now >= g_fx_vu_next) {                        /* level meters, <= 30 Hz, on change */
        g_fx_vu_next = now + 1.0 / 30;
        for (int k = 0; k < 2; k++) {
            float v = g_ui.vu[k], db = v > 1e-5f ? 20 * log10f(v) : -60;   /* the deck screen's meter scale */
            float lvl = (db + 48) / 48; if (lvl < 0) lvl = 0; if (lvl > 1) lvl = 1;
            int iv = (int)lroundf(lvl * 127);
            if (iv != g_fx_vu[k]) { g_fx_vu[k] = iv; out_short((uint8_t)(0xB0 + k), 0x02, (uint8_t)iv); }
        }
    }
    for (int k = 0; k < 2; k++) {                     /* trackLoadedLED: on every new load */
        const Deck *d = &g_eng.deck[k];
        if (d->load_seq != g_fx_seq[k]) { g_fx_seq[k] = d->load_seq; out_short(0x9F, (uint8_t)k, d->track ? 0x7F : 0x00); }
    }
    for (int i = 0; i < 4; i++) {
        int v = i == g_smp_bank ? 0x7F : 0x00;
        if (fx_bank_owns(6, 0x30 + i, now)) note(6, 0x30 + i, v, 0);
        if (fx_bank_owns(7, 0x30 + i, now)) note(7, 0x30 + i, v, 0);
    }
    for (int k = 0; k < 2; k++) {                     /* lights with no action of their own (when not learned) */
        const Deck *d = &g_eng.deck[k];
        int ch = k;                                    /* 0x90 / 0x91 */
        if (fx_free(ch, 0x47)) note(ch, 0x47, deck_play_led(d, now), 0);   /* SHIFT + PLAY shows PLAY */
        if (fx_free(ch, 0x48)) note(ch, 0x48, deck_cue_led(d, now), 0);    /* SHIFT + CUE shows CUE */
        /* loop IN / OUT (and their SHIFT notes): lit while a track is loaded, blinking in a loop, as the script did */
        int lin = !d->track ? 0 : d->loop_on ? BLINK(now, 1.0) : 0x7F;
        static const uint8_t LOOPN[4] = { 0x10, 0x11, 0x4C, 0x4E };
        for (int j = 0; j < 4; j++) if (fx_free(ch, LOOPN[j])) note(ch, LOOPN[j], lin, 0);
        int re = d->loop_on ? 0x7F : 0x00;            /* RELOOP / EXIT (+ SHIFT): lit in a loop */
        if (fx_free(ch, 0x4D)) note(ch, 0x4D, re, 0);
        if (fx_free(ch, 0x50)) note(ch, 0x50, re, 0);
    }
}
static void off_mark(int ch, int num) { g_off[ch & 15][num & 127] = 1; }
static void flx4_off(void) {                         /* the script's shutdown: marks notes, all_off sends each once */
    out_short(0xB0, 0x02, 0); out_short(0xB1, 0x02, 0);
    for (int i = 0; i < 8; i++)
        for (int c = 7; c <= 10; c++) { off_mark(c, 0x30 + i); off_mark(c, 0x00 + i); }   /* pads 0x97-0x9A, all modes */
    for (int i = 0; i < 4; i++) off_mark(6, 0x30 + i);                                   /* bank indicator on 0x96 */
    static const uint8_t DECKN[] = { 0x0B, 0x0C, 0x47, 0x48, 0x58, 0x54, 0x10, 0x11, 0x4C, 0x4E, 0x4D, 0x50 };
    for (int k = 0; k < 2; k++) for (size_t j = 0; j < sizeof DECKN; j++) off_mark(k, DECKN[j]);
    off_mark(4, 0x47); off_mark(4, 0x43);             /* BEAT FX on / off */
}

/* the pad-mode buttons, deck 1 / 2 (SHIFT versions included: keyboard, pad FX2, beat
 * loop, key shift). A host message to one of these SETS that pad mode on the FLX4,
 * so no light, refresh or quit message may ever go there (the Mixxx DDJ-FLX4 script
 * never sent to them at shutdown either). The only message they get is the echo of a press
 * (midiout_input_note), which is what makes the pads switch mode at all. */
static const uint8_t FLX4_NEVER[][2] = {
    { 0x90, 0x1B }, { 0x90, 0x69 }, { 0x90, 0x1E }, { 0x90, 0x6B }, { 0x90, 0x20 }, { 0x90, 0x6D }, { 0x90, 0x22 }, { 0x90, 0x6F },
    { 0x91, 0x1B }, { 0x91, 0x69 }, { 0x91, 0x1E }, { 0x91, 0x6B }, { 0x91, 0x20 }, { 0x91, 0x6D }, { 0x91, 0x22 }, { 0x91, 0x6F },
    { 0, 0 },
};

static const Extras EXTRAS[] = {
    { "FLX4", flx4_connect, flx4_claim, flx4_frame, flx4_off, FLX4_NEVER, FLX4_NEVER },   /* mode buttons: never lit, presses echoed */
};
static const Extras *find_extras(const char *name) {
    for (size_t i = 0; i < sizeof EXTRAS / sizeof EXTRAS[0]; i++)
        if (name && strstr(name, EXTRAS[i].match)) return &EXTRAS[i];
    return NULL;
}
