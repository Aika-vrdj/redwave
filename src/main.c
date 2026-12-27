/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* decks4all: entry point, pad input, frame loop, offline test mode. */
#define _GNU_SOURCE
#include "od2.h"
#include "keyrb.h"
#include "rbshift.h"
#include "plat.h"
#include "../third_party/stb_image_write.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

double now_seconds(void) {
#if defined(_WIN32)
    static double inv; if (!inv) inv = 1.0 / (double)SDL_GetPerformanceFrequency();
    return (double)SDL_GetPerformanceCounter() * inv;
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
#endif
}
void od2_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[%8.2f] ", now_seconds());
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static int envi(const char *k, int d) { const char *v = getenv(k); return v && *v ? atoi(v) : d; }
static float envf(const char *k, float d) { const char *v = getenv(k); return v && *v ? (float)atof(v) : d; }
static const char *envs(const char *k, const char *d) { const char *v = getenv(k); return v && *v ? v : d; }

static char g_music[1024], g_data[1024], g_cache[1024];
static int  g_pending_cue[2];
static int  g_quit;

/* ---- pad ----------------------------------------------------------------- */
/* Logical buttons are named by the LABEL printed on the R36 Ultra, which is
 * Nintendo-style: A right, B bottom, X top, Y left. Physical positions come
 * from ROCKNIX's own map (DEVICE_BTN_EAST etc.), passed in by the launcher. */
const char *BNAME[B_COUNT] = { "A", "B", "X", "Y", "L1", "R1", "L2", "R2", "SELECT", "START",
                               "L3", "R3", "UP", "DOWN", "LEFT", "RIGHT" };
static int    g_map[64];
static int    g_held[B_COUNT];
static int    g_key_btn[SDL_NUM_SCANCODES];      /* a held key: the button it pressed + 1 (menus, arrows, Enter) */
static int    g_key_act[SDL_NUM_SCANCODES];      /* ... or the action it pressed (the deck keys) */
static SDL_Window *g_deck_win;                    /* F11 */
static double g_deck_focus_at = -10;              /* when the deck window last gained focus (Esc guard) */
static Uint32 g_down_at[B_COUNT], g_repeat_at[B_COUNT];
static int    g_axis[4];
static double g_last_input;              /* idle throttling: last button / stick activity */
static double g_start;
static float  g_inv[4];
static SDL_Joystick *g_joy;
static SDL_GameController *g_gc;          /* desktop: any standard gamepad, by position */
static int g_desktop;                      /* not started by the PortMaster launcher */
static int g_pad_sim = -1;                  /* tests: padsim=1 / 0 acts as if a gamepad is / is not connected */
/* the mapping page's button column: the keyboard on a computer with no gamepad connected,
 * else the pad buttons (handheld, or a gamepad plugged in; a MIDI controller is not a pad) */
int map_keys_mode(void) {
    if (!plat_desktop()) return 0;                    /* (= g_desktop, which the test mode does not set) */
    if (g_pad_sim >= 0) return !g_pad_sim;
    return !g_gc && !(g_joy && SDL_JoystickGetAttached(g_joy));
}

static void pad_config(void) {
    for (int i = 0; i < 64; i++) g_map[i] = -1;
    struct { const char *env; int def; int btn; } m[] = {
        { "OD2_BTN_EAST", 1, B_A }, { "OD2_BTN_SOUTH", 0, B_B }, { "OD2_BTN_NORTH", 2, B_X }, { "OD2_BTN_WEST", 3, B_Y },
        { "OD2_BTN_L1", 4, B_L1 }, { "OD2_BTN_R1", 5, B_R1 }, { "OD2_BTN_L2", 6, B_L2 }, { "OD2_BTN_R2", 7, B_R2 },
        { "OD2_BTN_SELECT", 8, B_SELECT }, { "OD2_BTN_START", 9, B_START },
        { "OD2_BTN_L3", 11, B_L3 }, { "OD2_BTN_R3", 12, B_R3 },
        { "OD2_BTN_UP", 13, B_UP }, { "OD2_BTN_DOWN", 14, B_DOWN }, { "OD2_BTN_LEFT", 15, B_LEFT }, { "OD2_BTN_RIGHT", 16, B_RIGHT },
    };
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
        int idx = envi(m[i].env, m[i].def);
        if (idx >= 0 && idx < 64) g_map[idx] = m[i].btn;
    }
    g_axis[0] = envi("OD2_AXIS_LX", 0); g_axis[1] = envi("OD2_AXIS_LY", 1);
    g_axis[2] = envi("OD2_AXIS_RX", 2); g_axis[3] = envi("OD2_AXIS_RY", 3);
    g_inv[0] = envi("OD2_INVERT_LX", 0) ? -1 : 1; g_inv[1] = envi("OD2_INVERT_LY", 0) ? -1 : 1;
    g_inv[2] = envi("OD2_INVERT_RX", 0) ? -1 : 1; g_inv[3] = envi("OD2_INVERT_RY", 0) ? -1 : 1;
}

static float g_fake_axis[4]; static int g_fake_on;   /* test mode: stickAx= etc. */
static float axis(int a) {
    float v;
    if (g_fake_on) return g_fake_axis[a];
    if (g_gc) {
        static const SDL_GameControllerAxis ax[4] = { SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY,
                                                      SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY };
        v = SDL_GameControllerGetAxis(g_gc, ax[a]) / 32767.f;
    } else if (g_joy) v = SDL_JoystickGetAxis(g_joy, g_axis[a]) / 32767.f * g_inv[a];
    else return 0;
    float dz = envf("OD2_DEADZONE", 0.14f), av = fabsf(v);
    if (av < dz) return 0;
    v = (v < 0 ? -1 : 1) * (av - dz) / (1 - dz);
    return v > 1 ? 1 : v < -1 ? -1 : v;
}

/* ---- actions ------------------------------------------------------------- */

static void browse_to(const char *dir, const char *select_path);
/* test builds: one line per quantized PLAY (engine.c play_align_apply), for checking on hardware */
static void pq_log_poll(void) {
#ifdef RW_TEST_BUILD
    static int seen[2];
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        int s = atomic_load(&((Deck *)d)->pq_seq);
        if (s == seen[k]) continue;
        seen[k] = s;
        od2_log("play quant: deck %c shift %+.1f ms (phase lead %.3f / deck %.3f) sync %d", 'A' + k, d->pq_ms, d->pq_pl, d->pq_pd, d->pq_sync);
        if (d->pq_wait > 0) od2_log("play quant: deck %c waits %.1f ms, then plays from 0:00", 'A' + k, d->pq_wait);
    }
#endif
}

static void load_to(int k) {
    if (g_lib.n == 0) return;
    if (g_lib.e[g_ui.sel].kind != LIB_TRACK) {         /* a folder: open it */
        char p[1024]; snprintf(p, sizeof p, "%s", g_lib.e[g_ui.sel].path);
        browse_to(p, NULL); return;
    }
    Deck *d = &g_eng.deck[k];
    LibEntry *e = &g_lib.e[g_ui.sel];
    if (!e->missing && !e->info) {                    /* not checked by the worker yet: one stat now */
        struct stat st;
        if (stat(e->path, &st) != 0 || !S_ISREG(st.st_mode)) {   /* the worker reads these under g_lib.mu */
            SDL_LockMutex(g_lib.mu); e->missing = 1; e->state = -1; g_lib.nmissing++; SDL_UnlockMutex(g_lib.mu);
        }
    }
    if (e->missing) {                                 /* a crate's track whose file is not there: never load */
        ui_toast("MISSING: %s -- the file is not on disk", e->title);
        if (helper_visible()) helper_toast("Missing file -- not loaded");
        od2_log("load: refused, missing %s", e->path);
        return;
    }
    if (d->playing) {
        ui_toast("DECK %c is playing -- pause it to load", 'A' + k);
        if (helper_visible()) helper_toast("Deck %c is playing -- pause it to load", 'A' + k);
        od2_log("load: refused, deck %c is playing (playing %d, touch %d, follow %d, speed %.3f, brake %d, preview %d, at %.1f s)", 'A' + k,
                d->playing, d->mj_touch, d->mj_follow, d->cur_speed, d->brake, d->cue_preview, deck_seconds(d));
        return;
    }
    Track *t = e->named ? track_load_named(e->path, g_eng.rate, g_cache, e->artist, e->title)   /* a crate's names */
                        : track_load(e->path, g_eng.rate, g_cache);
    deck_load(d, t);
    g_pending_cue[k] = 1;
    g_ui.browser = 0;
    ui_toast("DECK %c: %s", 'A' + k, e->title);
}

/* shared with the helper window and the BROWSE_* / LOAD_* actions */
static int sel_ok(void) {
    if (g_lib.n <= 0) return 0;
    if (g_ui.sel < 0) g_ui.sel = 0;
    if (g_ui.sel >= g_lib.n) g_ui.sel = g_lib.n - 1;
    return 1;
}
void browse_back(void) {
    if (g_lib.src == LIBSRC_LIST) { source_folders(); return; }   /* a crate: back to the folders */
    if (g_lib.n > 0 && g_lib.e[0].kind == LIB_UP) {   /* up a folder, keeping the one we came from selected */
        char up[1024], from[1024];
        snprintf(up, sizeof up, "%s", g_lib.e[0].path); snprintf(from, sizeof from, "%s", g_lib.root);
        browse_to(up, from);
    }
}
/* the helper's search hides the selected row: never act on what cannot be seen */
static int sel_hidden(void) {
    if (!helper_hides_sel()) return 0;
    ui_toast("Clear the search first (Esc in the library window)");
    return 1;
}
void browse_open(void) {
    if (!sel_ok() || sel_hidden()) return;
    if (g_lib.e[g_ui.sel].kind == LIB_UP) browse_back();
    else if (g_lib.e[g_ui.sel].kind == LIB_DIR) load_to(0);          /* opens it */
}
void browse_load(int k) {
    if (!sel_ok() || sel_hidden()) return;
    if (g_lib.e[g_ui.sel].kind == LIB_UP) browse_back();   /* keeps the folder we came from selected */
    else load_to(k & 1);
}

static void browser_press(int b) {
    switch (b) {
    case B_RIGHT: if (g_lib.n > 0 && g_lib.e[g_ui.sel].kind != LIB_TRACK) load_to(0); break;
    case B_LEFT: browse_back(); break;
    case B_UP:    g_ui.sel--; break;
    case B_DOWN:  g_ui.sel++; break;
    case B_L1:    g_ui.sel -= 10; break;
    case B_R1:    g_ui.sel += 10; break;
    case B_Y:     load_to(0); break;
    case B_B:     load_to(1); break;
    case B_X:     deck_play(&g_eng.deck[0]); break;
    case B_A:     deck_play(&g_eng.deck[1]); break;
    case B_START: g_ui.browser = 0; break;
    case B_R2:    g_ui.settings = 1; break;
    case B_L2:    if (g_lib.n > 0 && g_lib.e[g_ui.sel].kind == LIB_TRACK && !g_lib.e[g_ui.sel].missing) editor_open(g_lib.e[g_ui.sel].path, g_cache); break;
    }
    if (g_ui.sel < 0) g_ui.sel = 0;
    if (g_ui.sel >= g_lib.n) g_ui.sel = g_lib.n - 1;
}

/* ---- settings submenus ------------------------------------------------------- */
/* the mapping menu's selection (g_ui.sub_sel, an action) moved by d shown rows;
 * +-1 wraps, bigger steps stop at the ends; hidden actions are skipped */
static void map_sel_step(int d) {
    int n = mapping_menu_rows(), r = mapping_menu_row(g_ui.sub_sel) + d;
    if (d == 1 || d == -1) r = (r + n) % n;
    else r = r < 0 ? 0 : r >= n ? n - 1 : r;
    g_ui.sub_sel = mapping_menu_act(r);
}
/* keyboard column: the A key clears a row's MIDI control only on a second press on the same
 * row (A is also deck A's CUE key, so people press it to try it). Anything else, another row,
 * a click, leaving the page or 3 s ends the wait; a held key does not repeat (key_event) */
#define MAP_CLEAR_S 3000
static struct { int act; Uint32 until; } g_mclr;
static void map_clear_cancel(void) { g_mclr.act = 0; }
static void map_clear_midi_now(int act) {
    map_clear_cancel();
    if (!g_midi_map[act].type) { ui_toast("No MIDI to clear"); return; }
    memset(&g_midi_map[act], 0, sizeof g_midi_map[act]);
    od2_log("mapping: %s MIDI cleared (keyboard column: pad buttons kept)", mapping_action_key(act));
    ui_toast("MIDI CLEARED");
}
static void mapping_menu_press(int b) {
    char m[200];
    int act = g_ui.sub_sel;                          /* row 0 = reset, row k = action k */
    if (b != B_Y) map_clear_cancel();
    if (g_ui.map_wait && map_keys_mode()) { g_ui.map_wait = 0; ui_toast("No gamepad -- button assignment cancelled"); return; }
    if (g_ui.map_wait) {
        if (b == B_SELECT) return;
        g_ui.map_wait = 0;
        mapping_assign_pad(act, g_held[B_SELECT], b, m, sizeof m);
        if (m[0]) ui_toast("%s", m);
        return;
    }
    if (mapping_midi_learning() > 0) { mapping_midi_learn(-1); ui_toast("MIDI learn cancelled"); return; }
    switch (b) {
    case B_UP:   map_sel_step(-1); g_ui.map_confirm = 0; break;
    case B_DOWN: map_sel_step(+1); g_ui.map_confirm = 0; break;
    case B_L1:   map_sel_step(-8); g_ui.map_confirm = 0; break;
    case B_R1:   map_sel_step(+8); g_ui.map_confirm = 0; break;
    case B_A:
        if (act == 0) {
            if (!g_ui.map_confirm) { g_ui.map_confirm = 1; ui_toast("Press %s again to restore the default mapping", ui_btn(B_A)); break; }
            mapping_defaults(); g_ui.map_confirm = 0; ui_toast("DEFAULT MAPPING RESTORED");
        } else if (action_continuous(act) == 2) ui_toast(act == ACT_BROWSE_SCROLL || act == ACT_CRATE_SCROLL ? "For the browse knob: press %s, then turn it" : "For a jog wheel: press %s, then turn it", ui_btn(B_X));
        else if (action_continuous(act)) ui_toast("For a MIDI fader / knob: press %s, then move it", ui_btn(B_X));
        else if (map_keys_mode()) ui_toast("The keyboard keys are fixed (F1 shows them) -- %s: MIDI learn", ui_btn(B_X));
        else { g_ui.map_wait = 1; g_ui.map_wait_until = SDL_GetTicks() + 6000; }
        break;
    case B_X:
        if (act == 0) break;
        if (!mapping_midi_device()) { ui_toast("No MIDI device -- plug one in over USB (OTG)"); break; }
        mapping_midi_learn(act);
        break;
    case B_Y:
        if (map_keys_mode()) g_ui.map_confirm = 0;  /* the keyboard's A ends a pending RESTORE (the confirms never mix) */
        if (act == 0) break;
        if (map_keys_mode()) {                       /* no pad column on screen: clear only the MIDI part, never a hidden pad button */
            if (!g_midi_map[act].type) { map_clear_cancel(); ui_toast("No MIDI to clear"); break; }
            if (g_mclr.act == act) { map_clear_midi_now(act); break; }
            g_mclr.act = act; g_mclr.until = SDL_GetTicks() + MAP_CLEAR_S;
            ui_toast("Press A again to clear the MIDI control");   /* the A key is the pad's Y on this page */
            od2_log("mapping: %s: A again to clear its MIDI", mapping_action_key(act));
            break;
        }
        mapping_clear(act, m, sizeof m); ui_toast("%s", m[0] ? m : "CLEARED");
        break;
    case B_B: case B_START:
        g_ui.sub = 0; g_ui.map_wait = 0; mapping_midi_learn(-1); mapping_save();
        break;
    }
}

static void effects_menu_press(int b) {
    switch (b) {
    case B_UP:    g_ui.sub_sel = (g_ui.sub_sel + NEFFECTS - 1) % NEFFECTS; break;
    case B_DOWN:  g_ui.sub_sel = (g_ui.sub_sel + 1) % NEFFECTS; break;
    case B_LEFT:  effects_row_change(g_ui.sub_sel, -1); break;
    case B_RIGHT: case B_A: effects_row_change(g_ui.sub_sel, +1); break;
    case B_B: case B_START: g_ui.sub = 0; settings_save(); break;
    }
}

static void audio_menu_press(int b) {
    switch (b) {
    case B_UP:    g_ui.sub_sel = (g_ui.sub_sel + NAUDIO - 1) % NAUDIO; break;
    case B_DOWN:  g_ui.sub_sel = (g_ui.sub_sel + 1) % NAUDIO; break;
    case B_LEFT:  audio_row_change(g_ui.sub_sel, -1); break;
    case B_RIGHT: case B_A: audio_row_change(g_ui.sub_sel, +1); break;
    case B_B: case B_START: g_ui.sub = 0; settings_save(); break;
    }
}

/* leaving Settings: save, and if the BPM range changed, re-analyse the folder
 * on screen (other folders follow when they are opened: their cached results
 * carry the old range and count as not analysed) */
static void settings_close(void) {
    g_ui.settings = 0;
    settings_save();
    if (g_ui.reanalyse) {
        g_ui.reanalyse = 0;
        source_reload();
        const char *what = g_lib.src == LIBSRC_LIST ? "crate" : "folder";
        int lo = atomic_load(&g_bpm_lo);
        if (lo) ui_toast("Re-analysing this %s for %d - %d BPM", what, lo, 2 * lo);
        else ui_toast("Re-analysing this %s (BPM range AUTO)", what);
    }
}

static void settings_press(int b) {
    if (g_ui.sub == 1) { mapping_menu_press(b); return; }
    if (g_ui.sub == 2) { audio_menu_press(b); return; }
    if (g_ui.sub == 4) { effects_menu_press(b); return; }
    if (g_ui.sub == 3) {                               /* credits: scroll, back */
        if (b == B_UP && g_ui.sub_scroll > 0) g_ui.sub_scroll--;
        else if (b == B_DOWN) g_ui.sub_scroll++;       /* clamped when drawn */
        else if (b == B_B || b == B_START || b == B_A) g_ui.sub = 0;
        return;
    }
    switch (b) {
    case B_UP:    g_ui.set_sel = (g_ui.set_sel + NSETTINGS - 1) % NSETTINGS; break;
    case B_DOWN:  g_ui.set_sel = (g_ui.set_sel + 1) % NSETTINGS; break;
    case B_LEFT:  settings_change(g_ui.set_sel, -1); break;
    case B_RIGHT: case B_A: settings_change(g_ui.set_sel, +1); break;
    case B_B: case B_R2: case B_START: settings_close(); break;
    }
}

/* ---- grid editor input ---------------------------------------------------- */
static const float ED_ZOOMS[] = { 1, 2, 4, 8, 16 };

static void editor_bpm_step(double d) {
    Track *t = g_ed.t; if (!t) return;
    double b = t->bpm > 0 && atomic_load(&t->analysed) == 1 ? t->bpm : 120;
    editor_bpm_set(round((b + d) * 1000) / 1000);
}

static void editor_press(int b) {
    if (g_held[B_SELECT]) {
        Track *t = g_ed.t;
        int grid = t && atomic_load(&t->analysed) == 1 && t->bpm > 0;
        switch (b) {
        case B_L2: if (grid) { editor_bpm_set(t->bpm * 0.5); ui_toast("BPM HALVED"); } break;
        case B_R2: if (grid) { editor_bpm_set(t->bpm * 2.0); ui_toast("BPM DOUBLED"); } break;
        case B_A:  if (grid) { editor_round_bpm(); ui_toast("BPM ROUNDED"); } break;
        case B_B:  editor_revert(); ui_toast("GRID: back to how it was"); break;
        case B_X:  editor_auto(); break;
        case B_Y:  editor_snap_to_hit(); break;
        case B_L1: deck_tap_bpm(2); break;            /* TAP BPM (also T on the keyboard) */
        case B_UP: case B_DOWN: {
            int z = 2;
            for (int i = 0; i < 5; i++) if (fabsf(ED_ZOOMS[i] - g_ed.zoom) < 0.01f) z = i;
            z += b == B_UP ? -1 : 1; if (z < 0) z = 0; if (z > 4) z = 4;
            g_ed.zoom = ED_ZOOMS[z];
            break;
        }
        }
        return;
    }
    switch (b) {
    case B_START: editor_toggle_play(); break;
    case B_B:     editor_close(); break;
    case B_A:     editor_set_downbeat(); ui_toast("BEAT 1 HERE"); break;
    case B_Y:     editor_beat_here(); ui_toast("BEAT ON THE PLAYHEAD"); break;
    case B_X:     g_eng.ed_metro = !g_eng.ed_metro; ui_toast("METRONOME %s", g_eng.ed_metro ? "ON" : "OFF"); break;
    case B_LEFT:  editor_shift_ms(-1); break;
    case B_RIGHT: editor_shift_ms(+1); break;
    case B_UP:    editor_bpm_step(+0.01); break;
    case B_DOWN:  editor_bpm_step(-0.01); break;
    case B_L1:    editor_seek_beats(-4); break;
    case B_R1:    editor_seek_beats(+4); break;
    case B_L2:    editor_seek_beats(-64); break;
    case B_R2:    editor_seek_beats(+64); break;
    }
}

/* held buttons repeat, getting faster; sticks scrub */
static void editor_continuous(float dt, const float *st) {
    Uint32 now = SDL_GetTicks();
    if (!g_held[B_SELECT]) {
        for (int b = B_LEFT; b <= B_RIGHT; b++)
            if (g_held[b] && now - g_down_at[b] > 300 && now - g_repeat_at[b] > 40) {
                g_repeat_at[b] = now;
                double ms = now - g_down_at[b] > 1500 ? 4 : 1;
                editor_shift_ms(b == B_LEFT ? -ms : ms);
            }
        /* BPM: a tap is 0.01. Held, it fine-tunes in 0.01 steps every 40 ms
         * (~0.25 BPM a second) for the first 3 s; after that it runs through
         * whole BPM numbers every 100 ms (~10 a second, landing on round
         * values). Steps follow the clock, not the frame rate. */
        for (int b = B_UP; b <= B_DOWN; b++) {
            if (!g_held[b]) continue;
            Uint32 held = now - g_down_at[b];
            if (held > 3000) {
                Uint32 due0 = g_down_at[b] + 3000;
                if ((int32_t)(g_repeat_at[b] - due0) < 0) g_repeat_at[b] = due0;
                for (int k = 0; k < 3 && (int32_t)(now - g_repeat_at[b]) >= 0; k++) {
                    g_repeat_at[b] += 100;
                    Track *t = g_ed.t;
                    double cur = t && t->bpm > 0 && atomic_load(&t->analysed) == 1 ? t->bpm : 120;
                    editor_bpm_set(b == B_UP ? floor(cur + 1e-6) + 1 : ceil(cur - 1e-6) - 1);
                }
            } else if (held > 300) {
                Uint32 due0 = g_down_at[b] + 300;
                if ((int32_t)(g_repeat_at[b] - due0) < 0) g_repeat_at[b] = due0;
                for (int k = 0; k < 4 && (int32_t)(now - g_repeat_at[b]) >= 0; k++) {
                    g_repeat_at[b] += 40;
                    editor_bpm_step(b == B_UP ? 0.01 : -0.01);
                }
            }
        }
        int jb[4] = { B_L1, B_R1, B_L2, B_R2 }, jn[4] = { -4, 4, -64, 64 };
        for (int i = 0; i < 4; i++)
            if (g_held[jb[i]] && now - g_down_at[jb[i]] > 400 && now - g_repeat_at[jb[i]] > 160) {
                g_repeat_at[jb[i]] = now; editor_seek_beats(jn[i]);
            }
    }
    float x = st[0], fx = st[2];
    if (x != 0 || fx != 0) editor_seek(editor_pos() + (x * fabsf(x) * 6.0 + fx * fabsf(fx) * 0.25) * dt);
}


/* Stick gestures on the deck screen, made by pressing SELECT while a stick is
 * pushed:  up / down (an FX playing) -> lock the FX at that amount, or unlock
 * it;  left / right at least 75 % -> backspin (a playing deck).  That deck's
 * stick then does nothing until it is back in the centre, so the SELECT
 * layer's tempo / volume and the jog do not jump in. */
static int g_stick_used[2];
static float reach_scale(int a, float v);
static void select_gestures(void) {
    for (int k = 0; k < 2; k++) {
        float x = axis(k * 2), y = axis(k * 2 + 1);
        Deck *d = &g_eng.deck[k];
        if (fabsf(y) > fabsf(x) && fabsf(y) >= 0.25f) {     /* each direction locks on its own */
            float s = -reach_scale(k * 2 + 1, y);
            int dir = s > 0 ? 0 : 1;
            const char *nm = dir ? "DOWN" : "UP";
            if (g_ui.fx_lock[k][dir]) { g_ui.fx_lock[k][dir] = 0; ui_toast("DECK %c  %s FX UNLOCKED", 'A' + k, nm); }
            else {
                g_ui.fx_lock[k][dir] = 1; g_ui.fx_lock_val[k][dir] = fabsf(s);
                ui_toast("DECK %c  %s FX LOCKED  (stick %s + SELECT to unlock)", 'A' + k, nm, dir ? "down" : "up");
            }
            g_stick_used[k] = 1;
        } else if (fabsf(reach_scale(k * 2, x)) >= 0.75f) {
            if (d->playing && d->track) { atomic_fetch_add(&d->spin_req, 1); ui_toast("DECK %c  BACKSPIN", 'A' + k); }
            g_stick_used[k] = 1;
        }
    }
}

static void press(int b) {
    Deck *A = &g_eng.deck[0], *B = &g_eng.deck[1];
    g_last_input = now_seconds();
    g_held[b] = 1; g_down_at[b] = g_repeat_at[b] = SDL_GetTicks();
    if (b == B_SELECT) { if (!g_ui.settings && !g_ed.open && !g_ui.browser) select_gestures(); return; }
    if (g_held[B_SELECT] && b == B_START) { if (g_ui.settings) settings_save(); g_quit = 1; return; }
    if (g_ui.settings) { settings_press(b); return; }
    if (g_ed.open) { editor_press(b); return; }
    if (g_ui.browser) { browser_press(b); return; }
    /* the deck screen: whatever the mapping says (the default is the original layout) */
    mapping_pad_press(b, g_held[B_SELECT]);
    (void)A; (void)B;
}

static void release(int b) {
    g_last_input = now_seconds();
    g_held[b] = 0;
    mapping_pad_release(b);
}

/* Esc in the deck window only ever backs out, one level per press: a pending
 * button assignment or MIDI learn, a settings page (mapping, audio routing,
 * credits), Settings itself (saves, as B does), the grid editor (as B does),
 * BROWSE (as START does). With nothing open it does nothing -- a stray key
 * must never end a live set; quitting is the window's X or SELECT + START.
 * The first such press of a session says so in a toast. */
static void esc_how(const char *how);
static void esc_press(void) { esc_how("Esc"); }
static void esc_how(const char *how) {
    static int told;
    const char *what = NULL;
    if (g_ui.keymap) { g_ui.keymap = 0; od2_log("main: %s closed the keyboard map", how); return; }
    if (g_ui.settings) {
        if (g_ui.sub == 1 && g_ui.map_wait) { g_ui.map_wait = 0; ui_toast("Cancelled"); what = "button assignment"; }
        else if (g_ui.sub == 1 && mapping_midi_learning() > 0) { mapping_midi_learn(-1); ui_toast("MIDI learn cancelled"); what = "MIDI learn"; }
        else if (g_ui.sub) { what = g_ui.sub == 1 ? "mapping" : g_ui.sub == 2 ? "audio routing" : g_ui.sub == 4 ? "effects" : "credits"; settings_press(B_B); }
        else { settings_close(); what = "settings"; }
    }
    else if (g_ed.open) { editor_close(); what = "grid editor"; }
    else if (g_ui.browser) { g_ui.browser = 0; what = "browse"; }
    if (what) { od2_log("main: %s closed %s", how, what); return; }
    od2_log("main: Esc -- nothing open, ignored%s", told ? "" : " (toast: Esc doesn't quit)");
    if (!told) { told = 1; ui_toast("Esc doesn't quit -- use the window's X"); }
}

/* ---- the deck window's keyboard ----------------------------------------------------
 * Its own fixed layout, by physical key (scancode), so it sits the same on any keyboard
 * layout; the F1 map names the keys as the user's layout prints them. Deck A on the left
 * hand, deck B on the right. Only on the deck screen and without Ctrl / Alt / Win; Shift
 * changes the arrows only. Menus, Settings, the grid editor and BROWSE keep the keys they
 * had (letters as pad buttons: L = A, K = B, S = X, A = Y, Q / W / O / P = L1 / L2 / R1 / R2,
 * Z / M = L3 / R3, Enter = START, left Shift = SELECT). Every key remembers what it pressed
 * and lets exactly that go, whatever changed meanwhile (Shift, a menu, the F1 map); the
 * deck window losing focus lets go of all of them. */
const KeyBind KEY_LAYOUT[] = {
    { SDL_SCANCODE_1, 0, ACT_A_HOTCUE_1, "HOT CUE 1" }, { SDL_SCANCODE_2, 0, ACT_A_HOTCUE_2, "HOT CUE 2" },
    { SDL_SCANCODE_3, 0, ACT_A_HOTCUE_3, "HOT CUE 3" }, { SDL_SCANCODE_4, 0, ACT_A_HOTCUE_4, "HOT CUE 4" },
    { SDL_SCANCODE_5, 0, ACT_A_TEMPO0, "TEMPO 0" },
    { SDL_SCANCODE_Q, 0, ACT_A_SYNC, "SYNC" }, { SDL_SCANCODE_W, 0, ACT_A_LOOP, "LOOP" },
    { SDL_SCANCODE_E, 0, ACT_A_LOOP_HALF, "LOOP \xC3\xB7" "2" }, { SDL_SCANCODE_R, 0, ACT_A_LOOP_X2, "LOOP x2" },
    { SDL_SCANCODE_T, 0, ACT_A_KEYLOCK, "KEY LOCK" },
    { SDL_SCANCODE_A, 0, ACT_A_CUE, "CUE" }, { SDL_SCANCODE_S, 0, ACT_A_PLAY, "PLAY" }, { SDL_SCANCODE_D, 0, ACT_A_PFL, "PHONES" },
    { SDL_SCANCODE_F, 0, ACT_A_HPF, "HPF LOCK" }, { SDL_SCANCODE_G, 0, ACT_A_TAP_BPM, "TAP BPM" },
    { SDL_SCANCODE_Z, 0, ACT_A_JUMP_BACK, "-16" }, { SDL_SCANCODE_X, 0, ACT_A_JUMP_BACK_8, "-8" },
    { SDL_SCANCODE_C, 0, ACT_A_JUMP_FWD_8, "+8" }, { SDL_SCANCODE_V, 0, ACT_A_JUMP_FWD, "+16" },
    { SDL_SCANCODE_B, 0, ACT_XF_A, "CUT A" },
    { SDL_SCANCODE_7, 0, ACT_B_HOTCUE_1, "HOT CUE 1" }, { SDL_SCANCODE_8, 0, ACT_B_HOTCUE_2, "HOT CUE 2" },
    { SDL_SCANCODE_9, 0, ACT_B_HOTCUE_3, "HOT CUE 3" }, { SDL_SCANCODE_0, 0, ACT_B_HOTCUE_4, "HOT CUE 4" },
    { SDL_SCANCODE_6, 0, ACT_B_TEMPO0, "TEMPO 0" },
    { SDL_SCANCODE_U, 0, ACT_B_SYNC, "SYNC" }, { SDL_SCANCODE_I, 0, ACT_B_LOOP, "LOOP" },
    { SDL_SCANCODE_O, 0, ACT_B_LOOP_HALF, "LOOP \xC3\xB7" "2" }, { SDL_SCANCODE_P, 0, ACT_B_LOOP_X2, "LOOP x2" },
    { SDL_SCANCODE_Y, 0, ACT_B_KEYLOCK, "KEY LOCK" },
    { SDL_SCANCODE_J, 0, ACT_B_CUE, "CUE" }, { SDL_SCANCODE_K, 0, ACT_B_PLAY, "PLAY" }, { SDL_SCANCODE_L, 0, ACT_B_PFL, "PHONES" },
    { SDL_SCANCODE_H, 0, ACT_B_HPF, "HPF LOCK" }, { SDL_SCANCODE_SEMICOLON, 0, ACT_B_TAP_BPM, "TAP BPM" },
    { SDL_SCANCODE_M, 0, ACT_B_JUMP_BACK, "-16" }, { SDL_SCANCODE_COMMA, 0, ACT_B_JUMP_BACK_8, "-8" },
    { SDL_SCANCODE_PERIOD, 0, ACT_B_JUMP_FWD_8, "+8" }, { SDL_SCANCODE_SLASH, 0, ACT_B_JUMP_FWD, "+16" },
    { SDL_SCANCODE_N, 0, ACT_XF_B, "CUT B" },
    { SDL_SCANCODE_LEFT, 1, ACT_LOAD_A, "LOAD A" }, { SDL_SCANCODE_RIGHT, 1, ACT_LOAD_B, "LOAD B" },
    { SDL_SCANCODE_UP, 1, ACT_QUANTIZE, "QUANTIZE" }, { SDL_SCANCODE_DOWN, 1, ACT_XF_CENTRE, "CENTRE" },
};
const int KEY_LAYOUT_N = (int)(sizeof KEY_LAYOUT / sizeof KEY_LAYOUT[0]);

static void keys_release_all(const char *why) {
    int n = 0;
    for (int s = 0; s < SDL_NUM_SCANCODES; s++) {
        if (g_key_act[s]) { int a = g_key_act[s]; g_key_act[s] = 0; mapping_act_up(a); n++; }
        if (g_key_btn[s]) { int b = g_key_btn[s] - 1; g_key_btn[s] = 0; if (g_held[b]) release(b); n++; }
    }
    if (n) od2_log("keys: %d held key%s let go (%s)", n, n == 1 ? "" : "s", why);
}

/* Settings > Keyboard hotkeys, from the F1 map (Enter or a click); held keys are let go in continuous() */
static void hotkeys_toggle(const char *how) {
    g_set.kb_hotkeys = !g_set.kb_hotkeys;
    settings_save();
    od2_log("keys: hotkeys %s (%s)", g_set.kb_hotkeys ? "on" : "off", how);
    ui_toast("Keyboard hotkeys %s", g_set.kb_hotkeys ? "ON" : "OFF");
}

/* a left click in the deck window (layout pixels) on the F1 map: only its switch takes one */
static void deck_click(int x, int y) {
    const int *r = g_ui.keymap_btn;
    if (g_ui.keymap && x >= r[0] && x < r[0] + r[2] && y >= r[1] && y < r[1] + r[3]) hotkeys_toggle("click");
}

/* ---- the deck window's mouse (desktop) -----------------------------------------------
 * What a click reaches is what the last frame drew there (ui_hit_at). Setup by mouse:
 * the Library and Settings icons, Settings and its pages, BROWSE, the mapping page.
 * The click that brings the window to the front presses nothing. */
#define FOCUS_CLICK_S 0.25                          /* a press this soon after the window got the focus brought it there */
static void mapping_click(const UiHit *h) {
    map_clear_cancel();                              /* a click ends a pending A-key clear */
    if (h->kind == HIT_CANCEL) {                     /* waiting for a pad button / MIDI control: a click cancels */
        if (g_ui.map_wait) { g_ui.map_wait = 0; ui_toast("Cancelled"); }
        else if (mapping_midi_learning() > 0) { mapping_midi_learn(-1); ui_toast("MIDI learn cancelled"); }
        return;
    }
    if (h->kind == HIT_ROW) {
        int act = mapping_menu_act(h->a);
        if (act != g_ui.sub_sel) { g_ui.sub_sel = act; g_ui.map_confirm = 0; }
        else if (act == 0) mapping_menu_press(B_A);  /* RESTORE THE DEFAULT MAPPING: twice, as with the pad */
        return;
    }
    g_ui.sub_sel = h->a;
    if (h->kind == HIT_MAP_CLEAR && map_keys_mode()) {   /* the x clears at once, as before (the A key asks twice) */
        if (g_ui.map_wait || mapping_midi_learning() > 0) { mapping_menu_press(B_Y); return; }   /* (only cancels the wait) */
        map_clear_midi_now(h->a); return;
    }
    mapping_menu_press(h->kind == HIT_MAP_PAD ? B_A : h->kind == HIT_MAP_MIDI ? B_X : B_Y);
}
static void settings_click(const UiHit *h) {
    if (g_ui.sub == 1) { mapping_click(h); return; }
    if (g_ui.sub == 3) return;                       /* credits: only the wheel and BACK */
    int *sel = g_ui.sub ? &g_ui.sub_sel : &g_ui.set_sel;
    if (h->kind == HIT_ROW) {
        if (*sel != h->a) { *sel = h->a; return; }   /* the first click selects */
        if (!g_ui.sub && h->a >= SET_EFFECTS) settings_press(B_A);   /* the selected page row opens it */
        return;
    }
    if (h->kind == HIT_DEC || h->kind == HIT_INC) {   /* < > change only the row already selected; elsewhere they select it */
        if (*sel != h->a) { *sel = h->a; return; }
        settings_press(h->kind == HIT_DEC ? B_LEFT : B_RIGHT);
    }
}
/* ---- the decks by mouse ---------------------------------------------------------------
 * One press at a time: a held button (CUE and hot cues preview while held, as on the pads),
 * a fader / knob / crossfader drag (moves by how far the mouse moves, never jumps to it), or
 * a waveform scrub (the platter, from 4 px of movement: a plain click on a playing deck does
 * nothing). Whatever is held is let go on the release, and also when the release is lost:
 * the window loses the focus, the mouse leaves it, a page (Settings, BROWSE, the editor, the
 * F1 map) opens, or the button is found up without a release (checked every frame). */
static struct { int on, kind, a, k, act, button, x, y, x0, touch, test; double rest, tick_at; } g_md;
static double g_mnow;                                  /* the frame's time (test time in tests) */
static struct { int k; double at; } g_mlift;           /* a scrubbed platter let go a moment later */
#define MOUSE_LIFT_S 0.08                              /* > the jog's 70 ms release window: no speed, so no coast */
static float *mixer_ptr(int k, int ctl) {
    Deck *d = &g_eng.deck[k];
    return ctl == MX_VOL ? &d->volume : ctl == MX_TRIM ? &d->trim : &d->eq[ctl - MX_HI];
}
static int mixer_act(int k, int ctl) {
    if (ctl == MX_VOL) return k ? ACT_B_VOL : ACT_A_VOL;
    if (ctl == MX_TRIM) return k ? ACT_B_TRIM : ACT_A_TRIM;
    return (k ? ACT_B_EQ_HI : ACT_A_EQ_HI) + ctl - MX_HI;
}
static void mouse_lift(void) { if (g_mlift.k) { deck_jog_touch(&g_eng.deck[g_mlift.k - 1], 0); g_mlift.k = 0; } }
static void mouse_end(const char *why) {
    if (!g_md.on) return;
    if (g_md.act) mapping_act_up(g_md.act);
    if (g_md.touch) {                                 /* a mouse scrub never flings the platter into a coast: */
        mouse_lift();                                 /* it is let go once it has been still for a moment */
        if (g_mnow - g_md.tick_at < MOUSE_LIFT_S) { g_mlift.k = g_md.k + 1; g_mlift.at = g_md.tick_at + MOUSE_LIFT_S; }
        else deck_jog_touch(&g_eng.deck[g_md.k], 0);
    }
    if (why) od2_log("mouse: let go (%s)", why);
    g_ui.mouse_held[0] = g_ui.mouse_held[1] = 0;
    memset(&g_md, 0, sizeof g_md);
}
/* a press on the deck screen; 1 if it was the decks' */
static int deck_mouse_press(const UiHit *h, int x, int y, int button, int clicks) {
    const int off = ACT_B_CUE - ACT_A_CUE;
    int right = button == SDL_BUTTON_RIGHT;
    switch (h->kind) {
    case HIT_DECK_BTN: {
        int k = h->a / DB_N, id = h->a % DB_N, act = 0, hold = 0;
        switch (id) {
        case DB_CUE: act = ACT_A_CUE; hold = 1; break;
        case DB_PLAY: act = ACT_A_PLAY; break;
        case DB_SYNC: act = ACT_A_SYNC; break;
        case DB_PFL: act = ACT_A_PFL; break;
        case DB_JB8: act = right ? ACT_A_JUMP_BACK : ACT_A_JUMP_BACK_8; hold = 1; break;   /* right-click: 16 beats */
        case DB_JF8: act = right ? ACT_A_JUMP_FWD : ACT_A_JUMP_FWD_8; hold = 1; break;
        case DB_LHALF: act = ACT_A_LOOP_HALF; hold = 1; break;
        case DB_LOOP: act = ACT_A_LOOP; break;
        case DB_LX2: act = ACT_A_LOOP_X2; hold = 1; break;
        default: {
            int i = id - DB_HOT1;
            if (right) act = ACT_A_HOTCUE_DEL_1 + i;   /* right-click: delete */
            else { act = ACT_A_HOTCUE_1 + i; hold = 1; }   /* click: set or jump; held: preview, as the pads */
        }
        }
        if (right && id != DB_JB8 && id != DB_JF8 && id < DB_HOT1) return 1;   /* right-click does nothing else */
        act += k * off;
        od2_log("mouse: deck %c button %d -> %s%s", 'A' + k, id, mapping_action_key(act), right ? " (right)" : "");
        mapping_act_down(act);
        if (hold) {                                  /* lit while held; let go on the release */
            g_md.on = 1; g_md.kind = h->kind; g_md.k = k; g_md.button = button;
            g_md.act = act == ACT_A_CUE + k * off || (act >= ACT_A_HOTCUE_1 + k * off && act <= ACT_A_HOTCUE_8 + k * off) ? act : 0;
            g_ui.mouse_held[k] |= 1 << id;
        }
        return 1;
    }
    case HIT_FADER: case HIT_XFADER: {
        int k = h->kind == HIT_FADER ? h->a / MX_N : 0, ctl = h->kind == HIT_FADER ? h->a % MX_N : 0;
        if (right) return 1;
        int act = h->kind == HIT_XFADER ? ACT_XFADER : mixer_act(k, ctl);
        if (clicks >= 2) {                           /* double-click: back to the default */
            if (h->kind == HIT_FADER && (ctl == MX_VOL || ctl == MX_TRIM) && g_eng.deck[k].playing) {   /* on air: no jump */
                od2_log("mouse: %s double-click ignored: deck %c is playing", mapping_action_key(act), 'A' + k);
                return 1;
            }
            float *p = h->kind == HIT_XFADER ? &g_eng.xfade : mixer_ptr(k, ctl);
            *p = h->kind == HIT_FADER && ctl == MX_VOL ? 1.f : 0.5f;
            if (h->kind == HIT_FADER && ctl >= MX_HI) g_eng.deck[k].eq_kill[ctl - MX_HI] = 0;
            mapping_mouse_moved(act);
            od2_log("mouse: %s reset by a double-click", mapping_action_key(act));
            return 1;
        }
        g_md.on = 1; g_md.kind = h->kind; g_md.a = h->a; g_md.k = k; g_md.button = button; g_md.x = x; g_md.y = y;
        return 1;
    }
    case HIT_QUANT: if (!right) mapping_act_down(ACT_QUANTIZE); return 1;
    case HIT_OVERVIEW: {
        if (right) return 1;
        double s = ui_overview_seconds(h->a, x);
        Deck *d = &g_eng.deck[h->a];
        if (s >= 0 && d->track) {
            double f = s * d->track->rate;
            if (d->loop_on && (f < d->loop_start || f >= d->loop_end)) deck_loop_toggle(d);   /* outside the loop: it ends */
            deck_seek_seconds(d, s); od2_log("mouse: deck %c overview -> %.1f s", 'A' + h->a, s);
        }
        return 1;
    }
    case HIT_TAP:                                    /* a click on the deck's BPM: TAP BPM */
        if (!right) { od2_log("mouse: deck %c BPM -> %s", 'A' + h->a, h->a ? "B_TAP_BPM" : "A_TAP_BPM"); mapping_act_down(h->a ? ACT_B_TAP_BPM : ACT_A_TAP_BPM); }
        return 1;
    case HIT_WAVE:
        if (right) return 1;
        g_md.on = 1; g_md.kind = h->kind; g_md.k = h->a; g_md.button = button; g_md.x = g_md.x0 = x; g_md.y = y;
        return 1;
    }
    return 0;
}
static void mouse_motion(int x, int y) {
    if (!g_md.on) return;
    int dx = x - g_md.x, dy = y - g_md.y;
    if (g_md.kind == HIT_FADER || g_md.kind == HIT_XFADER) {
        int th, xw; ui_mixer_geom(&th, &xw);
        float *p; int act;
        if (g_md.kind == HIT_XFADER) { p = &g_eng.xfade; act = ACT_XFADER; *p += (float)dx / (xw > 20 ? xw : 20); }
        else {
            int k = g_md.a / MX_N, ctl = g_md.a % MX_N;
            p = mixer_ptr(k, ctl); act = mixer_act(k, ctl);
            *p -= (float)dy / (th > 20 ? th : 20);
            if (ctl >= MX_HI && dy) g_eng.deck[k].eq_kill[ctl - MX_HI] = 0;
        }
        if (*p < 0) *p = 0;
        if (*p > 1) *p = 1;
        if (dx || dy) mapping_mouse_moved(act);
    } else if (g_md.kind == HIT_WAVE) {
        Deck *d = &g_eng.deck[g_md.k];
        if (!g_md.touch && abs(x - g_md.x0) >= 4 && d->track) { g_md.touch = 1; deck_jog_touch(d, 1); dx = x - g_md.x0; }
        if (g_md.touch && dx) {                      /* the song moves with the mouse: left = later */
            g_md.rest += -dx * ui_wave_spp(g_md.k) / deck_jog_sec_per_tick();
            int t = (int)g_md.rest; g_md.rest -= t;
            if (t) { deck_jog_ticks(d, t); g_md.tick_at = g_mnow; }
        }
    }
    g_md.x = x; g_md.y = y;
}
static void mouse_release(int button) { if (g_md.on && button == g_md.button) mouse_end(NULL); }

/* A song dragged out of the library window onto a deck (the decks by mouse only). The library
 * window keeps the mouse while its button is down (SDL's capture), so the deck under the
 * pointer is found from the desktop position and the deck window's place, size and logical
 * scaling (high DPI, fullscreen bars). The deck window lights the deck while the song is
 * over it; letting go there loads it as LOAD_A / LOAD_B do. */
static int g_test_drop_y = -9999;                     /* tests: hgdeck=Y, the deck window's layout y under the drag */
static int drop_deck_at_mouse(void) {
    if (!ui_deck_mouse() || g_ui.settings || g_ui.browser || g_ed.open || g_ui.keymap) return -1;
    if (g_test_drop_y != -9999) return ui_deck_at(g_test_drop_y);
    if (!g_deck_win) return -1;
    int gx, gy, wx, wy, ww, wh;
    SDL_GetGlobalMouseState(&gx, &gy);
    SDL_GetWindowPosition(g_deck_win, &wx, &wy); SDL_GetWindowSize(g_deck_win, &ww, &wh);
    if (gx < wx || gy < wy || gx >= wx + ww || gy >= wy + wh) return -1;
    SDL_Renderer *r = SDL_GetRenderer(g_deck_win);
    float lx = (float)(gx - wx), ly = (float)(gy - wy);
    if (r) SDL_RenderWindowToLogical(r, gx - wx, gy - wy, &lx, &ly);
    if (lx < 0 || lx >= SCREEN_W) return -1;
    return ui_deck_at((int)ly);
}
void deck_drop_hover(int outside) { int k = outside ? drop_deck_at_mouse() : -1; g_ui.drop_deck = k + 1; }
int deck_drop_now(void) {
    int k = g_ui.drop_deck ? drop_deck_at_mouse() : -1;   /* only where it was shown */
    g_ui.drop_deck = 0;
    return k;
}
static void mouse_watch(double now) {               /* every frame: a release that never came */
    g_mnow = now;
    if (g_mlift.k && now >= g_mlift.at) mouse_lift();
    if (!g_md.on) return;
    const char *why = !ui_deck_mouse() ? "mouse control switched off" : g_ui.settings ? "Settings opened" : g_ui.browser ? "BROWSE opened"
                    : g_ed.open ? "the editor opened" : g_ui.keymap ? "the keyboard map opened" : NULL;
    if (why) mouse_end(why);
    else if (!g_md.test && !(SDL_GetGlobalMouseState(NULL, NULL) & SDL_BUTTON(g_md.button))) mouse_end("the button is up, its release was not seen");
}

/* mouse control OFF: BROWSE on the deck window is the controller's (Settings stay mouse-closable) */
static int browse_mouse_off(void) { return g_ui.browser && !g_ui.settings && !g_set.mouse_decks; }
static void mouse_press(int x, int y, int button, int clicks) {
    if (!ui_mouse_ui()) return;
    mouse_end("a new press");
    mouse_lift();
    if (now_seconds() - g_deck_focus_at < FOCUS_CLICK_S) { od2_log("mouse: press at %d,%d ignored (it brought the window to the front)", x, y); return; }
    g_last_input = now_seconds();
    if (g_ui.keymap) { if (button == SDL_BUTTON_LEFT) deck_click(x, y); return; }
    if (browse_mouse_off()) { od2_log("mouse: press at %d,%d ignored (BROWSE, mouse control off)", x, y); return; }
    UiHit h; int got = ui_hit_at(x, y, &h);
    if (got && h.kind >= HIT_DECK_BTN && !g_ui.settings && !g_ui.browser && !g_ed.open) { deck_mouse_press(&h, x, y, button, clicks); return; }
    if (button == SDL_BUTTON_RIGHT) {                /* on a menu page: back (or cancel the wait for a button) */
        if (g_ui.settings && got && h.kind == HIT_CANCEL) mapping_click(&h);
        else if (g_ui.settings || g_ui.browser) esc_how("right-click");
        return;
    }
    if (button != SDL_BUTTON_LEFT || !got) return;
    od2_log("mouse: click %d,%d -> hit %d (%d)%s", x, y, h.kind, h.a, clicks > 1 ? " double" : "");
    switch (h.kind) {
    case HIT_LIBRARY: helper_toggle(); return;
    case HIT_SETTINGS: g_ui.settings = 1; g_ui.sub = 0; return;
    case HIT_BACK: esc_how("BACK"); return;
    }
    if (g_ui.settings) { settings_click(&h); return; }
    if (g_ui.browser && h.kind == HIT_ROW && h.a >= 0 && h.a < g_lib.n) {
        g_ui.sel = h.a;
        if (clicks >= 2 && g_lib.e[h.a].kind != LIB_TRACK) browse_open();   /* double-click: into the folder (or up) */
    }
}
static void mouse_wheel(int dy) {
    if (!ui_mouse_ui() || !dy || g_ui.keymap || browse_mouse_off()) return;   /* off: the wheel would change what LOAD takes */
    g_last_input = now_seconds();
    int up = dy > 0, n = dy > 0 ? dy : -dy;
    for (int i = 0; i < n; i++) {
        if (g_ui.settings && g_ui.sub == 1) { if (!g_ui.map_wait && mapping_midi_learning() <= 0) map_sel_step(up ? -3 : 3); }
        else if (g_ui.settings && g_ui.sub == 3) settings_press(up ? B_UP : B_DOWN);
        else if (g_ui.settings) {                    /* moves the selection, stopping at the ends */
            int *sel = g_ui.sub ? &g_ui.sub_sel : &g_ui.set_sel, max = g_ui.sub == 2 ? NAUDIO : g_ui.sub == 4 ? NEFFECTS : NSETTINGS;
            if (up ? *sel > 0 : *sel < max - 1) *sel += up ? -1 : 1;
        }
        else if (g_ui.browser) { g_ui.sel += up ? -3 : 3; if (g_ui.sel < 0) g_ui.sel = 0; if (g_ui.sel >= g_lib.n) g_ui.sel = g_lib.n - 1; }
    }
}

/* F4: Settings open / close from any screen, whatever Keyboard hotkeys and Mouse control say
 * (with hotkeys off it is the keyboard's only way in). Closing is as Esc / B: a sub page saves
 * on the way out (the mapping page also ends a wait for a button or a MIDI learn), then Settings
 * saves. Over BROWSE or the grid editor it opens on top and closes back to them. */
static void settings_key_f4(void) {
    if (g_mclr.act) { od2_log("mapping: MIDI clear for %s not confirmed (F4)", mapping_action_key(g_mclr.act)); map_clear_cancel(); }
    if (g_ui.keymap) g_ui.keymap = 0;                  /* the F1 map gives way */
    if (!g_ui.settings) {
        g_ui.settings = 1; g_ui.sub = 0;
        od2_log("keys: F4 opened Settings%s", g_set.kb_hotkeys ? "" : " (hotkeys off)");
        return;
    }
    /* as Esc: a button assignment or MIDI learn that waits is cancelled first (no key gets
     * assigned), then each page's own back (it saves, as the mapping page's), then close */
    if (g_ui.sub == 1 && g_ui.map_wait) { g_ui.map_wait = 0; od2_log("keys: F4 cancelled the button assignment"); }
    if (g_ui.sub == 1 && mapping_midi_learning() > 0) { mapping_midi_learn(-1); od2_log("keys: F4 cancelled MIDI learn"); }
    for (int i = 0; i < 6 && g_ui.sub; i++) settings_press(B_B);
    settings_close();
    od2_log("keys: F4 closed Settings (saved)");
}

/* one key of the deck window (also the tests' key= commands) */
static void key_event(int down, int sc, SDL_Keycode sym, int mod, int repeat) {
    if (repeat || sc <= 0 || sc >= SDL_NUM_SCANCODES) return;
    if (!down) {                                       /* let go of what this key pressed, whatever the screen is now */
        if (g_key_act[sc]) { int a = g_key_act[sc]; g_key_act[sc] = 0; mapping_act_up(a); }
        if (g_key_btn[sc]) { int b = g_key_btn[sc] - 1; g_key_btn[sc] = 0; if (g_held[b]) release(b); }
        return;
    }
    g_ui.kb_hints = 1;                                 /* hint bars: show keys */
    if (g_key_act[sc] || g_key_btn[sc]) return;        /* still down (a KEYUP went elsewhere) */
    switch (sym) {
    case SDLK_ESCAPE:                                  /* backs out only, never quits (esc_press); a fresh press, not just after focus came here */
        if (now_seconds() - g_deck_focus_at >= 1.0) esc_press();
        else od2_log("main: Esc ignored (deck window focused %.2f s ago)", now_seconds() - g_deck_focus_at);
        return;
    case SDLK_F1: if (g_mclr.act) { od2_log("mapping: MIDI clear for %s not confirmed (F1)", mapping_action_key(g_mclr.act)); map_clear_cancel(); }
        g_ui.keymap = !g_ui.keymap; od2_log("keys: keyboard map %s", g_ui.keymap ? "shown" : "closed"); return;
    case SDLK_F2: helper_toggle(); return;             /* desktop: the helper window on / off */
    case SDLK_F4:                                      /* Settings open / close, hotkeys on or off (Alt+F4 stays the window's) */
        if (mod & (KMOD_ALT | KMOD_CTRL | KMOD_GUI)) return;
        settings_key_f4(); return;
    case SDLK_F3: helper_focus_switch(); return;       /* keyboard focus to the helper window (shows it) */
    case SDLK_F11:                                     /* desktop: fullscreen on / off */
        if (g_desktop && g_deck_win)
            SDL_SetWindowFullscreen(g_deck_win, (SDL_GetWindowFlags(g_deck_win) & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
        return;
    case SDLK_f: if (mod & KMOD_CTRL) { helper_focus_search(); return; } break;   /* Ctrl+F: search in the helper window */
    }
    int other = mod & (KMOD_CTRL | KMOD_ALT | KMOD_GUI), shift = (mod & KMOD_SHIFT) != 0;
    if (g_ui.keymap) {                                 /* the map takes the keys until it is closed; Enter flips the switch */
        if ((sym == SDLK_RETURN || sym == SDLK_KP_ENTER) && !other && !shift) hotkeys_toggle("Enter in the keyboard map");
        return;
    }
    int menus = g_ui.settings || g_ed.open, deck = !menus && !g_ui.browser;
    if (!g_set.kb_hotkeys) {                           /* OFF: nothing on the deck screen (no toast); BROWSE, Settings and the
                                                        * grid editor only by plain arrows and Enter (and Esc, above) */
        if (deck || other || shift) return;
        int b = sym == SDLK_UP ? B_UP : sym == SDLK_DOWN ? B_DOWN : sym == SDLK_LEFT ? B_LEFT : sym == SDLK_RIGHT ? B_RIGHT :
                sym == SDLK_RETURN || sym == SDLK_KP_ENTER ? B_START : -1;
        if (b >= 0) { g_key_btn[sc] = b + 1; press(b); }
        return;
    }
    if (!menus && !other && shift && (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_RIGHT)) {   /* BROWSE too: load */
        int a = sc == SDL_SCANCODE_LEFT ? ACT_LOAD_A : ACT_LOAD_B;
        g_key_act[sc] = a; mapping_act_down(a); return;
    }
    if (deck) {
        static int told;
        if (!told) { told = 1; ui_toast("Keyboard: F1 shows the keys"); }
        if (other) return;
        int arrow = sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_RIGHT || sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_DOWN;
        for (int i = 0; i < KEY_LAYOUT_N; i++)
            if (KEY_LAYOUT[i].sc == sc && (!arrow || KEY_LAYOUT[i].shift == shift)) {
                g_key_act[sc] = KEY_LAYOUT[i].act; mapping_act_down(KEY_LAYOUT[i].act); return;
            }
        int b = sc == SDL_SCANCODE_UP ? B_UP : sc == SDL_SCANCODE_DOWN ? B_DOWN : sc == SDL_SCANCODE_LEFT ? B_LEFT :
                sc == SDL_SCANCODE_RIGHT ? B_RIGHT : sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER ? B_START : -1;
        if (b >= 0) { g_key_btn[sc] = b + 1; press(b); }   /* the pad map: crossfader, zoom, BROWSE */
        return;
    }
    if (sc == SDL_SCANCODE_T && !other && !shift && g_ed.open && !g_ui.settings) { deck_tap_bpm(2); return; }   /* the grid editor: TAP BPM */
    int b = -1;                                        /* menus and BROWSE: the keys as pad buttons, as before */
    switch (sym) {
    case SDLK_a: b = B_Y; break; case SDLK_s: b = B_X; break;
    case SDLK_k: b = B_B; break; case SDLK_l: b = B_A; break;
    case SDLK_q: b = B_L1; break; case SDLK_w: b = B_L2; break;
    case SDLK_o: b = B_R1; break; case SDLK_p: b = B_R2; break;
    case SDLK_UP: b = B_UP; break; case SDLK_DOWN: b = B_DOWN; break;
    case SDLK_LEFT: b = B_LEFT; break; case SDLK_RIGHT: b = B_RIGHT; break;
    case SDLK_RETURN: b = B_START; break; case SDLK_LSHIFT: b = B_SELECT; break;
    case SDLK_z: b = B_L3; break; case SDLK_m: b = B_R3; break;
    }
    if (b >= 0) { g_key_btn[sc] = b + 1; press(b); }
}

/* Handheld sticks rarely reach full scale (the R36 Ultra tops out near 80 %).
 * The FX amount is scaled by the furthest the stick has been seen to go, so
 * a full push always means full effect -- a full filter cut, for example. */
static float g_reach[4] = { 0.72f, 0.72f, 0.72f, 0.72f };
static float reach_scale(int a, float v) {
    float av = fabsf(v);
    if (av > g_reach[a]) g_reach[a] = av > 1 ? 1 : av;
    float r = v / g_reach[a];
    return r > 1 ? 1 : r < -1 ? -1 : r;
}

/* continuous controls, every frame */
/* the LIMIT light: the limiter's reduction in dB, up at once, down 8 dB a second */
static void limit_meter(float dt) {
    float r = g_eng.lim_red; g_eng.lim_red = 0;
    if (r > 0.9999f) r = 0.9999f;
    g_ui.lim_db = fmaxf(r > 0 ? -20 * log10f(1.f - r) : 0, fmaxf(g_ui.lim_db - 8 * dt, 0));
}

/* hotkeys switched off (any way: Settings, the F1 map): let go of the keys held now (CUE, a crossfader slide) */
static void hotkeys_watch(void) {
    static int was = -1;
    if (was == 1 && !g_set.kb_hotkeys) keys_release_all("hotkeys off");
    was = g_set.kb_hotkeys;
}

/* the gamepad went away while the mapping page waited for one of its buttons: the page now
 * shows the keyboard (map_keys_mode), which has no button learning, so the wait ends */
static void map_pad_watch(void) {
    if (g_mclr.act && (SDL_GetTicks() > g_mclr.until || !g_ui.settings || g_ui.sub != 1 || g_ui.sub_sel != g_mclr.act || g_ui.keymap)) {
        od2_log("mapping: MIDI clear for %s not confirmed", mapping_action_key(g_mclr.act));
        map_clear_cancel();
    }
    if (g_ui.map_wait && map_keys_mode()) {
        g_ui.map_wait = 0; ui_toast("Gamepad disconnected -- button assignment cancelled");
        od2_log("mapping: pad assignment cancelled (no gamepad)");
    }
}

static void continuous(float dt) {
    hotkeys_watch();
    map_pad_watch();
    Uint32 now = SDL_GetTicks();
    float st[4] = { axis(0), axis(1), axis(2), axis(3) };
    if (st[0] != 0 || st[1] != 0 || st[2] != 0 || st[3] != 0) g_last_input = now_seconds();
    for (int k = 0; k < 2; k++) {
        Deck *d = &g_eng.deck[k];
        float x = st[k * 2], y = st[k * 2 + 1];
        float ftarget = 0;                             /* stick FX: + up effect, - down effect */
        if (g_stick_used[k]) {                         /* a gesture was made: wait for the centre */
            if (fabsf(x) < 0.15f && fabsf(y) < 0.15f) g_stick_used[k] = 0;
            else x = y = 0;
        }
        if (g_ui.settings || g_ed.open) { d->jog = 0; }
        else if (g_ui.browser) {
            d->jog = 0;
            if (k == 0 && fabsf(y) > 0.2f) {
                static float acc; acc += y * dt * 14;
                while (acc >= 1) { g_ui.sel++; acc -= 1; }
                while (acc <= -1) { g_ui.sel--; acc += 1; }
            }
        } else if (g_held[B_SELECT]) {
            d->jog = 0;
            if (x != 0) deck_tempo_nudge(d, 0.04 * (d->range / 0.16) * x * x * x * dt);
            if (y != 0) { d->volume -= y * 0.9f * dt; if (d->volume < 0) d->volume = 0; if (d->volume > 1) d->volume = 1; }
        } else {
            if (fabsf(x) >= fabsf(y)) { d->jog = x; }
            else { d->jog = 0; ftarget = -reach_scale(k * 2 + 1, y); }
            if (ftarget == 0) ftarget = g_midi_fx[k];          /* a MIDI FX knob, when the stick rests */
        }
        /* the two effects are independent: a locked one holds (everywhere), the
         * other still follows the stick */
        float tg[2] = { ftarget > 0 ? ftarget : 0, ftarget < 0 ? -ftarget : 0 };
        for (int i = 0; i < 2; i++) if (g_ui.fx_lock[k][i]) tg[i] = g_ui.fx_lock_val[k][i];
        float a = dt * 18; if (a > 1) a = 1;
        for (int i = 0; i < 2; i++) {
            d->fx_amt[i] += (tg[i] - d->fx_amt[i]) * a;
            if (d->fx_amt[i] < 0.002f) d->fx_amt[i] = 0;
        }
        d->filter = d->fx_amt[0] - d->fx_amt[1];
        /* VU decay */
        float v = d->vu; d->vu = 0;
        g_ui.vu[k] = fmaxf(v, g_ui.vu[k] * powf(0.05f, dt));
    }
    limit_meter(dt);
    if (g_ed.open && !g_ui.settings) editor_continuous(dt, st);
    else if (g_ui.settings && g_ui.sub) {
        if (g_ui.map_wait && SDL_GetTicks() > g_ui.map_wait_until) { g_ui.map_wait = 0; ui_toast("No button pressed -- nothing changed"); }
        if (!g_ui.map_wait && mapping_midi_learning() <= 0)
            for (int b = B_UP; b <= B_RIGHT; b++)
                if (g_held[b] && now - g_down_at[b] > 350 && now - g_repeat_at[b] > 90) {
                    g_repeat_at[b] = now;
                    if (g_ui.sub == 3) { if (b <= B_DOWN) settings_press(b); continue; }
                    if (b <= B_DOWN && g_ui.sub == 1) map_sel_step(b == B_UP ? -1 : 1);
                    else if (b <= B_DOWN && g_ui.sub == 4) g_ui.sub_sel = (g_ui.sub_sel + (b == B_UP ? NEFFECTS - 1 : 1)) % NEFFECTS;
                    else if (b <= B_DOWN) g_ui.sub_sel = (g_ui.sub_sel + (b == B_UP ? NAUDIO - 1 : 1)) % NAUDIO;
                    else if (g_ui.sub == 4 && g_ui.sub_sel < 6) effects_row_change(g_ui.sub_sel, b == B_LEFT ? -1 : 1);   /* not the on / off row */
                    else if (g_ui.sub == 2 && (g_ui.sub_sel == 5 || g_ui.sub_sel == 6)) audio_row_change(g_ui.sub_sel, b == B_LEFT ? -1 : 1);
                }
    } else if (g_ui.settings) {
        for (int b = B_UP; b <= B_RIGHT; b++)
            if (g_held[b] && now - g_down_at[b] > 350 && now - g_repeat_at[b] > 120) {
                g_repeat_at[b] = now;
                if (b <= B_DOWN) g_ui.set_sel = (g_ui.set_sel + (b == B_UP ? NSETTINGS - 1 : 1)) % NSETTINGS;
                else if (g_ui.set_sel != SET_FEEDS && g_ui.set_sel != SET_LEDS && g_ui.set_sel != SET_LIMITER && g_ui.set_sel != SET_KEYENG && g_ui.set_sel != SET_KBHOT && g_ui.set_sel != SET_MOUSE)   /* on / off: once per press */
                    settings_change(g_ui.set_sel, b == B_LEFT ? -1 : 1);
            }
    } else if (g_ui.browser) {
        for (int b = B_UP; b <= B_DOWN; b++)
            if (g_held[b] && now - g_down_at[b] > 300 && now - g_repeat_at[b] > 55) {
                g_repeat_at[b] = now; g_ui.sel += b == B_UP ? -1 : 1;
            }
        if (g_ui.sel < 0) g_ui.sel = 0;
        if (g_ui.sel >= g_lib.n) g_ui.sel = g_lib.n - 1;
    } else {
        for (int b = 0; b < B_COUNT; b++) {           /* crossfader buttons slide while held */
            if (!g_held[b] || now - g_down_at[b] <= 180) continue;
            int a = mapping_held_action(b);
            if (a == ACT_XF_LEFT)  { g_eng.xfade -= 1.2f * dt; if (g_eng.xfade < 0) g_eng.xfade = 0; }
            if (a == ACT_XF_RIGHT) { g_eng.xfade += 1.2f * dt; if (g_eng.xfade > 1) g_eng.xfade = 1; }
        }
    }
    g_ui.select_held = g_held[B_SELECT];
}

/* once analysis is known, park a freshly loaded deck on its auto cue
 * (or at once on the cue saved for this track) */
static double g_cue_seen[2] = { -1, -1 };          /* main cue as last saved / loaded, frames */
static void apply_pending_cues(void) {
    for (int k = 0; k < 2; k++) {
        Deck *d = &g_eng.deck[k];
        if (!g_pending_cue[k] || !d->track) continue;
        int an = atomic_load(&d->track->analysed);
        if (an == 0 && d->track->saved_cue < 0) continue;
        double cs = d->track->saved_cue >= 0 ? d->track->saved_cue : an == 1 ? d->track->default_cue : d->track->audio_start;
        engine_lock();
        if (!d->playing && d->pos < 1 && d->cue < 1) { d->cue = cs * d->track->rate; d->pos = d->cue; d->mj_target = d->pos; }
        engine_unlock();
        g_pending_cue[k] = 0;
        g_cue_seen[k] = d->cue;
    }
}

/* the main CUE point is kept per track (with the hot cues): save it when the user moves it */
static void save_moved_cues(void) {
    static const Track *seen_t[2];
    for (int k = 0; k < 2; k++) {
        Deck *d = &g_eng.deck[k];
        if (d->track != seen_t[k]) { seen_t[k] = d->track; g_cue_seen[k] = d->cue; continue; }
        if (!d->track || g_pending_cue[k] || d->cue == g_cue_seen[k]) continue;
        g_cue_seen[k] = d->cue;
        d->track->saved_cue = d->cue / d->track->rate;
        cues_save(d->track);
    }
}

/* Handheld (PortMaster): the launcher sets OD2_MUSIC and OD2_DATA.
 * Desktop: settings in the per-user app folder; music from the command line,
 * else OD2_MUSIC, else the last folder dropped on the window, else ~/Music. */
static void save_music_dir(void) {
    char p[1100]; snprintf(p, sizeof p, "%s/music_dir.txt", g_data);
    FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%s\n", g_music); fclose(f); }
}
static void setup_paths(const char *arg_music) {
    if (!g_desktop) {
        snprintf(g_music, sizeof g_music, "%s", envs("OD2_MUSIC", "/roms/music"));
        snprintf(g_data, sizeof g_data, "%s", envs("OD2_DATA", "./data"));
        if (!getenv("OD2_TEST")) {                     /* the folder browsed last time, if it is still there */
            char p[1100], d[1024] = ""; snprintf(p, sizeof p, "%s/music_dir.txt", g_data);
            FILE *f = fopen(p, "r");
            if (f) { if (fgets(d, sizeof d, f)) d[strcspn(d, "\r\n")] = 0; fclose(f); }
            struct stat st;
            if (d[0] && stat(d, &st) == 0 && S_ISDIR(st.st_mode)) snprintf(g_music, sizeof g_music, "%s", d);
        }
    } else {
        const char *d = getenv("OD2_DATA");
        if (d && *d) snprintf(g_data, sizeof g_data, "%s", d); else plat_data_dir(g_data, sizeof g_data);
        g_music[0] = 0;
        if (arg_music) snprintf(g_music, sizeof g_music, "%s", arg_music);
        else if (getenv("OD2_MUSIC") && *getenv("OD2_MUSIC")) snprintf(g_music, sizeof g_music, "%s", getenv("OD2_MUSIC"));
        else {
            char p[1100]; snprintf(p, sizeof p, "%s/music_dir.txt", g_data);
            FILE *f = fopen(p, "r");
            if (f) { if (fgets(g_music, sizeof g_music, f)) g_music[strcspn(g_music, "\r\n")] = 0; fclose(f); }
        }
        if (!g_music[0]) plat_music_dir(g_music, sizeof g_music);
    }
    snprintf(g_cache, sizeof g_cache, "%s/cache", g_data);
    plat_mkdir(g_data); plat_mkdir(g_cache);
}

/* the browser moves to another folder (remembered for next time) */
static void set_source_setting(const char *s) {
    if (strcmp(g_set.helper_source, s)) { str_copy(g_set.helper_source, sizeof g_set.helper_source, s); helper_settings_dirty(); }
}

static void browse_to(const char *dir, const char *select_path) {
    int was_list = g_lib.src == LIBSRC_LIST;
    char d[1024]; str_copy(d, sizeof d, dir);         /* dir may point into g_lib */
    library_reopen(d);
    str_copy(g_music, sizeof g_music, d);
    if (!getenv("OD2_TEST")) save_music_dir();
    g_ui.sel = 0; g_ui.scroll = 0;
    if (select_path) {
        for (int i = 0; i < g_lib.n; i++) if (!strcmp(g_lib.e[i].path, select_path)) { g_ui.sel = i; break; }
    } else if (g_lib.n > 1 && g_lib.e[0].kind == LIB_UP) g_ui.sel = 1;  /* the first thing inside */
    set_source_setting("folders");
    if (was_list) helper_source_changed();
}

/* ---- sources: FOLDERS and the crates ------------------------------------------------
 * The song list (g_lib) shows the folder browsed last or one crate. g_music
 * stays the folder, so FOLDERS goes back to it with the track that was
 * selected there. */
static char g_folder_sel[1024];                       /* the selected path when FOLDERS was left */

static int g_src_pending = -1;                        /* CRATE_SCROLL / NEXT / PREV: where the knob is (0 FOLDERS, i + 1 crate i) */
static char g_src_pending_name[CRATE_NAME_MAX + 8];   /* that crate's name: the index can move if crates change meanwhile */
/* the pending knob position now, found again by the crate's name; -1 none (or the crate is gone) */
static int src_pending_now(void) {
    if (g_src_pending <= 0) return g_src_pending;
    int i = crate_find(g_src_pending_name);
    return i < 0 ? -1 : i + 1;
}
static double g_src_at, g_src_now;                    /* when it last moved; the frame clock */
#define SOURCE_SETTLE 0.4                              /* seconds the knob must rest before the source opens */

void source_folders(void) {
    g_src_pending = -1;
    if (g_lib.src != LIBSRC_LIST) return;
    char keep[1024]; str_copy(keep, sizeof keep, g_folder_sel);
    browse_to(g_music, keep[0] ? keep : NULL);
}

void source_crate(int i) {
    g_src_pending = -1;
    if (i < 0 || i >= crates_count()) return;
    if (g_lib.src == LIBSRC_FOLDER) str_copy(g_folder_sel, sizeof g_folder_sel, g_lib.n > 0 && g_ui.sel >= 0 && g_ui.sel < g_lib.n ? g_lib.e[g_ui.sel].path : "");
    char name[CRATE_NAME_MAX + 8]; str_copy(name, sizeof name, crate_name(i));
    int n; const CrateItem *it = crate_items(i, &n);
    library_open_list(name, it, n);
    g_ui.sel = 0; g_ui.scroll = 0;
    char s[CRATE_NAME_MAX + 16]; snprintf(s, sizeof s, "crate:%s", name);
    set_source_setting(s);
    helper_source_changed();
}

int source_index(void) {
    if (g_lib.src != LIBSRC_LIST) return 0;
    int i = crate_find(g_lib.src_name);
    return i < 0 ? 0 : i + 1;
}

int source_pending(void) { return src_pending_now(); }

/* the crate knob (clamped) and buttons (wrap round). The name shows at once (the
 * helper's sidebar, or a toast); the source opens when the knob has rested
 * SOURCE_SETTLE s (source_poll), so turning through ten crates opens one. */
void source_step(int d, int wrap) {
    int pn = src_pending_now();
    int n = crates_count() + 1, cur = pn >= 0 ? pn : source_index(), nx = cur + d;
    if (wrap) nx = ((nx % n) + n) % n;
    else nx = nx < 0 ? 0 : nx >= n ? n - 1 : nx;
    if (nx == cur) return;
    g_src_pending = nx; g_src_at = g_src_now;
    str_copy(g_src_pending_name, sizeof g_src_pending_name, nx > 0 ? crate_name(nx - 1) : "");
    char b[300];
    if (nx == 0) {
        const char *m = g_music; for (const char *q = g_music; *q; q++) if ((*q == '/' || *q == '\\') && q[1]) m = q + 1;
        snprintf(b, sizeof b, "FOLDERS  \xC2\xB7  %.200s", g_music[0] ? m : "all drives");
    } else snprintf(b, sizeof b, "CRATE  %.200s  \xC2\xB7  %d tracks", crate_name(nx - 1), crate_ntracks(nx - 1));
    helper_toast("%s", b);                            /* in the helper, or on the deck screen when it is hidden */
}

/* every frame: open the source the knob stopped on */
void source_poll(double now) {
    g_src_now = now;
    if (g_src_pending < 0 || now - g_src_at < SOURCE_SETTLE) return;
    int nx = src_pending_now(); g_src_pending = -1;
    if (nx < 0 || nx > crates_count()) return;          /* its crate was deleted meanwhile */
    if (nx != source_index()) { if (nx == 0) source_folders(); else source_crate(nx - 1); }
}

/* the source again (its crate changed on disk / was renamed, or the BPM range changed) */
void source_reload(void) {
    if (g_lib.src == LIBSRC_LIST) {
        int i = crate_find(g_lib.src_name);
        if (i < 0) { source_folders(); return; }
        char keep[1024]; str_copy(keep, sizeof keep, g_lib.n > 0 && g_ui.sel >= 0 && g_ui.sel < g_lib.n ? g_lib.e[g_ui.sel].path : "");
        char name[CRATE_NAME_MAX + 8]; str_copy(name, sizeof name, crate_name(i));
        int n; const CrateItem *it = crate_items(i, &n);
        library_open_list(name, it, n);
        int s = keep[0] ? library_find(keep) : -1;
        g_ui.sel = s >= 0 ? s : 0;
    } else {
        char d[1024]; str_copy(d, sizeof d, g_lib.root);
        int keep = g_ui.sel;
        library_reopen(d);
        g_ui.sel = keep < g_lib.n ? keep : 0;
    }
}

/* desktop: a folder (or a track in it) dropped on the window becomes the music folder */
static void drop_path(const char *p) {
    char dir[1024]; snprintf(dir, sizeof dir, "%s", p);
    struct stat st;
    if (stat(dir, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {                       /* a file: use its folder */
        char *s1 = strrchr(dir, '/'), *s2 = strrchr(dir, '\\');
        char *s = s1 > s2 ? s1 : s2; if (!s) return; *s = 0;
    }
    browse_to(dir, NULL);
    g_ui.browser = 1;
    ui_toast("Music folder: %d tracks", g_lib.ntracks);
}
void browse_drop_path(const char *p) { drop_path(p); }

/* the list source saved last time (helper_source = crate:NAME), if that crate is still there */
static void restore_source(void) {
    if (strncmp(g_set.helper_source, "crate:", 6)) return;
    int i = crate_find(g_set.helper_source + 6);
    if (i >= 0) { source_crate(i); od2_log("library: back in crate %s", crate_name(i)); }
    else od2_log("library: crate %s is gone, showing the folder", g_set.helper_source + 6);
}
static void load_settings(void) { settings_load(g_data); }

/* ---- offline test mode ----------------------------------------------------
 * OD2_TEST=1 OD2_LOAD_A=file OD2_LOAD_B=file OD2_SECONDS=20
 * OD2_SCRIPT="0:A.play,0:B.play,2:B.sync,19:shot=/tmp/a.png" OD2_WAV=/tmp/o.wav
 */
static SDL_Renderer *g_shot_r; static SDL_Surface *g_shot_s;
static int g_spdlog;                                  /* spdlog=1: log deck speed every block around a brake */
static int g_joglog;                                  /* joglog=1: log the platter state every block it is on, and the one after */
static double g_test_now;                             /* test time, for the fake MIDI output */
static int pc_try(int i, void *ctx) { return i != *(int *)ctx; }   /* portcheck: port *ctx is "busy" */

/* ---- screen size ------------------------------------------------------------
 * Logical size from the physical one. 720x720 stays 720x720 (1:1). Short
 * screens are drawn at 600 logical lines and scaled down (640x480 -> 800x600),
 * very tall ones at 720 and scaled up (1920x1080 -> 1280x720), so text keeps a
 * sensible size; the width always follows the screen's shape. */
int g_sw = 720, g_sh = 720;
void screen_pick(int w, int h) {
    if (w < 64 || h < 64) { w = 720; h = 720; }
    double lh = h < 600 ? 600 : h > 900 ? 720 : h, lw = w * lh / h;
    if (lw < 640) { lh = lh * 640 / lw; lw = 640; }
    if (lw > 1920) { lh = lh * 1920 / lw; lw = 1920; }
    if (lh > 1200) lh = 1200;
    g_sw = (int)(lw + 0.5); g_sh = (int)(lh + 0.5);
}
static int env_res(int *w, int *h) {
    const char *e = getenv("OD2_RES");
    return e && sscanf(e, "%dx%d", w, h) == 2;
}

/* tests: draw a frame off screen, so the mouse finds what is on screen now */
static void test_layout(void) {
    if (!g_shot_s) {
        g_shot_s = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 32, SDL_PIXELFORMAT_ABGR8888);
        g_shot_r = SDL_CreateSoftwareRenderer(g_shot_s);
        if (ui_init(g_shot_r) != 0) { od2_log("test: ui_init failed"); return; }
    }
    ui_draw(g_shot_r);
}
static void screenshot(const char *path) {
    if (!g_shot_s) {
        g_shot_s = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 32, SDL_PIXELFORMAT_ABGR8888);
        g_shot_r = SDL_CreateSoftwareRenderer(g_shot_s);
        if (ui_init(g_shot_r) != 0) { od2_log("test: ui_init failed"); return; }
    }
    ui_draw(g_shot_r);
    SDL_RenderPresent(g_shot_r);
    stbi_write_png(path, SCREEN_W, SCREEN_H, 4, g_shot_s->pixels, g_shot_s->pitch);
    od2_log("test: screenshot %s", path);
}

/* keytest=LIST[|DUMP]: key detection on every file in LIST (one path per line), timed;
 * DUMP gets the summed spectra for tuning the detector offline. Reads audio only. */
/* keysyncall: KEY SYNC on deck B against deck A for all 24 x 24 key pairs, key lock on (B at
 * tempo 0) and off (B at +6 %, about +1 semitone by the tempo; A at -3 %), on the tracks
 * loaded. Checks: a shift for every pair, within +-2; the light on afterwards; no shift of a
 * better kind (same / relative, then next number same letter, then other letter) or a smaller
 * one of the same kind left out. The keys and tempos are put back. */
static void key_sync_check_all(void) {
    Deck *A = &g_eng.deck[0], *B = &g_eng.deck[1];
    if (!A->track || !B->track) { od2_log("keysyncall: needs a track on both decks"); return; }
    int ka = atomic_load(&A->track->key_id), kb = atomic_load(&B->track->key_id);
    int lka = A->keylock, lkb = B->keylock; double ta = A->tempo, tb = B->tempo; int sa = A->key_shift, sb = B->key_shift;
    int bad = 0, hist[2][5] = { { 0 } }, cls_n[2][4] = { { 0 } };
    for (int lock = 1; lock >= 0; lock--) {
        engine_lock();
        A->keylock = B->keylock = lock; A->tempo = lock ? 0 : -0.03; B->tempo = lock ? 0 : 0.06; A->key_shift = 0;
        engine_unlock();
        for (int x = 1; x <= 24; x++) for (int y = 1; y <= 24; y++) {
            atomic_store(&B->track->key_id, x); atomic_store(&A->track->key_id, y);
            engine_lock(); B->key_shift = 0; engine_unlock();
            int s = deck_key_sync(B), on = deck_key_matched(B), ko = deck_key_effective(A);
            int tsemi = (int)lround(deck_key_semis(B) - B->key_shift), base = key_transpose(x, tsemi);
            int cls = s == -99 ? -1 : key_sync_class(key_transpose(base, s), ko);
            int tier = cls < 0 ? 9 : cls <= 1 ? 0 : cls - 1, ok = s != -99 && abs(s) <= 2 && on && cls >= 0;
            for (int t2 = -2; t2 <= 2 && ok; t2++) {      /* nothing better left out */
                int c2 = key_sync_class(key_transpose(base, t2), ko), tr2 = c2 < 0 ? 9 : c2 <= 1 ? 0 : c2 - 1;
                if (tr2 < tier || (tr2 == tier && abs(t2) < abs(s))) ok = 0;
            }
            if (!ok) { bad++; od2_log("keysyncall: FAIL lock %d B %s vs A %s (heard %s): shift %d class %d light %d", lock, key_text(x), key_text(y), key_text(ko), s, cls, on); }
            else { hist[lock][s + 2]++; cls_n[lock][cls]++; }
        }
    }
    engine_lock();
    A->keylock = lka; B->keylock = lkb; A->tempo = ta; B->tempo = tb; A->key_shift = sa; B->key_shift = sb;
    engine_unlock();
    atomic_store(&A->track->key_id, ka); atomic_store(&B->track->key_id, kb);
    for (int lock = 1; lock >= 0; lock--)
        od2_log("keysyncall: key lock %s: shifts -2 %d, -1 %d, 0 %d, +1 %d, +2 %d | same %d, relative %d, next same letter %d, next other letter %d",
                lock ? "on" : "off", hist[lock][0], hist[lock][1], hist[lock][2], hist[lock][3], hist[lock][4],
                cls_n[lock][0], cls_n[lock][1], cls_n[lock][2], cls_n[lock][3]);
    od2_log("keysyncall: %d of %d pairs failed", bad, 2 * 576);
}

static void key_test(const char *arg) {
    char list[1024], dump[1024] = "";
    str_copy(list, sizeof list, arg);
    char *bar = strchr(list, '|'); if (bar) { *bar = 0; str_copy(dump, sizeof dump, bar + 1); }
    FILE *lf = fopen(list, "r");
    if (!lf) { od2_log("keytest: no list %s", list); return; }
    FILE *df = dump[0] ? fopen(dump, "wb") : NULL;
    char line[1100]; int n = 0; double tk = 0, td = 0, taudio = 0;
    static int16_t buf[4096 * 2];
    while (fgets(line, sizeof line, lf)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        double t0 = now_seconds(), kt = 0; int64_t frames = 0;
        Decoder *dec = decoder_open(line, g_eng.rate);
        if (!dec) { od2_log("keytest: cannot open %s", line); continue; }
        KeyDet *kd = keydet_new(g_eng.rate);
        int k;
        while ((k = decoder_read(dec, buf, 4096)) > 0) {
            double k0 = now_seconds(); keydet_feed(kd, buf, k); kt += now_seconds() - k0;
            frames += k;
        }
        decoder_close(dec);
        double conf, k0 = now_seconds();
        int key = keydet_finish(kd, &conf);
        kt += now_seconds() - k0;
        double all = now_seconds() - t0;
        char kb[8]; key_text_in(key, KEYN_CAMELOT, kb, sizeof kb);
        od2_log("keytest: %2d %-3s conf %.3f  key %4.0f ms  decode %5.0f ms  %.0f s  %s", key, key ? kb : "-", conf, kt * 1000, (all - kt) * 1000,
                (double)frames / g_eng.rate, line);
        if (df) { int32_t l = (int32_t)strlen(line); fwrite(&l, 4, 1, df); fwrite(line, 1, l, df); keydet_dump(kd, df); }
        keydet_free(kd);
        n++; tk += kt; td += all - kt; taudio += (double)frames / g_eng.rate;
    }
    fclose(lf); if (df) fclose(df);
    if (n) od2_log("keytest: %d tracks, %.0f s of audio: key detection %.1f ms per track (%.2f ms per minute), decoding %.0f ms per track",
                   n, taudio, tk * 1000 / n, tk * 1000 / (taudio / 60), td * 1000 / n);
}

/* keys: both decks' keys as the UI sees them */
static void key_log(void) {
    static const char *SRC[] = { "none", "tag", "mixxx", "detected" };
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        int tk = deck_key(d), ek = deck_key_effective(d);
        int src = d->track ? atomic_load(&d->track->key_src) : 0;
        char a[8], b[8], m[8], o[8];
        key_text_in(tk, KEYN_CAMELOT, a, sizeof a); key_text_in(ek, KEYN_CAMELOT, b, sizeof b);
        key_text_in(ek, KEYN_MUSICAL, m, sizeof m); key_text_in(ek, KEYN_OPENKEY, o, sizeof o);
        od2_log("keys: deck %c track %s (%s, tag \"%s\") shift %+d keylock %d tempo %+.3f semis %+.2f -> effective %s / %s / %s  shown \"%s\"  matched %d",
                'A' + k, tk ? a : "-", SRC[src & 3], d->track ? d->track->key : "", d->key_shift, d->keylock, d->tempo, deck_key_semis(d),
                ek ? b : "-", ek ? m : "-", ek ? o : "-", key_text(ek), deck_key_matched(d));
    }
    od2_log("keys: toast \"%s\"", g_ui.toast);
}

/* keyparse: every notation of all 24 keys back to the number, and the notations shown */
static void key_parse_test(void) {
    static const char *FL[12] = { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
    static const char *SH[12] = { "B#", "C#", "D", "D#", "Fb", "E#", "F#", "G", "G#", "A", "A#", "Cb" };
    int bad = 0, tried = 0;
    for (int id = 1; id <= 24; id++) {
        int mi = id > 12, pc = (id - 1) % 12;
        char t[5][16], forms[16][32]; int nf = 0;
        for (int nt = 0; nt < NKEYNOTES; nt++) key_text_in(id, nt, t[nt], sizeof t[nt]);
        snprintf(forms[nf++], 32, "%s", t[KEYN_CAMELOT]);
        snprintf(forms[nf++], 32, "%s", t[KEYN_MUSICAL]);
        snprintf(forms[nf++], 32, "%s", t[KEYN_OPENKEY]);
        if (strlen(t[KEYN_CAMELOT]) == 2) snprintf(forms[nf++], 32, "0%s", t[KEYN_CAMELOT]);   /* "08A" */
        snprintf(forms[nf++], 32, "%s%s", FL[pc], mi ? "m" : "");
        snprintf(forms[nf++], 32, "%s%s", SH[pc], mi ? "m" : "");
        snprintf(forms[nf++], 32, "%s %s", FL[pc], mi ? "minor" : "major");
        snprintf(forms[nf++], 32, "%s%s", SH[pc], mi ? "min" : "maj");
        snprintf(forms[nf++], 32, "%c%s%s", FL[pc][0], FL[pc][1] == 'b' ? "\xE2\x99\xAD" : "", mi ? "m" : "");   /* the flat sign */
        for (int f = 0; f < nf; f++) {
            int got = key_parse(forms[f]); tried++;
            if (got != id) { bad++; od2_log("keyparse: \"%s\" -> %d, want %d", forms[f], got, id); }
        }
        od2_log("keyparse: %2d  %-4s %-4s %-4s  rank %2d", id, t[0], t[1], t[2], key_rank(id));
    }
    static const char *NOT[] = { "", "X", "Amaj7", "Am7", "13A", "0A", "8C", "H", "unknown", "1", "8", "10", "12", "C#x" };
    for (size_t i = 0; i < sizeof NOT / sizeof NOT[0]; i++) { tried++; if (key_parse(NOT[i])) { bad++; od2_log("keyparse: \"%s\" should be no key", NOT[i]); } }
    od2_log("keyparse: %d forms, %d wrong", tried, bad);
}

/* ---- deck window place and size (desktop) ---------------------------------------
 * Saved in settings.conf as win_x / win_y / win_w / win_h whenever the plain
 * window moves or resizes (never while fullscreen, maximized or minimized),
 * like the helper window's. At start the saved rect goes through
 * window_clamp() (helper.c) onto a display that still exists; when none holds
 * it (a monitor was removed) the window is centred on the first display at its
 * saved size, trimmed to fit. The layout still comes from the default size, so
 * the decks look exactly as they did when the window was last resized. */
static int g_win_changed;
static int win_restore(const SDL_Rect *u, int n, int *x, int *y, int *w, int *h) {   /* 0 none saved, 1 restored, 2 centred */
    if (g_set.win_w <= 0 || g_set.win_h <= 0) return 0;
    *x = g_set.win_x; *y = g_set.win_y; *w = g_set.win_w; *h = g_set.win_h;
    if (*w < 360) *w = 360; if (*h < 300) *h = 300;
    if (window_clamp(u, n, 32, x, y, w, h)) return 1;
    SDL_Rect d = n > 0 && u[0].w > 0 && u[0].h > 0 ? u[0] : (SDL_Rect){ 0, 0, 1920, 1080 };
    if (*w > d.w) *w = d.w; if (*h > d.h - 32) *h = d.h - 32;
    *x = d.x + (d.w - *w) / 2; *y = d.y + 32 + (d.h - 32 - *h) / 2;
    return 2;
}
static int win_restore_now(int *x, int *y, int *w, int *h) {
    SDL_Rect u[16]; int n = SDL_GetNumVideoDisplays();
    if (n > 16) n = 16; if (n < 0) n = 0;
    for (int d = 0; d < n; d++) if (SDL_GetDisplayUsableBounds(d, &u[d]) != 0) u[d].w = u[d].h = 0;
    return win_restore(u, n, x, y, w, h);
}
static void win_store(SDL_Window *win) {
    if (!win || (SDL_GetWindowFlags(win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED))) return;
    int x, y, w, h;
    SDL_GetWindowPosition(win, &x, &y); SDL_GetWindowSize(win, &w, &h);
    if (w <= 0 || h <= 0) return;
    if (x != g_set.win_x || y != g_set.win_y || w != g_set.win_w || h != g_set.win_h) {
        g_set.win_x = x; g_set.win_y = y; g_set.win_w = w; g_set.win_h = h; g_win_changed = 1;
    }
}
/* winclamp: the restore rule on made-up displays (test mode has no deck window) */
static void win_clamp_test(void) {
    static const struct { const char *what; int nd; SDL_Rect d[2]; int x, y, w, h; } T[] = {
        { "on the only display",      1, { { 0, 0, 1920, 1040 } },                      100, 100, 800, 800 },
        { "bigger than the display",  1, { { 0, 0, 1280, 680 } },                       100, 100, 1600, 900 },
        { "title bar above the top",  1, { { 0, 0, 1920, 1040 } },                      300, -50, 800, 600 },
        { "on the second monitor",    2, { { 0, 0, 1920, 1040 }, { 1920, 0, 1280, 984 } }, 2100, 80, 720, 720 },
        { "second monitor removed",   1, { { 0, 0, 1920, 1040 } },                      2100, 80, 720, 720 },
        { "far off, too big",         1, { { 0, 0, 1366, 728 } },                       -5000, 3000, 2000, 1200 },
        { "monitor left of primary",  2, { { 0, 0, 1920, 1040 }, { -1280, 0, 1280, 984 } }, -1000, 200, 720, 720 },
    };
    int sx = g_set.win_x, sy = g_set.win_y, sw = g_set.win_w, sh = g_set.win_h;
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        g_set.win_x = T[i].x; g_set.win_y = T[i].y; g_set.win_w = T[i].w; g_set.win_h = T[i].h;
        int x = 0, y = 0, w = 0, h = 0, r = win_restore(T[i].d, T[i].nd, &x, &y, &w, &h);
        od2_log("winclamp: %-24s saved %d,%d %dx%d -> %s %d,%d %dx%d", T[i].what, T[i].x, T[i].y, T[i].w, T[i].h,
                r == 1 ? "kept   " : r == 2 ? "centred" : "none   ", x, y, w, h);
    }
    g_set.win_x = 0; g_set.win_w = 0;
    { int x, y, w, h; od2_log("winclamp: nothing saved -> %s", win_restore(T[0].d, 1, &x, &y, &w, &h) ? "?" : "default size, centred (as before)"); }
    g_set.win_x = sx; g_set.win_y = sy; g_set.win_w = sw; g_set.win_h = sh;
}

static SDL_Keycode test_sym(SDL_Scancode sc);
static void run_cmd(const char *c) {
    Deck *d = NULL;
    if (c[0] == 'A' && c[1] == '.') { d = &g_eng.deck[0]; c += 2; }
    else if (c[0] == 'B' && c[1] == '.') { d = &g_eng.deck[1]; c += 2; }
    const char *eq = strchr(c, '='); double v = eq ? atof(eq + 1) : 0;
    #define IS(s) (!strncmp(c, s, strlen(s)) && (c[strlen(s)] == 0 || c[strlen(s)] == '='))
    if (d) {
        if (IS("play")) deck_play(d);
        else if (IS("brake")) deck_brake(d);
        else if (IS("spin")) atomic_fetch_add(&d->spin_req, 1);   /* backspin, as the stick gesture */
        else if (IS("cue")) deck_cue_down(d);
        else if (IS("cueup")) deck_cue_up(d);
        else if (IS("sync")) deck_sync_toggle(d);
        else if (IS("loop")) deck_loop_toggle(d);
        else if (IS("keylock")) deck_keylock_toggle(d);
        else if (IS("keyup")) deck_key_shift(d, +1);
        else if (IS("keydown")) deck_key_shift(d, -1);
        else if (IS("keyreset")) deck_key_reset(d);
        else if (IS("keysync")) deck_key_sync(d);
        else if (IS("tap")) deck_tap_bpm(d->id);
        else if (IS("keyshift")) deck_key_shift(d, (int)v - d->key_shift);
        else if (IS("tempo")) deck_tempo_nudge(d, v - d->tempo);
        else if (IS("rawtempo")) { engine_lock(); d->sync = 0; d->pll = 1; d->tempo = v; engine_unlock(); }   /* as SYNC let go past the range */
        else if (IS("jog")) d->jog = (float)v;
        else if (IS("filter")) { d->filter = (float)v; d->fx_amt[0] = v > 0 ? (float)v : 0; d->fx_amt[1] = v < 0 ? (float)-v : 0; }
        else if (IS("vol")) d->volume = (float)v;
        else if (IS("trim")) d->trim = (float)v;           /* knob 0..1, 0.5 = 0 dB, 0.375 = -6 dB */
        else if (IS("seek")) deck_seek_seconds(d, v);
        else if (IS("jump")) deck_beat_jump(d, (int)v);
        else if (IS("loopx")) deck_loop_scale(d, (float)v);
        else if (IS("eqhi")) d->eq[0] = (float)v;
        else if (IS("eqmid")) d->eq[1] = (float)v;
        else if (IS("eqlow")) d->eq[2] = (float)v;
        else if (IS("killhi")) d->eq_kill[0] = (int)v;
        else if (IS("killmid")) d->eq_kill[1] = (int)v;
        else if (IS("killlow")) d->eq_kill[2] = (int)v;
    } else if (IS("xfade")) g_eng.xfade = (float)v;
    else if (IS("browser")) g_ui.browser = (int)v;
    else if (IS("select")) g_ui.select_held = (int)v;
    else if (IS("zoom")) g_ui.zoom = (float)v;
    else if (IS("sel")) g_ui.sel = (int)v;
    else if (IS("settings")) { if (!v && g_ui.settings) settings_close(); else g_ui.settings = (int)v; }
    else if (IS("waitlib")) library_wait(30000);
    else if (IS("keys")) key_log();
    else if (IS("keyparse")) key_parse_test();
    else if (IS("keylib")) {                          /* the song list's keys and where they came from */
        static const char *SRC[] = { "none", "tag", "mixxx", "detected" };
        library_poll();
        for (int i = 0; i < g_lib.n; i++) {
            const LibEntry *e = &g_lib.e[i];
            if (e->kind != LIB_TRACK) continue;
            char kb[8]; key_text_in(e->key_id, KEYN_CAMELOT, kb, sizeof kb);
            od2_log("keylib: %-4s %-8s tag \"%s\" shown \"%s\"  %s", e->key_id ? kb : "-", SRC[e->key_src & 3], e->key, e->key_id ? key_text(e->key_id) : e->key, e->rel);
        }
    }
    else if (IS("keytest")) key_test(eq ? eq + 1 : "");
    else if (IS("keynote")) g_set.key_notation = (int)v >= 0 && (int)v < NKEYNOTES ? (int)v : 0;
    else if (IS("libwait")) { double t0 = now_seconds(); library_wait((int)v); od2_log("libwait: %.0f ms real time, worker %s", (now_seconds() - t0) * 1000, atomic_load(&g_lib.done) ? "done" : "busy"); }   /* up to N ms of real time for the worker */
    else if (IS("bpmrange")) { g_set.bpm_range = (int)v; atomic_store(&g_bpm_lo, v > 0 ? 50 + 10 * (int)v : 0); g_ui.reanalyse = 1; }
    else if (IS("setsel")) g_ui.set_sel = (int)v;
    else if (IS("xcurve")) { g_set.xcurve = (int)v; g_eng.xcurve = (int)v; }
    else if (IS("pq")) { g_set.play_quant = (int)v; g_eng.play_quant = (int)v; }
    else if (IS("outmode")) { g_set.out_mode = (int)v; audio_apply_routing(); }
    else if (IS("pflA")) g_eng.pfl[0] = (int)v;
    else if (IS("pflB")) g_eng.pfl[1] = (int)v;
    else if (IS("kbhints")) g_ui.kb_hints = (int)v;
    else if (IS("stickAx") || IS("stickAy") || IS("stickBx") || IS("stickBy")) {
        g_fake_on = 1; g_fake_axis[(c[5] == 'B') * 2 + (c[6] == 'y')] = (float)v;
    }
    else if (IS("map")) {                              /* map=LAYER*100+BUTTON*... test helper: see docs */
        int layer = (int)v / 10000, b = ((int)v / 100) % 100, a = (int)v % 100;
        if (layer >= 0 && layer < 2 && b >= 0 && b < B_COUNT && a >= 0 && a < NACT) g_pad_map[layer][b] = a;
    }
    else if (IS("hpauto")) { g_set.hp_auto = (int)v; g_eng.hp_auto = (int)v; }
    else if (IS("cuemix")) { g_set.cue_mix = (int)v; g_eng.cue_mix = v / 100.f; }
    else if (IS("cuelvl")) { g_set.cue_level = (int)v; g_eng.cue_level = v / 100.f; }
    else if (IS("mono")) { g_set.master_mono = (int)v; g_eng.master_mono = (int)v; }
    else if (IS("subsel")) g_ui.sub_sel = (int)v;
    else if (IS("maplist")) {                         /* the mapping menu as shown: row, action, label */
        int n = mapping_menu_rows();
        for (int r = 1; r < n; r++) { int a = mapping_menu_act(r); od2_log("maplist: %3d %-16s %s", r, mapping_action_key(a), action_name(a)); }
        int h = 0; for (int a = 1; a < NACT; a++) h += action_hidden(a);
        od2_log("maplist: %d rows shown (+ restore defaults), %d of %d actions hidden", n - 1, h, NACT - 1);
    }
    else if (IS("mapstep")) { map_sel_step((int)v); od2_log("mapstep: %+d -> %s (row %d)", (int)v, mapping_action_key(g_ui.sub_sel), mapping_menu_row(g_ui.sub_sel)); }
    else if (!strncmp(c, "act=", 4)) {               /* act=SMP_1, act=SMP_GAIN=64: any mapping.conf action */
        char k[32]; int val = -1; snprintf(k, sizeof k, "%s", c + 4);
        char *e2 = strchr(k, '='); if (e2) { *e2 = 0; val = atoi(e2 + 1); }
        if (!mapping_run_action(k, val)) od2_log("test: unknown action %s", k);
    }
    else if (IS("smp")) od2_log("smp: bank %d, %d slots loaded, %d voices started, gain %.2f",
                                g_smp_bank + 1, atomic_load(&g_smp_loaded), sampler_voices_started(), g_smp_gain);
    else if (IS("cues")) for (int k = 0; k < 2; k++) {   /* log both decks' cue points */
        const Deck *dd = &g_eng.deck[k]; char cb[200] = ""; if (!dd->track) continue;
        for (int i = 0; i < 8; i++) if (dd->track->hotcue[i] >= 0) snprintf(cb + strlen(cb), sizeof cb - strlen(cb), " %d:%.3f", i + 1, dd->track->hotcue[i]);
        od2_log("cues: %c pos %.3f play %d cue %.3f hot%s", 'A' + k, deck_seconds(dd), dd->playing, dd->cue / dd->track->rate, cb[0] ? cb : " none");
    }
    else if (IS("grid")) for (int k = 0; k < 2; k++) {   /* log both decks' beat grids and .grid files */
        const Deck *dd = &g_eng.deck[k]; double b, o; if (!dd->track) continue;
        int f = grid_override_load(g_cache, dd->track->path, &b, &o);
        od2_log("grid: %c pos %.4f bpm %.4f first_beat %.4f | file %s%.4f", 'A' + k, deck_seconds(dd), dd->track->bpm, dd->track->first_beat, f ? "" : "none ", f ? o : 0.0);
    }
    else if (IS("deckpos")) for (int k = 0; k < 2; k++) {   /* position in frames, beat length, sync / tempo / key shift (beat jump, RESET SYNC) */
        const Deck *dd = &g_eng.deck[k]; if (!dd->track) continue;
        od2_log("deckpos: %c pos %.3f frames  beat %.3f frames  bpm %.4f (track %.4f)  sync %d tempo %+.5f shift %+d  key %s",
                'A' + k, dd->pos, dd->track->bpm > 0 ? 60.0 / dd->track->bpm * dd->track->rate : 0.0, deck_bpm(dd), dd->track->bpm,
                dd->sync, dd->tempo, dd->key_shift, deck_key_effective(dd) ? key_text(deck_key_effective(dd)) : "-");
    }
    else if (IS("load")) {                            /* A.load is not a deck command: load=K reloads deck K's track (0 A, 1 B) */
        int k = (int)v & 1; Deck *dd = &g_eng.deck[k];
        if (dd->track) {
            char lp[1024]; snprintf(lp, sizeof lp, "%s", dd->track->path);
            deck_load(dd, track_load(lp, g_eng.rate, g_cache)); g_pending_cue[k] = 1;
            for (int i = 0; i < 500 && atomic_load(&dd->track->decode_state) == 0; i++) SDL_Delay(10);
            apply_pending_cues();
        }
    }
    else if (!strncmp(c, "learn=", 6)) { if (!strcmp(c + 6, "off")) mapping_midi_learn(-1); else if (!mapping_learn_key(c + 6)) od2_log("test: unknown action %s", c + 6); }   /* learn=off stops */
    else if (IS("mapsave")) mapping_save();
    else if (IS("ratings")) od2_log("ratings: %d loaded, %d matched library tracks (on request)", ratings_count(), ratings_matched());
    else if (IS("mylist")) {                           /* own ratings of the library's tracks (mylist=N: the first N rated) */
        int shown = 0, rated = 0;
        for (int i = 0; i < g_lib.n; i++) {
            const LibEntry *e = &g_lib.e[i]; int s;
            if (e->kind != LIB_TRACK || !(s = myrate_get(e->artist, e->title))) continue;
            rated++;
            if (shown++ < (v > 0 ? (int)v : 20)) od2_log("mylist: %s - %s: %d", e->artist, e->title, s);
        }
        od2_log("mylist: %d own ratings, %d library tracks rated%s", myrate_count(), rated, myrate_writable() ? "" : " (read-only this run)");
    }
    else if (IS("handles")) od2_log("handles: %ld", plat_handle_count());   /* Windows: open handles (leak checks) */
    else if (IS("realwait")) SDL_Delay((Uint32)(v > 0 && v < 60000 ? v : 0));   /* real time passes (another program changes a file) */
    else if (IS("rlist")) {                            /* log the stars of the first library tracks: rlist=N */
        int shown = 0;
        for (int i = 0; i < g_lib.n && shown < (v > 0 ? (int)v : 20); i++) {
            const LibEntry *e = &g_lib.e[i]; Rating rt;
            if (e->kind != LIB_TRACK) continue;
            shown++;
            if (ratings_find(e->artist, e->title, &rt))
                od2_log("rlist: %s - %s: avg %.2f votes %d stars %.1f%s", e->artist, e->title, rt.avg, rt.votes, rt.halves / 2.0, rt.certified ? " certified" : "");
            else od2_log("rlist: %s - %s: no rating", e->artist, e->title);
        }
    }
    else if (IS("ratingscheck") && eq) {               /* ratingscheck=TSV: songs.tsv-style names (path, artist, title) that would show stars */
        FILE *f = fopen(eq + 1, "rb"); char ln[4096]; int n = 0, hit = 0, rated = 0, shown = 0;
        if (!f) od2_log("ratingscheck: cannot open %s", eq + 1);
        else {
            while (fgets(ln, sizeof ln, f)) {
                ln[strcspn(ln, "\r\n")] = 0;
                if (!ln[0] || ln[0] == '#') continue;
                char *a = strchr(ln, '\t'), *t = a ? strchr(a + 1, '\t') : NULL;
                if (!t) continue;
                *a++ = 0; *t++ = 0; n++;
                Rating rt;
                if (ratings_find(a, t, &rt)) { hit++; if (rt.halves > 0) rated++; if (shown++ < 8) od2_log("ratingscheck: %s - %s: %.1f stars (%d votes)", a, t, rt.halves / 2.0, rt.votes); }
            }
            fclose(f);
            od2_log("ratingscheck: %d of %d songs match a rating, %d with stars", hit, n, rated);
        }
    }
    else if (IS("wslog")) for (int k = 0; k < 2; k++) {   /* key lock (WSOLA): reported pos vs what is heard */
        const Deck *dd = &g_eng.deck[k]; if (!dd->track) continue;
        od2_log("wslog: %c ws %d  pos %.1f  heard %.1f (%+.2f ms)  smoothed offset %+.2f ms", 'A' + k, dd->ws_active, dd->pos, dd->ws_heard,
                dd->ws_active ? (dd->ws_heard - dd->pos) / dd->track->rate * 1000 : 0.0, dd->ws.off_s / dd->track->rate * 1000);
        if (dd->kr) od2_log("wslog: %c shifter state %d  pitch %.5f  warm-ups %u  blocks %u  complaints %ld", 'A' + k, dd->kr->state, dd->kr->p,
                dd->kr->n_warm, dd->kr->n_blocks, (long)rbs_complaints(dd->kr->sh));
    }
    else if (IS("np")) {                              /* log the current nowplaying.json */
        char p[1100], l[4096] = ""; snprintf(p, sizeof p, "%s/nowplaying.json", g_data);
        FILE *f = fopen(p, "r"); if (f) { if (!fgets(l, sizeof l, f)) l[0] = 0; fclose(f); }
        l[strcspn(l, "\r\n")] = 0; od2_log("np: %s", l);
    }
    else if (!strncmp(c, "midi=", 5)) {               /* midi=90 24 64: raw bytes in hex */
        uint8_t mb[64]; int mn = 0; const char *p = c + 5;
        while (*p && mn < 64) { char *e2; long x = strtol(p, &e2, 16); if (e2 == p) break; mb[mn++] = (uint8_t)x; p = e2; while (*p == ' ' || *p == '_') p++; }
        mapping_midi_inject(mb, mn);
    }
    else if (IS("vols")) od2_log("vols: A %.3f B %.3f xfade %.3f midi_fx %.2f %.2f", g_eng.deck[0].volume, g_eng.deck[1].volume, g_eng.xfade, g_midi_fx[0], g_midi_fx[1]);
    else if (IS("fxstate")) od2_log("fxstate: A up %.2f dn %.2f lock %d/%d | B up %.2f dn %.2f lock %d/%d",
        g_eng.deck[0].fx_amt[0], g_eng.deck[0].fx_amt[1], g_ui.fx_lock[0][0], g_ui.fx_lock[0][1],
        g_eng.deck[1].fx_amt[0], g_eng.deck[1].fx_amt[1], g_ui.fx_lock[1][0], g_ui.fx_lock[1][1]);
    else if (IS("state")) od2_log("state: A play %d keylock %d hpf %d sync %d loop %d | B play %d keylock %d sync %d | xfade %.2f zoom %g quant %d | browser %d",
                                  g_eng.deck[0].playing, g_eng.deck[0].keylock, g_eng.deck[0].hpf_lock, g_eng.deck[0].sync, g_eng.deck[0].loop_on,
                                  g_eng.deck[1].playing, g_eng.deck[1].keylock, g_eng.deck[1].sync, g_eng.xfade, g_ui.zoom, g_eng.quantize, g_ui.browser);
    else if (IS("range")) { g_set.range_pct = (int)v; for (int k = 0; k < 2; k++) g_eng.deck[k].range = v / 100.0; }
    else if (IS("skin")) { g_set.skin = (int)v; ui_apply_skin((int)v); }
    else if (IS("fxAu")) g_eng.fx_type[0][0] = g_set.fx[0][0] = (int)v;
    else if (IS("fxAd")) g_eng.fx_type[0][1] = g_set.fx[0][1] = (int)v;
    else if (IS("fxBu")) g_eng.fx_type[1][0] = g_set.fx[1][0] = (int)v;
    else if (IS("fxBd")) g_eng.fx_type[1][1] = g_set.fx[1][1] = (int)v;
    else if (IS("hpfA")) deck_hpf_toggle(&g_eng.deck[0]);
    else if (IS("hpfB")) deck_hpf_toggle(&g_eng.deck[1]);
    else if (IS("edtap")) deck_tap_bpm(2);             /* TAP BPM in the grid editor */
    else if (IS("edplay")) editor_toggle_play();
    else if (IS("tapwait")) {                         /* real time until the TAP BPM searches are done and applied */
        double t0 = now_seconds();
        for (;;) { tap_poll(); int busy = 0; for (int k = 0; k < 3; k++) if (deck_tap_status(k, g_test_now, NULL) < 0) busy = 1;
                   if (!busy || now_seconds() - t0 > 30) break; SDL_Delay(5); }
        od2_log("tapwait: %.2f s", now_seconds() - t0);
    }
    else if (IS("gridlog")) for (int k = 0; k < 2; k++) {   /* grid, tempo and speed of both decks */
        const Deck *dd = &g_eng.deck[k];
        od2_log("gridlog: %c %.4f BPM first beat %.4f s | tempo %+.4f%% speed %.5f pll %.5f sync %d playing %d loop %d | pos %.3f s",
                'A' + k, dd->track ? dd->track->bpm : 0, dd->track ? dd->track->first_beat : 0, dd->tempo * 100, dd->cur_speed, dd->pll,
                dd->sync, dd->playing, dd->loop_on, dd->track ? dd->pos / dd->track->rate : 0);
    }
    else if (IS("keysyncall")) key_sync_check_all();  /* KEY SYNC on every key pair, key lock on and off */
    else if (IS("bench")) {
#ifdef OD2_WRAP
        { extern void wrap_report(int); wrap_report(1); }
#endif
        /* draw N frames as fast as possible; report ms per frame */
        int nf = (int)v; double t0 = now_seconds();
        static float bb[1470 * 2];
        for (int i = 0; i < nf; i++) { engine_render(bb, 1470); ui_draw(g_shot_r); SDL_RenderPresent(g_shot_r); }
        od2_log("bench: %d frames, %.3f ms/frame", nf, (now_seconds() - t0) * 1000 / nf);
#ifdef OD2_WRAP
        { extern void wrap_report(int); wrap_report(nf); }
#endif
    }
    else if (IS("shot")) screenshot(eq + 1);
    /* helper window: helper=0/1, hview=0/1, hsearch=TEXT, hsize=WxH, hshot=FILE.bmp, hlog,
     * hkey=NAME or hkey=shift+NAME (an SDL key name, sent to the helper), htext=TEXT, hclick=XxY, hdbl=XxY, hwheel=N or N@XxY */
    else if (IS("helper")) { if (v && !helper_exists()) helper_open(NULL); helper_show((int)v); }
    else if (IS("hview")) helper_set_view((int)v);
    else if (IS("limiter")) { if (g_set.limiter != !!(int)v) settings_change(SET_LIMITER, 1); }   /* as the Settings row */
    else if (IS("musicdir")) { char m[1100]; plat_music_dir(m, sizeof m); struct stat st; od2_log("test: music folder (desktop default) %s, %s", m, stat(m, &st) == 0 ? "exists" : "missing"); }
    else if (IS("hotkeys")) { if (g_set.kb_hotkeys != !!(int)v) settings_change(SET_KBHOT, 1); }   /* as the Settings row */
    else if (IS("padsim")) g_pad_sim = (int)v;        /* padsim=1: as if a gamepad is connected, 0: none, -1: the real state */
    else if (IS("mousedecks")) { if (g_set.mouse_decks != !!(int)v) settings_change(SET_MOUSE, 1); }   /* as the Settings row */
    else if (IS("mclick") || IS("mdbl") || IS("mrclick") || IS("mdown") || IS("mrdown")) {
        /* a click in the deck window (layout pixels); mdbl: the second click of a double;
         * mdown / mrdown: pressed and held (mmove=XxY drags, mup lets go) */
        int x, y, bt = IS("mrclick") || IS("mrdown") ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
        if (eq && sscanf(eq + 1, "%dx%d", &x, &y) == 2) {
            test_layout(); mouse_press(x, y, bt, IS("mdbl") ? 2 : 1);
            if (g_md.on) g_md.test = 1;              /* (the real mouse's buttons are not this one's) */
            if (!IS("mdown") && !IS("mrdown")) mouse_release(bt);
        }
    }
    else if (IS("mmove")) { int x, y; if (eq && sscanf(eq + 1, "%dx%d", &x, &y) == 2) { test_layout(); mouse_motion(x, y); } }
    else if (IS("mup")) mouse_release(g_md.button);
    else if (IS("hgdeck")) g_test_drop_y = eq && strcmp(eq + 1, "none") ? (int)v : -9999;   /* the drag is over the deck window at layout y */
    else if (IS("mleave")) mouse_end("the mouse left the deck window");
    else if (IS("mfocuslost")) { keys_release_all("deck window lost focus"); mouse_end("deck window lost focus"); }
    else if (IS("mstate")) {                         /* what the mouse holds, and the mixer */
        const Deck *A = &g_eng.deck[0], *B = &g_eng.deck[1];
        od2_log("mstate: on %d kind %d act %s touch %d held %x/%x | A play %d cue %d sync %d pfl %d loop %d/%g vol %.3f trim %.3f eq %.2f %.2f %.2f pos %.2f hot %.2f %.2f | B play %d sync %d vol %.3f trim %.3f pos %.2f | xf %.3f q %d lift %d",
                g_md.on, g_md.kind, g_md.act ? mapping_action_key(g_md.act) : "-", g_md.touch, g_ui.mouse_held[0], g_ui.mouse_held[1],
                A->playing, A->cue_preview != 0, A->sync, g_eng.pfl[0], A->loop_on, A->loop_beats, A->volume, A->trim, A->eq[0], A->eq[1], A->eq[2],
                deck_seconds(A), A->track ? A->track->hotcue[0] : -9, A->track ? A->track->hotcue[1] : -9,
                B->playing, B->sync, B->volume, B->trim, deck_seconds(B), g_eng.xfade, g_eng.quantize, g_mlift.k);
    }
    else if (IS("mwheel")) { test_layout(); mouse_wheel((int)v); }
    else if (IS("mfocus")) g_deck_focus_at = now_seconds();   /* the window just came to the front */
    else if (IS("keyengine")) { if (g_set.key_classic != ((int)v == 1)) settings_change(SET_KEYENG, 1); }   /* 0 Rubber Band, 1 CLASSIC, as the Settings row */
    else if (IS("limlog")) {
        float over, g; int dl = engine_limiter_info(1, &over, &g);
        od2_log("limlog: headphone cue: delay %d frames, gain %.2f dB, safety clamp caught %.9f", dl, g > 0 ? 20 * log10f(g) : 0, over);
        dl = engine_limiter_info(0, &over, &g);
        od2_log("limlog: t %.4f limiter %d, delay %d frames, reduction %.2f dB, safety clamp caught %.9f", g_test_now, g_set.limiter, dl, g_ui.lim_db, over);
    }
    else if (IS("brakems")) { int ms = v < 0 ? 0 : v > 5000 ? 5000 : (int)v; g_set.brake_ms = ms; g_eng.brake_ms = ms; }
    else if (IS("spdlog")) g_spdlog = (int)v;
    else if (IS("joglog")) g_joglog = (int)v;
    else if (IS("jogpos")) for (int k = 0; k < 2; k++) {   /* platter state: follow / coast / speed (jog tests) */
        const Deck *dd = &g_eng.deck[k]; if (!dd->track) continue;
        od2_log("jogpos: %c pos %.3f frames  playing %d touch %d follow %d coast %d jspeed %.4f speed %.4f target %.3f",
                'A' + k, dd->pos, dd->playing, dd->mj_touch, dd->mj_follow, dd->mj_coast, dd->mj_speed, dd->cur_speed, dd->mj_target);
    }
    else if (IS("focus")) helper_focus_switch();
    else if (IS("findkey")) helper_focus_search();
    else if (IS("hsearch")) helper_search(eq ? eq + 1 : "");
    /* controller lights: ledfake=NAME (a fake output that logs every message; "FLX4" in
     * the name turns on the FLX4 extras), leds=0/1 (the setting), ledstats, ledquit (as at quit) */
    else if (IS("ledfake")) midiout_fake(eq ? eq + 1 : "fake", g_test_now);
    /* stream feeds: feedfake=1 (fake ports that log "feedout:"), feedmiss=PORT (that fake port is
     * missing; feedmiss=none), feeds=0/1 (the setting), feedstats; toast (logs the toast text) */
    else if (IS("feedfake")) feeds_fake((int)v, g_test_now);
    else if (IS("feedmiss")) feeds_fake_missing(eq ? eq + 1 : "");
    else if (IS("feeds")) { g_set.feeds = v != 0; feeds_enable(g_set.feeds, g_test_now); }
    else if (IS("feedstats")) feeds_stats();
    else if (IS("toast")) od2_log("test: toast \"%s\"", g_ui.toast);
    else if (IS("leds")) { g_set.midi_leds = v != 0; midiout_enable(g_set.midi_leds); }
    else if (IS("ledstats")) midiout_stats();
    else if (IS("ledquit")) midiout_disconnect(1);
    else if (IS("ledfail")) midiout_fail_test((int)v);   /* the next N fake sends fail */
    else if (IS("portcheck")) {                       /* the MIDI port filter and input pick, unset / named OD2_MIDI_DEV */
        /* slots 1-3: the user's own loopMIDI ports (any name; portcheck=N1;N2;N3 renames them, to try midi_ignore) */
        static char own[3][64] = { "Lights Bridge", "Drum Pads", "Cockpit" };
        if (eq && eq[1]) {
            const char *p = eq + 1;
            for (int k = 0; k < 3 && *p; k++) { size_t n = strcspn(p, ";"); snprintf(own[k], sizeof own[k], "%.*s", (int)n, p); p += n; if (*p) p++; }
        }
        /* the four configured feed ports (feed_port_* settings), and one more that only contains the BPM
         * port's name in another case; "MixxxIn": Mixxx's own ports always count as virtual */
        char lc[PLAT_FEED_NAME_MAX + 8];
        snprintf(lc, sizeof lc, "%s 2", plat_midi_feed_name(0));
        for (char *c = lc; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32; else if (*c >= 'a' && *c <= 'z') *c -= 32;
        const char *NM[] = { plat_midi_feed_name(0), own[0], own[1], own[2], "loopMIDI Port", plat_midi_feed_name(2), plat_midi_feed_name(1),
                             plat_midi_feed_name(3), "DDJ-FLX4", "GS Wavetable", "", "Virtual MIDI", "VirMIDI 1-0", "MixxxIn", lc };
        const char *FL[] = { NULL, plat_midi_feed_name(2), "DDJ-FLX4", own[0], plat_midi_feed_name(0) };
        int nn = (int)(sizeof NM / sizeof NM[0]);
        for (int f = 0; f < 5; f++)
            for (int i = 0; i < nn; i++)
                od2_log("portcheck: OD2_MIDI_DEV %-10s  %-15s  input %s  output %s", FL[f] ? FL[f] : "(unset)", NM[i][0] ? NM[i] : "(empty)",
                        plat_midi_port_ok(NM[i], 0, FL[f]) ? "ok  " : "skip", plat_midi_port_ok(NM[i], 1, FL[f]) ? "OPEN" : "skip");
        /* the input pick: FLX4 free, FLX4 busy (Mixxx holds it), FLX4 not plugged in */
        struct { const char *what, *filter; int busy_idx, n; } SC[] = {
            { "unset, FLX4 free", NULL, -1, nn }, { "unset, FLX4 busy", NULL, 8, nn }, { "unset, no FLX4", NULL, -1, 8 },
            { "HUD feed, FLX4 free", plat_midi_feed_name(2), -1, nn }, { "BPM feed, FLX4 free", plat_midi_feed_name(0), -1, nn }, { "DDJ-FLX4, FLX4 busy", "DDJ-FLX4", 8, nn },
        };
        for (size_t k = 0; k < sizeof SC / sizeof SC[0]; k++) {
            int busy, got = plat_midi_pick_input(NM, SC[k].n, SC[k].filter, pc_try, &SC[k].busy_idx, &busy);
            od2_log("portcheck: pick (%s): input %s%s%s, output %s", SC[k].what, got >= 0 ? NM[got] : "none",
                    busy >= 0 ? ", busy: " : "", busy >= 0 ? NM[busy] : "",
                    got >= 0 && plat_midi_port_ok(NM[got], 1, SC[k].filter) ? "opened" : "not opened");
        }
        /* the feed output pick per slot: over all the names, then without the slot's own exact name
         * (the substring pass: never a controller, never another slot's exact name) */
        for (int s = 0; s < PLAT_FEEDS; s++) {
            const char *rest[sizeof NM / sizeof NM[0]]; int nr = 0;
            for (int i = 0; i < nn; i++) if (strcmp(NM[i], plat_midi_feed_name(s))) rest[nr++] = NM[i];
            int a = plat_midi_feed_pick(s, NM, nn, NULL, NULL), b = plat_midi_feed_pick(s, rest, nr, NULL, NULL);
            od2_log("portcheck: feed %d \"%s\": opens %s; without its exact name: %s", s, plat_midi_feed_name(s),
                    a >= 0 ? NM[a] : "none", b >= 0 ? rest[b] : "none");
        }
    }
    /* crates: crate=NAME (create), crename=OLD|NEW, cdel=NAME, cadd=NAME|PATH|PATH.., csel=NAME / csel=folders,
     * csort=artist|title|bpm|key|length|none (a trailing - sorts descending), cdrop=XxY|PATH|PATH.. (Explorer drop
     * on the helper at XxY), clog, ccat=NAME (the .m3u8 as it is on disk), cfname=NAME (its safe file name),
     * setsave (settings.conf now) */
    else if (IS("crate")) { char m[160]; int i = crate_create(eq ? eq + 1 : "", m, sizeof m); od2_log("crates: create \"%s\" -> %d %s", eq ? eq + 1 : "", i, m); }
    else if (IS("crename") || IS("cdel") || IS("cadd") || IS("csel") || IS("ccat") || IS("cfname")) {
        char a[4096]; str_copy(a, sizeof a, eq ? eq + 1 : "");
        char *parts[64]; int np = 0;
        for (char *p = a; np < 64; ) { parts[np++] = p; char *bar = strchr(p, '|'); if (!bar) break; *bar = 0; p = bar + 1; }
        int ci2 = crate_find(parts[0]);
        if (IS("csel")) {                             /* logs how long the UI thread spent */
            double t0 = now_seconds();
            if (!strcmp(parts[0], "folders")) source_folders(); else if (ci2 >= 0) source_crate(ci2); else od2_log("test: no crate %s", parts[0]);
            od2_log("csel: %s opened in %.1f ms on the UI thread", parts[0], (now_seconds() - t0) * 1000);
        }
        else if (IS("cfname")) { char fn[1100]; crate_file_name(parts[0], fn, sizeof fn); od2_log("crates: file name for \"%s\": %s", parts[0], fn); }
        else if (ci2 < 0) od2_log("test: no crate %s", parts[0]);
        else if (IS("crename") && np > 1) {
            char m[160]; int open = g_lib.src == LIBSRC_LIST && !strcmp(g_lib.src_name, crate_name(ci2));
            int ni = crate_rename(ci2, parts[1], m, sizeof m);
            od2_log("crates: rename -> %d %s", ni, m);
            if (ni >= 0 && open) { str_copy(g_lib.src_name, sizeof g_lib.src_name, crate_name(ni)); char s[CRATE_NAME_MAX + 16]; snprintf(s, sizeof s, "crate:%s", crate_name(ni)); set_source_setting(s); }
        }
        else if (IS("cdel")) { int open = g_lib.src == LIBSRC_LIST && !strcmp(g_lib.src_name, crate_name(ci2)); crate_delete(ci2); if (open) source_folders(); }
        else if (IS("cadd")) {
            CrateItem it[64]; int k = 0; static char ta[64][256], tt[64][256], tk[16];
            for (int j = 1; j < np; j++) {                /* artist / title from the tags, as an Explorer drop does */
                read_tags(parts[j], tt[k], sizeof tt[k], ta[k], sizeof ta[k], tk, sizeof tk);
                it[k].path = parts[j]; it[k].artist = ta[k]; it[k].title = tt[k]; it[k].secs = -1; k++;
            }
            int dups, added = crate_add(ci2, it, k, &dups);
            if (added && g_lib.src == LIBSRC_LIST && !strcmp(g_lib.src_name, crate_name(ci2))) library_list_add(it, k);
            od2_log("crates: add to %s: %d added, %d already in", crate_name(ci2), added, dups);
        }
        else if (IS("ccat")) {                        /* the raw file, then what the app's reader makes of it */
            const char *path = crate_file(ci2); FILE *f = fopen(path, "rb");
            if (f) {
                char ln[2048]; od2_log("ccat: %s", path);
                while (fgets(ln, sizeof ln, f)) { ln[strcspn(ln, "\r\n")] = 0; od2_log("ccat: | %s", ln); }
                fclose(f);
                CrateItem *it = NULL; int n = 0; char nm[256];
                if (m3u8_read(path, nm, sizeof nm, &it, &n) == 0) {
                    od2_log("ccat: read back: name \"%s\", %d tracks", nm, n);
                    for (int j = 0; j < n; j++) od2_log("ccat:   %d. %s | %s | %d s | %s", j + 1, it[j].artist, it[j].title, it[j].secs, it[j].path);
                    crate_items_free(it, n);
                }
            } else od2_log("ccat: cannot open %s", path);
        }
    }
    else if (IS("clog")) {
        od2_log("clog: source %s%s, %d entries (%d tracks, %d missing), sel %d, setting \"%s\"", g_lib.src == LIBSRC_LIST ? "crate " : "folder ",
                g_lib.src == LIBSRC_LIST ? g_lib.src_name : g_lib.root, g_lib.n, g_lib.ntracks, g_lib.nmissing, g_ui.sel, g_set.helper_source);
        for (int i = 0; i < crates_count(); i++) od2_log("clog:   %s%s (%d)", source_index() == i + 1 ? "> " : "  ", crate_name(i), crate_ntracks(i));
    }
    else if (IS("csort")) helper_sort_by_name(eq ? eq + 1 : "none");
    else if (IS("cdrop")) {
        char a[4096]; str_copy(a, sizeof a, eq ? eq + 1 : "");
        const char *parts[64]; int np = 0; int x = 0, y = 0;
        for (char *p = a; np < 64; ) { parts[np++] = p; char *bar = strchr(p, '|'); if (!bar) break; *bar = 0; p = bar + 1; }
        if (np >= 2 && sscanf(parts[0], "%dx%d", &x, &y) == 2) helper_test_drop(x, y, parts + 1, np - 1);
    }
    else if (IS("setsave")) settings_save();
    else if (IS("hmods")) {                           /* hmods=ctrl / shift / ctrl+shift / none: for the next clicks and keys */
        const char *m = eq ? eq + 1 : "";
        SDL_SetModState((strstr(m, "ctrl") ? KMOD_LCTRL : 0) | (strstr(m, "shift") ? KMOD_LSHIFT : 0));
    }
    else if (IS("hdown") || IS("hup") || IS("hmove") || IS("hrclick")) {   /* mouse: press / release / move / right-click */
        int x, y; Uint32 id = helper_window_id(); SDL_Event ev; memset(&ev, 0, sizeof ev);
        if (!eq || sscanf(eq + 1, "%dx%d", &x, &y) != 2) { od2_log("test: %s needs XxY", c); return; }
        if (c[1] == 'm') { ev.type = SDL_MOUSEMOTION; ev.motion.windowID = id; ev.motion.x = x; ev.motion.y = y; helper_event(&ev); }
        else {
            ev.button.windowID = id; ev.button.x = x; ev.button.y = y; ev.button.clicks = 1;
            ev.button.button = c[1] == 'r' ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
            if (c[1] != 'u') { ev.type = SDL_MOUSEBUTTONDOWN; ev.button.state = SDL_PRESSED; helper_event(&ev); }
            if (c[1] != 'd') { ev.type = SDL_MOUSEBUTTONUP; ev.button.state = SDL_RELEASED; helper_event(&ev); }
        }
    }
    else if (IS("hsize")) { int w, h; if (eq && sscanf(eq + 1, "%dx%d", &w, &h) == 2) helper_resize(w, h); }
    else if (IS("hshot")) { if (eq) helper_shot(eq + 1); }
    else if (IS("hlog")) helper_log();
    else if (IS("hkey") || IS("htext") || IS("hclick") || IS("hdbl") || IS("hwheel")) {
        SDL_Event ev; memset(&ev, 0, sizeof ev); int x = 0, y = 0;
        Uint32 id = helper_window_id();
        if (!eq) { od2_log("test: %s needs a value", c); return; }
        if (c[1] == 'k') {
            ev.type = SDL_KEYDOWN; ev.key.windowID = id; ev.key.state = SDL_PRESSED;
            const char *kn = eq + 1;
            if (!strncmp(kn, "shift+", 6)) { ev.key.keysym.mod = KMOD_LSHIFT; kn += 6; }   /* hkey=shift+Left */
            ev.key.keysym.sym = SDL_GetKeyFromName(kn); ev.key.keysym.scancode = SDL_GetScancodeFromKey(ev.key.keysym.sym);
        } else if (c[1] == 't') {
            ev.type = SDL_TEXTINPUT; ev.text.windowID = id; snprintf(ev.text.text, sizeof ev.text.text, "%s", eq + 1);
        } else if (c[1] == 'w') {
            const char *at = strchr(eq, '@');             /* hwheel=N@XxY: with the mouse there (else where it is) */
            if (at && sscanf(at + 1, "%dx%d", &x, &y) == 2) helper_test_mouse(x, y);
            ev.type = SDL_MOUSEWHEEL; ev.wheel.windowID = id; ev.wheel.y = (Sint32)v;
        } else {
            if (sscanf(eq + 1, "%dx%d", &x, &y) != 2) return;
            ev.type = SDL_MOUSEBUTTONDOWN; ev.button.windowID = id; ev.button.button = SDL_BUTTON_LEFT;
            ev.button.state = SDL_PRESSED; ev.button.clicks = c[1] == 'd' ? 2 : 1; ev.button.x = x; ev.button.y = y;
        }
        if (!helper_event(&ev)) od2_log("test: %s not taken by the helper", c);
        helper_test_mouse(-1, -1);
        if (ev.type == SDL_MOUSEBUTTONDOWN) { ev.type = SDL_MOUSEBUTTONUP; ev.button.state = SDL_RELEASED; helper_event(&ev); }   /* a whole click */
    }
    else if (IS("editor")) { int ti = -1; for (int i = 0, c = 0; i < g_lib.n; i++) if (g_lib.e[i].kind == LIB_TRACK && c++ == (int)v) { ti = i; break; }
        if (ti >= 0) { editor_open(g_lib.e[ti].path, g_cache); for (int i = 0; i < 400 && atomic_load(&g_ed.t->decode_state) == 0; i++) SDL_Delay(20); editor_poll(); } }
    else if (IS("edclose")) editor_close();
    else if (IS("edshift")) editor_shift_ms(v);
    else if (IS("edbpm")) editor_bpm_set(v);
    else if (IS("edbeat")) editor_seek_beats((int)v);
    else if (IS("edlog")) { if (g_ed.t) od2_log("edlog: bpm %.4f first_beat %.4f pos %.4f", g_ed.t->bpm, g_ed.t->first_beat, editor_pos()); }
    else if (IS("edseek")) editor_seek(v);
    else if (IS("edzoom")) g_ed.zoom = (float)v;
    else if (IS("winclamp")) win_clamp_test();
    else if (!strncmp(c, "wingeom=", 8)) {            /* wingeom=X;Y;W;H (';': ',' splits a script): as if the deck window had been there */
        int x, y, w, h;
        if (sscanf(c + 8, "%d;%d;%d;%d", &x, &y, &w, &h) == 4) { g_set.win_x = x; g_set.win_y = y; g_set.win_w = w; g_set.win_h = h; }
    }
    else if (IS("winlog")) {                          /* the saved rect and what a start would do with it on this machine's displays */
        if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_InitSubSystem(SDL_INIT_VIDEO);
        { SDL_Rect u; if (SDL_GetDisplayUsableBounds(0, &u) == 0) od2_log("winlog: %d display(s), first %d,%d %dx%d", SDL_GetNumVideoDisplays(), u.x, u.y, u.w, u.h); }
        int x = 0, y = 0, w = 0, h = 0, r = win_restore_now(&x, &y, &w, &h);
        od2_log("winlog: saved %d,%d %dx%d -> %s %d,%d %dx%d", g_set.win_x, g_set.win_y, g_set.win_w, g_set.win_h,
                r == 1 ? "kept" : r == 2 ? "centred" : "none", x, y, w, h);
    }
    else if (IS("esc")) esc_press();                  /* Esc in the deck window (the key handler's call) */
    else if (IS("sub")) g_ui.sub = (int)v;            /* settings page: 1 mapping, 2 audio routing, 3 credits, 4 effects */
    else if (IS("setpress")) settings_press((int)v);   /* a pad button on the settings page (B_* number) */
    else if (IS("bfxstate")) {                          /* Beat FX: the unit, and each deck's slot */
        od2_log("bfxstate: %s %s beat, on %d, route %s, level %.2f, tails %d | A busy %d energy %.6f | B busy %d energy %.6f",
                FX_NAMES[g_eng.bfx_type], BFX_BEAT_NAMES[g_eng.bfx_beat], g_eng.bfx_on,
                bfx_route_name(g_eng.bfx_route), g_eng.bfx_level, g_eng.bfx_tails,
                fx_beat_busy(&g_eng.deck[0].bfx), g_eng.deck[0].bfx.bx_energy, fx_beat_busy(&g_eng.deck[1].bfx), g_eng.deck[1].bfx.bx_energy);
    }
    else if (IS("bfxbusy")) od2_log("bfxbusy: t %.4f A %d B %d", g_test_now, fx_beat_busy(&g_eng.deck[0].bfx), fx_beat_busy(&g_eng.deck[1].bfx));
    else if (IS("setlog")) {                            /* settings rows as shown: main list, or the effects page with setlog=4 */
        char vb[96];
        if ((int)v == 4) for (int i = 0; i < NEFFECTS; i++) { effects_row_value(i, vb, sizeof vb); od2_log("setlog: effects %d %-26s %s", i, effects_row_name(i), vb); }
        else for (int i = 0; i < NSETTINGS; i++) { settings_value(i, vb, sizeof vb); od2_log("setlog: %2d %-32s %s", i, settings_name(i), vb); }
    }
    else if (IS("uistate")) od2_log("uistate: settings %d sub %d browser %d editor %d map_wait %d learn %d sel %d", g_ui.settings, g_ui.sub, g_ui.browser, g_ed.open, g_ui.map_wait, mapping_midi_learning(), g_ui.sel);
    else if (!strncmp(c, "kd=", 3) || !strncmp(c, "ku=", 3)) {   /* kd=A, kd=shift+Left, ku=Left: a key of the deck window by its name (SDL) */
        const char *nm = c + 3; int mod = 0;
        for (;;) {
            if (!strncmp(nm, "shift+", 6)) { mod |= KMOD_LSHIFT; nm += 6; }
            else if (!strncmp(nm, "ctrl+", 5)) { mod |= KMOD_LCTRL; nm += 5; }
            else if (!strncmp(nm, "alt+", 4)) { mod |= KMOD_LALT; nm += 4; }
            else break;
        }
        SDL_Scancode sc = !strcmp(nm, "Comma") ? SDL_SCANCODE_COMMA : SDL_GetScancodeFromName(nm);   /* a comma ends a script command */
        if (sc == SDL_SCANCODE_UNKNOWN) od2_log("test: unknown key %s", nm);
        else key_event(c[1] == 'd', sc, test_sym(sc), mod, 0);
    }
    else if (IS("kfocus")) keys_release_all("test: focus lost");
    else if (IS("keylog")) {                           /* what the keyboard tests look at */
        for (int k = 0; k < 2; k++) {
            const Deck *d = &g_eng.deck[k];
            od2_log("keylog: %c play %d preview %d hc %d pos %.3f sync %d loop %d len %g keylock %d hpf %d pfl %d tempo %.4f hc1 %.2f track %s",
                    'A' + k, d->playing, d->cue_preview, d->hc_preview, deck_seconds(d), d->sync, d->loop_on, d->loop_beats,
                    d->keylock, d->hpf_lock, g_eng.pfl[k], d->tempo, d->track ? d->track->hotcue[0] : -1, d->track ? d->track->title : "-");
        }
        od2_log("keylog: t %.2f hot %d xf %.2f zoom %g quant %d keymap %d browser %d settings %d sub %d editor %d select %d sel %d", g_test_now, g_set.kb_hotkeys, g_eng.xfade, g_ui.zoom,
                g_eng.quantize, g_ui.keymap, g_ui.browser, g_ui.settings, g_ui.sub, g_ed.open, g_held[B_SELECT], g_ui.sel);
        od2_log("keylog: quit %d set_sel %d", g_quit, g_ui.set_sel);
    }
    else if (!strncmp(c, "press=", 6) || !strncmp(c, "release=", 8)) {
        const char *nm = strchr(c, '=') + 1;
        for (int i = 0; i < B_COUNT; i++) if (!strcmp(BNAME[i], nm)) { if (c[0] == 'p') press(i); else release(i); }
    }
    const char *m = deck_message(); if (m) { od2_log("msg: %s", m); ui_toast("%s", m); }
}

/* tests: a key's keycode as a US keyboard has it (there is no video, so SDL has no keymap) */
static SDL_Keycode test_sym(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'a' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (sc - SDL_SCANCODE_1);
    switch (sc) {
    case SDL_SCANCODE_0: return '0'; case SDL_SCANCODE_RETURN: return SDLK_RETURN; case SDL_SCANCODE_ESCAPE: return SDLK_ESCAPE;
    case SDL_SCANCODE_BACKSPACE: return SDLK_BACKSPACE; case SDL_SCANCODE_TAB: return SDLK_TAB; case SDL_SCANCODE_SPACE: return ' ';
    case SDL_SCANCODE_COMMA: return ','; case SDL_SCANCODE_PERIOD: return '.'; case SDL_SCANCODE_SLASH: return '/';
    case SDL_SCANCODE_SEMICOLON: return ';'; case SDL_SCANCODE_DELETE: return SDLK_DELETE;
    default: return SDL_SCANCODE_TO_KEYCODE(sc);   /* F keys, arrows, Shift, Home ... */
    }
}

static double test_clock(void) { return g_test_now; }
static int run_test(void) {
    SDL_Init(0);
    g_tap_clock = test_clock;                         /* taps are timed on the test's clock */
    { int w = 720, h = 720; env_res(&w, &h); screen_pick(w, h); }
    setup_paths(NULL);
    engine_open(envi("OD2_RATE", 44100), envi("OD2_BLOCK", 512), 1);
    sampler_init(g_data, g_eng.rate);
    nowplaying_init(g_data);
    myrate_load(g_data);
    load_settings();
    if (getenv("OD2_SKIN")) { g_set.skin = envi("OD2_SKIN", 0); ui_apply_skin(g_set.skin); }
    mapping_load(g_data);
    keys_import_load(g_data);                         /* before the library worker looks keys up */
    songs_load(g_data);                               /* songs.tsv names: before the library and the decks name a track */
    library_open(g_music, g_cache, g_eng.rate);
    crates_init(g_data);
    restore_source();
    if (envi("OD2_WAIT_LIBRARY", 0)) while (!library_wait(1000)) {}
    const char *la = getenv("OD2_LOAD_A"), *lb = getenv("OD2_LOAD_B");
    if (la) { deck_load(&g_eng.deck[0], track_load(la, g_eng.rate, g_cache)); g_pending_cue[0] = 1; }
    if (lb) { deck_load(&g_eng.deck[1], track_load(lb, g_eng.rate, g_cache)); g_pending_cue[1] = 1; }
    for (int i = 0; i < 2000; i++) {
        int busy = 0;
        for (int k = 0; k < 2; k++) if (g_eng.deck[k].track && atomic_load(&g_eng.deck[k].track->decode_state) == 0) busy = 1;
        if (!busy) break;
        SDL_Delay(20);
    }
    apply_pending_cues();
    for (int i = 0; i < 1500 && !sampler_ready(); i++) SDL_Delay(20);

    /* OD2_SCRIPT="t:cmd,t:cmd" or OD2_SCRIPT=@FILE (commas or new lines; lines starting with # are notes) */
    static char script[65536]; const char *sc = envs("OD2_SCRIPT", "");
    if (sc[0] == '@') {
        FILE *sf = fopen(sc + 1, "rb"); size_t got = 0;
        if (sf) { got = fread(script, 1, sizeof script - 1, sf); fclose(sf); } else od2_log("test: no script file %s", sc + 1);
        script[got] = 0;
        for (char *p = script, *ln = script; ; p++) {   /* drop note lines, then new lines become commas */
            if (*p == '\n' || !*p) { if (*ln == '#') memset(ln, ' ', (size_t)(p - ln)); if (!*p) break; ln = p + 1; }
        }
        for (char *p = script; *p; p++) if (*p == '\n' || *p == '\r') *p = ',';
    } else str_copy(script, sizeof script, sc);
    static struct { double t; char c[1024]; } cmds[1024]; int nc = 0;
    for (char *tok = strtok(script, ","); tok && nc < 1024; tok = strtok(NULL, ",")) {
        while (*tok == ' ') tok++;
        char *col = strchr(tok, ':'); if (!col) continue;
        *col = 0; cmds[nc].t = atof(tok); str_copy(cmds[nc].c, sizeof cmds[nc].c, col + 1); nc++;
    }
    double dur = envf("OD2_SECONDS", 10);
    FILE *wav = getenv("OD2_WAV") ? fopen(getenv("OD2_WAV"), "wb") : NULL;
    if (wav) { char h[44] = {0}; fwrite(h, 1, 44, wav); }
    int arr_ch = envi("OD2_ARR_CH", 2);
    FILE *arr = getenv("OD2_WAV_ARR") ? fopen(getenv("OD2_WAV_ARR"), "wb") : NULL;
    if (arr) { char h[44] = {0}; fwrite(h, 1, 44, arr); }
    int blk = envi("OD2_BLOCK", 512); if (blk < 64) blk = 64; if (blk > 4096) blk = 4096;   /* the callback size under test */
    static float buf[4096 * 2]; static int16_t s16[4096 * 2];
    double t = 0, next_log = 0; int ci = 0; long frames_out = 0; int silent_blocks = 0, playing_blocks = 0;
    while (t < dur) {
        while (ci < nc && cmds[ci].t <= t) run_cmd(cmds[ci++].c);
        if (g_quit) { od2_log("test: quit requested at t %.2f", t); break; }   /* as the app's loop would */
        library_poll(); source_poll(t);
        helper_poll(t);
        editor_poll();
        mapping_midi_poll();
        bfx_tick(t);
        g_test_now = t;
        midiout_frame(t);
        feeds_frame(t);                               /* stream feeds (feedfake in tests) */
        static int was_playing[2];
        engine_render(buf, blk);
        jogdiag_poll(t + (double)blk / g_eng.rate);         /* jog diagnostics (test builds): release / coast lines */
        for (int k = 0; k < 2 && g_spdlog; k++) {   /* spdlog: every block of a brake, and the one after */
            static int was_brake[2];
            const Deck *d = &g_eng.deck[k];
            if (d->brake || was_brake[k])
                od2_log("spd: t %.4f %c speed %.4f playing %d brake %d pos %.4f s", t + (double)blk / g_eng.rate, 'A' + k,
                        d->cur_speed, d->playing, d->brake, d->track ? d->pos / d->track->rate : 0.0);
            was_brake[k] = d->brake;
        }
        for (int k = 0; k < 2 && g_joglog; k++) {   /* joglog: every block in platter mode, and the one after */
            static int was_follow[2];
            const Deck *d = &g_eng.deck[k], *o = &g_eng.deck[!k];
            if (d->mj_follow || was_follow[k])
                od2_log("jog: t %.4f %c follow %d coast %d touch %d playing %d speed %.4f pos %.1f target %.1f brake %d ws %d | %c speed %.4f pll %.4f",
                        t + (double)blk / g_eng.rate, 'A' + k, d->mj_follow, d->mj_coast, d->mj_touch, d->playing, d->cur_speed, d->pos, d->mj_target,
                        d->brake, d->ws_active, 'A' + !k, o->cur_speed, o->pll);
            was_follow[k] = d->mj_follow;
        }
        for (int k = 0; k < 2; k++) {              /* phase at the moment a deck starts */
            Deck *d = &g_eng.deck[k], *o = &g_eng.deck[!k];
            if (d->playing && !was_playing[k] && o->playing && deck_bpm(d) > 0 && deck_bpm(o) > 0) {
                double e = deck_beat_phase(o) - deck_beat_phase(d); e -= floor(e + 0.5);
                od2_log("start: deck %c starts %+.1f ms off deck %c's beat", 'A' + k, e * 60000 / deck_bpm(o), 'A' + !k);
            }
            was_playing[k] = d->playing;
        }
        float pk = 0;
        for (int i = 0; i < blk * 2; i++) { float v = buf[i]; if (fabsf(v) > pk) pk = fabsf(v); s16[i] = (int16_t)lrintf(v * 32767); }
        if (g_eng.deck[0].playing || g_eng.deck[1].playing) {
            playing_blocks++;
            if (pk < 1e-4f) { silent_blocks++; if (g_spdlog) od2_log("test: silent block at t %.4f (A brake %d touch %d, B brake %d)", t, g_eng.deck[0].brake, g_eng.deck[0].mj_touch, g_eng.deck[1].brake); }
        }
        if (wav) fwrite(s16, 2, (size_t)blk * 2, wav);
        if (arr) {                                    /* the device-arranged output, OD2_WAV_ARR channels */
            static float ab[4096 * 8]; static int16_t a16[4096 * 8];
            engine_arrange(ab, buf, engine_cue_buffer(), blk, arr_ch);
            for (int i = 0; i < blk * arr_ch; i++) a16[i] = (int16_t)lrintf(fmaxf(-1.f, fminf(1.f, ab[i])) * 32767);
            fwrite(a16, 2, (size_t)blk * arr_ch, arr);
        }
        frames_out += blk;
        t += (double)blk / g_eng.rate;
        hotkeys_watch();
        map_pad_watch();
        mouse_watch(t);                               /* as the app's frame loop: a page opened lets the mouse go */
        if (g_fake_on) continuous((float)((double)blk / g_eng.rate));   /* stick tests: run the stick handling */
        apply_pending_cues();                         /* as the app's frame loop does */
        tap_poll();
        nowplaying_poll(t);
        deck_sync_poll();
        pq_log_poll();
        ratings_poll(t);                              /* the ratings file: its stamp every 5 s */
        myrate_poll(t);                               /* own ratings: the delayed save */
        save_moved_cues();
        if (t >= next_log) {
            next_log += 1;
            Deck *A = &g_eng.deck[0], *B = &g_eng.deck[1];
            double e = deck_beat_phase(B) - deck_beat_phase(A); e -= floor(e + 0.5);
            od2_log("t=%5.1f  A %6.2fs %6.2f BPM %s%s | B %6.2fs %6.2f BPM %s%s | B-A %+6.1f ms  pll %.4f",
                    t, deck_seconds(A), deck_bpm(A), A->playing ? "PLAY" : "    ", A->keylock ? " MT" : "",
                    deck_seconds(B), deck_bpm(B), B->playing ? "PLAY" : "    ", B->sync ? " SYNC" : "",
                    deck_bpm(A) > 0 ? e * 60000 / deck_bpm(A) : 0, B->pll);
        }
        for (int k = 0; k < 2; k++) { g_ui.vu[k] = fmaxf(g_eng.deck[k].vu, g_ui.vu[k] * 0.9f); g_eng.deck[k].vu = 0; }
        if (!g_fake_on) limit_meter((float)((double)blk / g_eng.rate));   /* (else continuous() did) */
    }
    while (ci < nc && !g_quit) run_cmd(cmds[ci++].c);
    od2_log("test: ran to t %.2f of %.2f s%s", t, dur, g_quit ? " (quit)" : "");
    g_test_now = t;
    feeds_enable(0, t);                               /* as the app does at quit: "nothing on air" */
    midiout_disconnect(1);                            /* as the app does at quit: lights off */
    od2_log("test: %d playing blocks, %d silent (dropouts)", playing_blocks, silent_blocks);
    od2_log("test: sampler %d voices started", sampler_voices_started());
    if (wav) {
        uint32_t data = frames_out * 4, riff = 36 + data, sr = g_eng.rate, br = sr * 4, fmtlen = 16;
        uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
        fseek(wav, 0, SEEK_SET);
        fwrite("RIFF", 1, 4, wav); fwrite(&riff, 4, 1, wav); fwrite("WAVEfmt ", 1, 8, wav);
        fwrite(&fmtlen, 4, 1, wav); fwrite(&pcm, 2, 1, wav); fwrite(&ch, 2, 1, wav); fwrite(&sr, 4, 1, wav);
        fwrite(&br, 4, 1, wav); fwrite(&ba, 2, 1, wav); fwrite(&bits, 2, 1, wav); fwrite("data", 1, 4, wav); fwrite(&data, 4, 1, wav);
        fclose(wav);
    }
    if (arr) {
        uint32_t data = frames_out * 2 * arr_ch, riff = 36 + data, sr = g_eng.rate, br = sr * 2 * arr_ch, fmtlen = 16;
        uint16_t pcm = 1, ch = (uint16_t)arr_ch, ba = (uint16_t)(2 * arr_ch), bits = 16;
        fseek(arr, 0, SEEK_SET);
        fwrite("RIFF", 1, 4, arr); fwrite(&riff, 4, 1, arr); fwrite("WAVEfmt ", 1, 8, arr);
        fwrite(&fmtlen, 4, 1, arr); fwrite(&pcm, 2, 1, arr); fwrite(&ch, 2, 1, arr); fwrite(&sr, 4, 1, arr);
        fwrite(&br, 4, 1, arr); fwrite(&ba, 2, 1, arr); fwrite(&bits, 2, 1, arr); fwrite("data", 1, 4, arr); fwrite(&data, 4, 1, arr);
        fclose(arr);
    }
    helper_close();
    nowplaying_close();
    myrate_close();
    library_close();
    engine_close();
    sampler_close();
    return 0;
}

/* log.txt of the last run becomes log-1.txt, that one log-2.txt ... up to log-5.txt (the oldest
 * goes). Only as far as the first free number, so a gap never pushes an old log out. Returns 1
 * when log.txt is free for a new log, 0 when it could not be moved (then the log goes on in it). */
#define LOG_KEEP 5
#ifdef _WIN32
#define LOG_NONE "NUL"
#else
#define LOG_NONE "/dev/null"
#endif
static int log_rotate(const char *dir) {
    char a[1100], b[1100]; struct stat st; int n = 1;
    snprintf(a, sizeof a, "%s/log.txt", dir);
    if (stat(a, &st) != 0) return 1;
    for (; n < LOG_KEEP; n++) { snprintf(a, sizeof a, "%s/log-%d.txt", dir, n); if (stat(a, &st) != 0) break; }
    for (; n > 0; n--) {
        snprintf(b, sizeof b, "%s/log-%d.txt", dir, n);
        if (n > 1) snprintf(a, sizeof a, "%s/log-%d.txt", dir, n - 1); else snprintf(a, sizeof a, "%s/log.txt", dir);
        if (plat_move_file(a, b) != 0) return 0;
    }
    return 1;
}

/* ---- device -------------------------------------------------------------- */

int main(int argc, char **argv) {
    if (getenv("OD2_TEST")) return run_test();
    /* command line (desktop): [--size WxH] [--fullscreen] [music folder] */
    const char *arg_music = NULL, *arg_size = NULL; int arg_full = -1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--size") && i + 1 < argc) arg_size = argv[++i];
        else if (!strcmp(argv[i], "--fullscreen")) arg_full = 1;
        else if (!strcmp(argv[i], "--window")) arg_full = 0;
        else if (!strncmp(argv[i], "-psn", 4)) continue;   /* macOS Finder adds this */
        else if (argv[i][0] != '-') arg_music = argv[i];
    }
    g_desktop = plat_desktop();
    const char *guard = NULL;
    if (g_desktop) {                               /* log next to the settings, not the terminal */
        char d[1024], p[1100];
        const char *e = getenv("OD2_DATA");
        if (e && *e) snprintf(d, sizeof d, "%s", e); else plat_data_dir(d, sizeof d);
        plat_mkdir(d);
        if (!plat_single_instance(d, APP_TITLE, &guard)) return 0;   /* before the log and the settings are touched */
        snprintf(p, sizeof p, "%s/log.txt", d);
        if (!getenv("OD2_LOG_STDERR") && !freopen(p, log_rotate(d) ? "w" : "a", stderr)) freopen(LOG_NONE, "w", stderr);   /* (locked by another program: no log) */
        setvbuf(stderr, NULL, _IOLBF, 0);
    }
    od2_log(APP_NAME " %s, a modified decks4all (%s)", OD2_VERSION, g_desktop ? "desktop" : "handheld");
    if (guard) od2_log("%s", guard);
    g_start = now_seconds();
#if defined(_WIN32)
    /* title bar and taskbar icon of both windows: the exe's icon (decks4all.rc, resource 1); SDL 2.32
     * gives its window class no icon unless told which resource to load */
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL, "1");
#endif
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_RENDER_BATCHING, "1");
    SDL_SetHint(SDL_HINT_VIDEO_DOUBLE_BUFFER, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK | SDL_INIT_EVENTS
                 | (g_desktop ? SDL_INIT_GAMECONTROLLER : 0)) != 0) {
        od2_log("SDL_Init: %s", SDL_GetError()); return 1;
    }
    setup_paths(arg_music);
    od2_log("paths: music %s, data %s", g_music, g_data);
    pad_config();
    int audio_ok = engine_open(envi("OD2_RATE", 44100), envi("OD2_BLOCK", 512), 0) == 0;
    if (!audio_ok) g_eng.rate = 44100;
    sampler_init(g_data, g_eng.rate);
    nowplaying_init(g_data);
    myrate_load(g_data);
    load_settings();
    mapping_load(g_data);
    if (audio_ok && (g_set.out_mode != OUT_STEREO || g_set.out_dev[0] || g_set.cue_dev[0])) audio_apply_routing();
    keys_import_load(g_data);                         /* before the library worker looks keys up */
    songs_load(g_data);                               /* songs.tsv names: before the library and the decks name a track */
    library_open(g_music, g_cache, g_eng.rate);
    crates_init(g_data);
    restore_source();

    int pw = 720, ph = 720;                         /* physical screen (handheld) / window (desktop) */
    SDL_DisplayMode dm;
    int have_dm = SDL_GetDesktopDisplayMode(0, &dm) == 0 && dm.w > 0 && dm.h > 0
                  && strcmp(SDL_GetCurrentVideoDriver(), "dummy");
    int full = g_desktop ? (arg_full >= 0 ? arg_full : envi("OD2_FULLSCREEN", 0)) : envi("OD2_FULLSCREEN", 1);
    if (arg_size && sscanf(arg_size, "%dx%d", &pw, &ph) == 2) {}
    else if (env_res(&pw, &ph)) {}
    else if (g_desktop && !full) {                  /* a 720x720 window, smaller on short desktops */
        if (have_dm && dm.h < 820) pw = ph = dm.h * 85 / 100;
    } else if (have_dm) { pw = dm.w; ph = dm.h; }
    screen_pick(pw, ph);
    od2_log("screen: %dx%d, layout %dx%d", pw, ph, SCREEN_W, SCREEN_H);
    if (SCREEN_W != pw || SCREEN_H != ph || g_desktop) SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    Uint32 wf = SDL_WINDOW_SHOWN | (full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0)
              | (g_desktop ? SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI : 0);
    int wx = SDL_WINDOWPOS_CENTERED, wy = SDL_WINDOWPOS_CENTERED, ww = pw, wh = ph;
    if (g_desktop && !full && !arg_size && !env_res(&(int){0}, &(int){0})) {   /* the place and size it had last time */
        int rx, ry, rw, rh, got = win_restore_now(&rx, &ry, &rw, &rh);
        if (got) { wx = rx; wy = ry; ww = rw; wh = rh; }
        od2_log("window: %s", got == 1 ? "restored" : got == 2 ? "saved place is off-screen -- centred" : "first run, centred");
    }
    SDL_Window *win = SDL_CreateWindow(APP_TITLE, wx, wy, ww, wh, wf);
    g_deck_win = win;
    if (!win) { od2_log("window: %s", SDL_GetError()); return 1; }
    SDL_Renderer *r = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!r) r = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!r) { od2_log("renderer: %s", SDL_GetError()); return 1; }
    SDL_RendererInfo ri; SDL_GetRendererInfo(r, &ri);
    int ow, oh; SDL_GetRendererOutputSize(r, &ow, &oh);
    od2_log("video: driver %s, renderer %s, output %dx%d", SDL_GetCurrentVideoDriver(), ri.name, ow, oh);
    SDL_RenderSetLogicalSize(r, SCREEN_W, SCREEN_H);
    SDL_ShowCursor(g_desktop ? SDL_ENABLE : SDL_DISABLE);
    if (g_desktop) SDL_SetWindowMinimumSize(win, 360, 300);
    if (ui_init(r) != 0) { od2_log("ui init failed"); return 1; }
    if (g_desktop) helper_open(win);                /* the song list / sampler window beside this one */

    if (g_desktop) {
        for (int i = 0; i < SDL_NumJoysticks() && !g_gc; i++)
            if (SDL_IsGameController(i)) g_gc = SDL_GameControllerOpen(i);
        if (g_gc) od2_log("pad: %s (standard gamepad)", SDL_GameControllerName(g_gc));
    }
    if (!g_gc && SDL_NumJoysticks() > 0) {
        g_joy = SDL_JoystickOpen(0);
        if (g_joy) od2_log("pad: %s, %d buttons, %d axes, %d hats", SDL_JoystickName(g_joy),
                           SDL_JoystickNumButtons(g_joy), SDL_JoystickNumAxes(g_joy), SDL_JoystickNumHats(g_joy));
    } else od2_log("pad: none found");
    g_ui.show_pad_debug = envi("OD2_PAD_DEBUG", 0);
    g_ui.kb_hints = g_desktop && !g_gc && !g_joy;  /* a computer with no gamepad: key names */
    if (!audio_ok) ui_toast("NO AUDIO DEVICE -- check log.txt");
    g_ui.browser = 1;
    if (g_lib.n > 1 && g_lib.e[0].kind == LIB_UP) g_ui.sel = 1;   /* start on the first thing in the folder */

    int vsync = (ri.flags & SDL_RENDERER_PRESENTVSYNC) != 0;
    int refresh = 60;
    { SDL_DisplayMode dm; if (SDL_GetCurrentDisplayMode(0, &dm) == 0 && dm.refresh_rate > 20) refresh = dm.refresh_rate; }
    od2_log("video: vsync %s, refresh %d Hz, target %d fps", vsync ? "on" : "off", refresh, g_set.fps);
    double last = now_seconds(), fps_t = last, next_frame = last; int frames = 0;
    double work_acc = 0; int work_n = 0;
    double next_mem = last + 15;
    while (!g_quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (helper_event(&e)) {                    /* keys, mouse and window events of the helper window */
                if (e.type == SDL_KEYDOWN || e.type == SDL_TEXTINPUT || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEWHEEL)
                    g_last_input = now_seconds();      /* out of deep idle, so the helper redraws at once */
                continue;
            }
            switch (e.type) {
            case SDL_QUIT: g_quit = 1; break;
            case SDL_WINDOWEVENT:                      /* two windows: SDL_QUIT only comes when the last one closes */
                if (e.window.windowID != SDL_GetWindowID(win)) break;
                if (e.window.event == SDL_WINDOWEVENT_CLOSE) g_quit = 1;
                if (g_desktop && (e.window.event == SDL_WINDOWEVENT_MOVED || e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) win_store(win);
                if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) g_deck_focus_at = now_seconds();
                if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {   /* keys let go elsewhere never send KEYUP here */
                    keys_release_all("deck window lost focus");
                    mouse_end("deck window lost focus");
                }
                if (e.window.event == SDL_WINDOWEVENT_LEAVE) mouse_end("the mouse left the deck window");
                break;
            case SDL_MOUSEBUTTONDOWN:                  /* logical size: SDL gives layout pixels */
                if (e.button.windowID == SDL_GetWindowID(win)) mouse_press(e.button.x, e.button.y, e.button.button, e.button.clicks);
                break;
            case SDL_MOUSEBUTTONUP:
                if (e.button.windowID == SDL_GetWindowID(win)) mouse_release(e.button.button);
                break;
            case SDL_MOUSEMOTION:
                if (e.motion.windowID == SDL_GetWindowID(win)) mouse_motion(e.motion.x, e.motion.y);
                break;
            case SDL_MOUSEWHEEL:
                if (e.wheel.windowID == SDL_GetWindowID(win)) mouse_wheel(e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y);
                break;
            case SDL_JOYBUTTONDOWN:
            case SDL_JOYBUTTONUP: {
                if (g_gc) break;                       /* the same pad, read as a game controller */
                g_ui.kb_hints = 0;                     /* hint bar: show pad buttons */
                int idx = e.jbutton.button;
                int b = idx < 64 ? g_map[idx] : -1;
                snprintf(g_ui.pad_debug, sizeof g_ui.pad_debug, "button %d %s -> %s", idx,
                         e.type == SDL_JOYBUTTONDOWN ? "down" : "up", b >= 0 ? BNAME[b] : "unmapped");
                if (b < 0) break;
                if (e.type == SDL_JOYBUTTONDOWN) press(b); else release(b);
                break;
            }
            case SDL_AUDIODEVICEADDED:
            case SDL_AUDIODEVICEREMOVED: {
                if (e.adevice.iscapture || now_seconds() - g_start < 3.0) break;   /* startup enumeration */
                if (e.type == SDL_AUDIODEVICEADDED) {
                    const char *nm = SDL_GetAudioDeviceName((int)e.adevice.which, 0);
                    od2_log("audio: device added: %s", nm ? nm : "?");
                    int want_m = g_set.out_dev[0] && nm && !strcmp(nm, g_set.out_dev) && strcmp(g_eng.dev_name, g_set.out_dev);
                    int want_c = g_set.out_mode == OUT_TWO && g_set.cue_dev[0] && nm && !strcmp(nm, g_set.cue_dev) && strcmp(g_eng.cue_name, g_set.cue_dev);
                    if (want_m || want_c) { audio_apply_routing(); ui_toast("AUDIO: %s connected", nm); }
                    else if (nm) ui_toast("New audio output: %s -- pick it in SETTINGS > Audio routing", nm);
                } else if (e.adevice.which == g_eng.dev || (g_eng.cue_dev && e.adevice.which == g_eng.cue_dev)) {
                    od2_log("audio: our output device went away -- reopening");
                    audio_apply_routing();
                    ui_toast("AUDIO: output unplugged -- using what is available");
                }
                break;
            }
            case SDL_CONTROLLERBUTTONDOWN:
            case SDL_CONTROLLERBUTTONUP: {
                /* by position, like the handheld: right = A, bottom = B, top = X, left = Y */
                static const int8_t cb[SDL_CONTROLLER_BUTTON_MAX] = {
                    [SDL_CONTROLLER_BUTTON_A] = B_B + 1, [SDL_CONTROLLER_BUTTON_B] = B_A + 1,
                    [SDL_CONTROLLER_BUTTON_X] = B_Y + 1, [SDL_CONTROLLER_BUTTON_Y] = B_X + 1,
                    [SDL_CONTROLLER_BUTTON_BACK] = B_SELECT + 1, [SDL_CONTROLLER_BUTTON_START] = B_START + 1,
                    [SDL_CONTROLLER_BUTTON_LEFTSTICK] = B_L3 + 1, [SDL_CONTROLLER_BUTTON_RIGHTSTICK] = B_R3 + 1,
                    [SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = B_L1 + 1, [SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = B_R1 + 1,
                    [SDL_CONTROLLER_BUTTON_DPAD_UP] = B_UP + 1, [SDL_CONTROLLER_BUTTON_DPAD_DOWN] = B_DOWN + 1,
                    [SDL_CONTROLLER_BUTTON_DPAD_LEFT] = B_LEFT + 1, [SDL_CONTROLLER_BUTTON_DPAD_RIGHT] = B_RIGHT + 1 };
                if (!g_gc || e.cbutton.which != SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_gc))) break;
                g_ui.kb_hints = 0;
                int b = e.cbutton.button < SDL_CONTROLLER_BUTTON_MAX ? cb[e.cbutton.button] - 1 : -1;
                if (b < 0) break;
                if (e.type == SDL_CONTROLLERBUTTONDOWN) press(b); else release(b);
                break;
            }
            case SDL_CONTROLLERAXISMOTION: {           /* analog triggers act as L2 / R2 */
                static int tr[2];
                if (!g_gc) break;
                int k = e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? 0 : e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT ? 1 : -1;
                if (k < 0) break;
                int on = tr[k] ? e.caxis.value > 8000 : e.caxis.value > 16000;
                if (on != tr[k]) { tr[k] = on; if (on) press(k ? B_R2 : B_L2); else release(k ? B_R2 : B_L2); }
                break;
            }
            case SDL_CONTROLLERDEVICEADDED:
                if (g_desktop && !g_gc) {
                    g_gc = SDL_GameControllerOpen(e.cdevice.which);
                    if (g_gc) { if (g_joy) { SDL_JoystickClose(g_joy); g_joy = NULL; } ui_toast("Gamepad: %s", SDL_GameControllerName(g_gc)); }
                }
                break;
            case SDL_CONTROLLERDEVICEREMOVED:
                if (g_gc && e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_gc))) {
                    SDL_GameControllerClose(g_gc); g_gc = NULL; ui_toast("Gamepad disconnected");
                }
                break;
            case SDL_DROPFILE:
                if (e.drop.file) { if (g_desktop) drop_path(e.drop.file); SDL_free(e.drop.file); }
                break;
            case SDL_JOYHATMOTION: {
                if (g_gc) break;
                g_ui.kb_hints = 0;
                static Uint8 prev;
                Uint8 v = e.jhat.value;
                int bits[4] = { SDL_HAT_UP, SDL_HAT_DOWN, SDL_HAT_LEFT, SDL_HAT_RIGHT };
                for (int i = 0; i < 4; i++) {
                    if ((v & bits[i]) && !(prev & bits[i])) press(B_UP + i);
                    if (!(v & bits[i]) && (prev & bits[i])) release(B_UP + i);
                }
                prev = v;
                break;
            }
            case SDL_KEYDOWN:
            case SDL_KEYUP:
                key_event(e.type == SDL_KEYDOWN, e.key.keysym.scancode, e.key.keysym.sym, e.key.keysym.mod, e.key.repeat);
                break;
            }
        }
        double now = now_seconds();
        float dt = (float)(now - last); last = now;
        if (dt > 0.1f) dt = 0.1f;
        mouse_watch(now);                              /* a mouse release that never came */
        continuous(dt);
        nowplaying_poll(now);
        deck_sync_poll();
        pq_log_poll();
        ratings_poll(now);                             /* the ratings file: its stamp every 5 s (the lists redraw on ratings_gen()) */
        myrate_poll(now);                              /* own ratings: the delayed save (writer thread) */
        save_moved_cues();
        if (mapping_midi_poll() > 0) g_last_input = now_seconds();
        bfx_tick(now);                                 /* the channel switch's toast, once it has settled */
        midiout_frame(now);                            /* controller lights (changes only), keep-alive */
        feeds_frame(now);                              /* stream feeds (loopMIDI), when switched on */
        jogdiag_poll(now);                             /* jog diagnostics (test builds): release / coast lines */
        library_poll();                                /* tags / cache / missing files the worker has read */
        source_poll(now);                              /* the crate knob came to rest */
        helper_poll(now);                              /* re-sort the song list when BPMs arrive */
        apply_pending_cues();
        editor_poll();
        tap_poll();                                    /* TAP BPM: a finished search is applied */
        const char *m = deck_message(); if (m) ui_toast("%s", m);

        ui_draw(r);
        double drawn = now_seconds();
        work_acc += drawn - now; work_n++;
        SDL_RenderPresent(r);
        helper_frame(now);                             /* no vsync there: never holds this window back */
        frames++;
        if (now - fps_t >= 1) { g_ui.fps = frames / (float)(now - fps_t); frames = 0; fps_t = now; }
        if (now >= next_mem) {
            next_mem = now + 15;
            od2_log("status: A %s %.1fs | B %s %.1fs | dsp %.0f%% | %.0f fps | cpu %.2f ms/frame",
                    g_eng.deck[0].playing ? "play" : "stop", deck_seconds(&g_eng.deck[0]),
                    g_eng.deck[1].playing ? "play" : "stop", deck_seconds(&g_eng.deck[1]),
                    g_eng.cb_load * 100, g_ui.fps, work_n ? work_acc * 1000 / work_n : 0);
            work_acc = 0; work_n = 0;
        }
        /* Idle: nothing playing, loading or being touched for 2 s -> draw at
         * ~15 fps and sleep in the event queue, which wakes at once on input.
         * Keeps the handheld cool, so it never throttles when it matters. */
        {
            int busy = g_eng.ed_playing || now - g_last_input < 2.0 || SDL_GetTicks() < g_ui.toast_until + 300;
            for (int k = 0; k < 2 && !busy; k++) {
                Deck *d = &g_eng.deck[k];
                if (d->playing || d->cue_preview || g_ui.vu[k] > 0.002f || d->fx_amt[0] > 0.002f || d->fx_amt[1] > 0.002f) busy = 1;
                if (fx_beat_busy(&d->bfx)) busy = 1;  /* a Beat FX tail still ringing */
                if (d->track && atomic_load(&d->track->decode_state) == 0) busy = 1;
            }
            if (g_ui.lim_db > 0) busy = 1;            /* the LIMIT light is on its way down */
            if (!busy && g_ed.t && atomic_load(&g_ed.t->decode_state) == 0) busy = 1;
            if (!busy && g_ui.browser && !atomic_load(&g_lib.done)) busy = 1;
            if (!busy && feeds_on() && sampler_playing_mask()) busy = 1;   /* sampler feed: see each sample start and stop */
            /* Deep idle after 3 more quiet seconds: ~4 redraws a second. Any SDL
             * event (button, stick, key, USB) still wakes at once. MIDI is polled,
             * not an event, so with a controller connected we stay at ~15 fps. */
            static double idle_since;
            if (!busy) {
                if (idle_since == 0) idle_since = now;
                int deep = now - idle_since > 3.0 && !mapping_midi_device();
                SDL_WaitEventTimeout(NULL, deep ? 250 : 60);
                continue;
            }
            idle_since = 0;
        }
        /* Pacing. With vsync the present already lands on a display refresh;
         * for a rate below the refresh we sleep until a bit before the target
         * refresh so the next present catches it exactly (no 33/50 ms wobble). */
        double t = now_seconds(), period = 1.0 / g_set.fps;
        if (vsync) {
            if (g_set.fps < refresh - 2) {
                double wake = t + period - 0.6 / refresh;
                double w = wake - now_seconds();
                if (w > 0.001) SDL_Delay((Uint32)(w * 1000));
            }
        } else {
            next_frame += period;
            if (next_frame < t - period) next_frame = t;
            double w = next_frame - t;
            if (w > 0.001) SDL_Delay((Uint32)(w * 1000));
        }
    }
    od2_log("quit");
    feeds_enable(0, now_seconds());                    /* stream feeds: "nothing on air", ports closed */
    midiout_disconnect(1);                             /* controller lights off (engine and sampler still open) */
    if (g_ui.sub == 1) mapping_save();
    if (g_desktop) win_store(win);
    helper_close();
    /* the helper's place, size, on / off, pin; the deck window's; the SMP_GAIN knob's level; Settings (or a page in it) still open */
    if (helper_settings_changed() | g_win_changed | settings_take_dirty() | g_ui.settings) settings_save();
    nowplaying_close();
    myrate_close();
    editor_close();
    library_close();
    engine_close();
    sampler_close();
    if (g_joy) SDL_JoystickClose(g_joy);
    if (g_gc) SDL_GameControllerClose(g_gc);
    plat_midi_close();
    SDL_DestroyRenderer(r); SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
