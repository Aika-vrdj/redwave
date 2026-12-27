/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* Settings: opened from the browser with R2, saved to $OD2_DATA/settings.conf. */
#include "od2.h"
#include "plat.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Settings g_set = { 0, 60, 600, 0, 1, 16, 1, 0, 6, 0, { { FX_HPF, FX_LPF }, { FX_HPF, FX_LPF } }, 0,
                   OUT_STEREO, 0, 0, 80, 1, 0, "", "", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1000, 1,
                   "folders", 0, 0, 1, 170 };
static char g_path[1100];
static const char *KN_CONF[NKEYNOTES] = { "camelot", "musical", "openkey" };   /* key_notation in settings.conf */

static const int FPS_V[]   = { 30, 60 };
static const int HPF_V[]   = { 300, 400, 600, 800, 1000, 1500 };
static const int HEAD_V[]  = { 0, -3, -6, -9 };
static const int RANGE_V[] = { 6, 10, 16, 100 };
static const int ZOOM_V[]  = { 2, 3, 4, 6, 8, 12, 16 };
static const int BRAKE_V[] = { 0, 250, 500, 1000, 2000 };
#define N(a) ((int)(sizeof a / sizeof a[0]))
#define SMPVOL_MAX 150                           /* Settings row: 0..150 %, 5 % steps; the SMP_GAIN knob reaches 200 */
static int g_dirty;                              /* changed outside the Settings page (SMP_GAIN knob): save at quit */

static const char *NAMES[NSETTINGS] = {
    "Skin", "Frame rate", "HPF lock frequency", "Master headroom", "Key lock on new decks",
    "Pitch range", "Quantize", "Show DSP / FPS", "Default waveform zoom", "Crossfader curve",
    "Play button quantization", "Vinyl brake on stop", "Controller lights", "Keyboard hotkeys", "Mouse control on the decks",
    "BPM range (track analysis)", "Key notation",
    "Send stream feeds (loopMIDI)", "Sampler volume", "Limiter", "Key engine", "Effects", "Button & MIDI mapping",
    "Audio routing & headphone cue", "Credits",
};
const char *settings_name(int i) { return i >= 0 && i < NSETTINGS ? NAMES[i] : ""; }

void settings_value(int i, char *b, size_t n) {
    switch (i) {
    case 0: snprintf(b, n, "%s", SKIN_NAMES[g_set.skin]); break;
    case 1: snprintf(b, n, "%d fps", g_set.fps); break;
    case 2: snprintf(b, n, "%d Hz", g_set.hpf_hz); break;
    case 3: snprintf(b, n, g_set.headroom_db ? "%d dB" : "0 dB (full)", g_set.headroom_db); break;
    case 4: snprintf(b, n, "%s", g_set.keylock_default ? "ON" : "OFF"); break;
    case 5: if (g_set.range_pct >= 100) snprintf(b, n, "WIDE \xC2\xB1" "100 %%"); else snprintf(b, n, "\xC2\xB1%d %%", g_set.range_pct); break;
    case 6: snprintf(b, n, "%s", g_set.quantize ? "ON" : "OFF"); break;
    case 7: snprintf(b, n, "%s", g_set.show_stats ? "ON" : "OFF"); break;
    case 8: snprintf(b, n, "%d s", g_set.zoom_default); break;
    case 9: snprintf(b, n, "%s", XCURVE_NAMES[g_set.xcurve]); break;
    case SET_PLAYQ: snprintf(b, n, "%s", g_set.play_quant ? "ON (lines up with the playing deck)" : "OFF"); break;
    case SET_BRAKE: if (g_set.brake_ms) snprintf(b, n, "%d ms", g_set.brake_ms); else snprintf(b, n, "OFF (instant stop)"); break;
    case SET_LEDS: snprintf(b, n, "%s", g_set.midi_leds ? "ON" : "OFF"); break;
    case SET_KBHOT: snprintf(b, n, "%s", g_set.kb_hotkeys ? "ON (F1 shows the keys)" : "OFF (F4 Settings, F1 keys)"); break;
    case SET_MOUSE: snprintf(b, n, "%s", g_set.mouse_decks ? "ON (deck buttons)" : "OFF (controller only)"); break;
    case SET_BPM_RANGE:
        if (!g_set.bpm_range) snprintf(b, n, "AUTO");
        else snprintf(b, n, "%d - %d BPM", 50 + 10 * g_set.bpm_range, 2 * (50 + 10 * g_set.bpm_range));
        break;
    case SET_KEYNOTE: snprintf(b, n, "%s", KEYN_NAMES[g_set.key_notation]); break;
    case SET_FEEDS: snprintf(b, n, "%s", g_set.feeds ? "ON (BPM, samplers, HUD, lights)" : "OFF"); break;
    case SET_SMPVOL: if (g_set.smp_volume > 0) snprintf(b, n, "%d %%", g_set.smp_volume); else snprintf(b, n, "OFF"); break;
    case SET_LIMITER: snprintf(b, n, "%s", g_set.limiter ? "ON" : "OFF (soft clip)"); break;
    case SET_KEYENG: snprintf(b, n, "%s", g_set.key_classic ? "CLASSIC" : g_eng.deck[0].kr && g_eng.deck[1].kr ? "RUBBER BAND" : "CLASSIC (no Rubber Band)"); break;
    case SET_EFFECTS: case SET_MAPPING: case SET_AUDIO: case SET_CREDITS: snprintf(b, n, "OPEN"); break;
    default: b[0] = 0;
    }
}

static int step(const int *v, int nv, int cur, int dir) {
    int k = 0;                                   /* nearest allowed value */
    for (int i = 0; i < nv; i++) if (abs(v[i] - cur) < abs(v[k] - cur)) k = i;
    k += dir; if (k < 0) k = 0; if (k >= nv) k = nv - 1;
    return v[k];
}

/* push settings into the engine and UI */
static void apply(int which) {
    ui_apply_skin(g_set.skin);
    g_eng.hpf_hz = (float)g_set.hpf_hz;
    g_eng.master_gain = powf(10.f, g_set.headroom_db / 20.f);
    g_eng.limiter = g_set.limiter;                /* the audio thread crossfades to it, no click */
    g_eng.key_classic = g_set.key_classic;        /* the audio thread crossfades to it, no click */
    g_eng.quantize = g_set.quantize;
    g_eng.xcurve = g_set.xcurve;
    for (int k = 0; k < 2; k++) for (int s = 0; s < 2; s++) g_eng.fx_type[k][s] = g_set.fx[k][s];
    g_eng.play_quant = g_set.play_quant;
    g_eng.bfx_tails = g_set.bfx_tails;
    if (which < 0) { bfx_set_type(g_set.bfx_effect); bfx_set_beat(g_set.bfx_beat); }   /* at start: the Beat FX start values */
    g_eng.brake_ms = g_set.brake_ms;
    g_smp_gain = g_set.smp_volume / 100.f;        /* the sampler ramps to it, no click */
    midiout_enable(g_set.midi_leds);
    feeds_enable(g_set.feeds, now_seconds());     /* off at every start: switched on in Settings when wanted */
    atomic_store(&g_bpm_lo, g_set.bpm_range ? 50 + 10 * g_set.bpm_range : 0);
    g_eng.out_mode = g_set.out_mode; g_eng.master_mono = g_set.master_mono;
    g_eng.cue_mix = g_set.cue_mix / 100.f; g_eng.cue_level = g_set.cue_level / 100.f; g_eng.hp_auto = g_set.hp_auto;
    for (int k = 0; k < 2; k++) {
        Deck *d = &g_eng.deck[k];
        d->range = g_set.range_pct / 100.0;
        if (d->tempo > d->range) d->tempo = d->range;
        if (d->tempo < -d->range) d->tempo = -d->range;
        if (which == 4 || which < 0) { engine_lock(); d->keylock = g_set.keylock_default; d->ws_active = 0; engine_unlock(); }
    }
    if (which == 8 || which < 0) g_ui.zoom = (float)g_set.zoom_default;
}

void settings_change(int i, int dir) {
    switch (i) {
    case 0: g_set.skin = (g_set.skin + dir + NSKINS) % NSKINS; break;
    case 1: g_set.fps = step(FPS_V, N(FPS_V), g_set.fps, dir); break;
    case 2: g_set.hpf_hz = step(HPF_V, N(HPF_V), g_set.hpf_hz, dir); break;
    case 3: g_set.headroom_db = step(HEAD_V, N(HEAD_V), g_set.headroom_db, -dir); break;
    case 4: g_set.keylock_default = !g_set.keylock_default; break;
    case 5: g_set.range_pct = step(RANGE_V, N(RANGE_V), g_set.range_pct, dir); break;
    case 6: g_set.quantize = !g_set.quantize; break;
    case 7: g_set.show_stats = !g_set.show_stats; break;
    case 8: g_set.zoom_default = step(ZOOM_V, N(ZOOM_V), g_set.zoom_default, dir); break;
    case 9: g_set.xcurve = (g_set.xcurve + dir + NXCURVES) % NXCURVES; break;
    case SET_PLAYQ: g_set.play_quant = !g_set.play_quant; break;
    case SET_BRAKE: g_set.brake_ms = step(BRAKE_V, N(BRAKE_V), g_set.brake_ms, dir); break;
    case SET_LEDS: g_set.midi_leds = !g_set.midi_leds; break;
    case SET_KBHOT: g_set.kb_hotkeys = !g_set.kb_hotkeys; break;
    case SET_MOUSE: {
        g_set.mouse_decks = !g_set.mouse_decks;
        int n = g_set.mouse_decks ? 0 : mapping_pickup_count();   /* they keep waiting: clearing them would jump */
        if (n) { ui_toast("%d control%s wait%s for your controller", n, n > 1 ? "s" : "", n > 1 ? "" : "s"); od2_log("settings: mouse control off, %d control(s) still wait for the pickup", n); }
        break;
    }
    case SET_BPM_RANGE: g_set.bpm_range = (g_set.bpm_range + dir + NBPMRANGES) % NBPMRANGES; g_ui.reanalyse = 1; break;
    case SET_KEYNOTE: g_set.key_notation = (g_set.key_notation + dir + NKEYNOTES) % NKEYNOTES; break;
    case SET_FEEDS: g_set.feeds = !g_set.feeds; break;
    case SET_LIMITER: g_set.limiter = !g_set.limiter; break;
    case SET_KEYENG: g_set.key_classic = !g_set.key_classic; break;
    case SET_SMPVOL: {                            /* next 5 % step; above 150 (the knob) left goes to 150 */
        int c = g_set.smp_volume;
        if (dir > 0 && c >= SMPVOL_MAX) return;
        int v = dir > 0 ? (c / 5 + 1) * 5 : ((c + 4) / 5 - 1) * 5;
        g_set.smp_volume = v < 0 ? 0 : v > SMPVOL_MAX ? SMPVOL_MAX : v;
        g_smp_gain = g_set.smp_volume / 100.f;
        g_dirty = 1;                              /* saved at quit even if Settings is still open */
        return;
    }
    case SET_EFFECTS: case SET_MAPPING: case SET_AUDIO: case SET_CREDITS:
        g_ui.sub = i == SET_MAPPING ? 1 : i == SET_AUDIO ? 2 : i == SET_CREDITS ? 3 : 4;
        g_ui.sub_sel = 0; g_ui.sub_scroll = 0; g_ui.map_confirm = 0; return;
    }
    apply(i);
}

void settings_smp_knob(float x) {
    g_smp_gain = x * 2.f;                         /* 0..2, centre = unity */
    g_set.smp_volume = (int)lroundf(x * 200.f);
    g_dirty = 1;
}
int settings_take_dirty(void) { int d = g_dirty; g_dirty = 0; return d; }

/* settings.conf feed_port_* keys, in PLAT_FEEDS slot order (bpm, samplers, hud, lights) */
static const char *FEED_KEY[4] = { "feed_port_bpm", "feed_port_samplers", "feed_port_hud", "feed_port_lights" };
/* "KEY = value" (spaces around = optional): the value, trimmed into dst; 0 if the line is another key */
static int conf_str(const char *line, const char *key, char *dst, size_t n) {
    size_t k = strlen(key);
    if (strncmp(line, key, k)) return 0;
    const char *p = line + k;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '=') return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    size_t l = strlen(p);
    while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\t')) l--;
    char tmp[1100];
    if (l >= sizeof tmp) l = sizeof tmp - 1;
    memcpy(tmp, p, l); tmp[l] = 0;
    str_copy(dst, n, tmp);                            /* bounded (63 bytes), never cuts a UTF-8 character */
    return 1;
}

void settings_load(const char *data_dir) {
    snprintf(g_path, sizeof g_path, "%s/settings.conf", data_dir);
    const char *e = getenv("OD2_FPS");
    if (e && *e) g_set.fps = atoi(e) >= 45 ? 60 : 30;
    g_set.bfx_effect = FX_ECHO; g_set.bfx_beat = 1; g_set.bfx_tails = 1;   /* Beat FX: ECHO 1/2, tails on */
    g_set.smp_volume = 100;                           /* sampler volume: unity */
    g_set.limiter = 1;                                /* limiter: on, also for a settings.conf without the key */
    g_set.kb_hotkeys = 1;                             /* keyboard hotkeys: on, so a computer without a controller can play */
    g_set.mouse_decks = 1;                            /* the decks by mouse: on, for a new user setting up */
    g_set.skin = SKIN_REDWAVE;                        /* new users: Redwave's own look (a saved skin line wins) */
#if defined(__linux__) && defined(__aarch64__)
    g_set.key_classic = 1;                            /* handhelds: too slow for the shifter */
#endif
    FILE *f = fopen(g_path, "r");
    if (f) {
        char line[1200];
        while (fgets(line, sizeof line, f)) {
            char k[64]; int v;
            line[strcspn(line, "\r\n")] = 0;
            if (!strncmp(line, "out_dev = ", 10)) { snprintf(g_set.out_dev, sizeof g_set.out_dev, "%s", line + 10); continue; }
            if (!strncmp(line, "cue_dev = ", 10)) { snprintf(g_set.cue_dev, sizeof g_set.cue_dev, "%s", line + 10); continue; }
            { int hit = 0; for (int p = 0; p < 4 && !hit; p++) hit = conf_str(line, FEED_KEY[p], g_set.feed_port[p], sizeof g_set.feed_port[p]);
              if (hit) continue; }
            if (conf_str(line, "ratings_file", g_set.ratings_file, sizeof g_set.ratings_file)) continue;
            if (!strncmp(line, "midi_ignore = ", 14)) { str_copy(g_set.midi_ignore, sizeof g_set.midi_ignore, line + 14); continue; }
            if (!strncmp(line, "helper_source = ", 16)) { str_copy(g_set.helper_source, sizeof g_set.helper_source, line + 16); continue; }
            if (!strncmp(line, "helper_sort = ", 14)) {
                static const char *SK[] = { "none", "artist", "title", "bpm", "key", "length", "rating" };
                for (int i = 0; i < 7; i++) if (!strcmp(line + 14, SK[i])) g_set.helper_sort = i;
                continue;
            }
            if (!strncmp(line, "key_notation = ", 15)) {   /* camelot (default) / musical / openkey */
                for (int i = 0; i < NKEYNOTES; i++) if (!strcmp(line + 15, KN_CONF[i])) g_set.key_notation = i;
                continue;
            }
            if (!strncmp(line, "key_engine = ", 13)) { g_set.key_classic = !strcmp(line + 13, "classic"); continue; }   /* (missing: the default) */
            if (sscanf(line, " %63[a-z_] = %d", k, &v) != 2) continue;
            if (!strcmp(k, "skin")) g_set.skin = v < 0 || v >= NSKINS ? 0 : v;
            else if (!strcmp(k, "fps")) g_set.fps = v >= 45 ? 60 : 30;
            else if (!strcmp(k, "hpf_hz")) g_set.hpf_hz = step(HPF_V, N(HPF_V), v, 0);
            else if (!strcmp(k, "headroom_db")) g_set.headroom_db = step(HEAD_V, N(HEAD_V), v, 0);
            else if (!strcmp(k, "keylock_default")) g_set.keylock_default = !!v;
            else if (!strcmp(k, "range_pct")) g_set.range_pct = step(RANGE_V, N(RANGE_V), v, 0);
            else if (!strcmp(k, "quantize")) g_set.quantize = !!v;
            else if (!strcmp(k, "show_stats")) g_set.show_stats = !!v;
            else if (!strcmp(k, "zoom_default")) g_set.zoom_default = step(ZOOM_V, N(ZOOM_V), v, 0);
            else if (!strcmp(k, "xcurve")) g_set.xcurve = v < 0 || v >= NXCURVES ? 0 : v;
            else if (!strncmp(k, "fx_", 3) && strlen(k) == 5 && (k[3] == 'a' || k[3] == 'b') && (k[4] == 'u' || k[4] == 'd'))
                g_set.fx[k[3] == 'b'][k[4] == 'd'] = v < 0 || v >= NFX ? 0 : v;
            else if (!strcmp(k, "play_quant")) g_set.play_quant = !!v;
            else if (!strcmp(k, "bfx_effect")) g_set.bfx_effect = bfx_index(v) >= 0 ? v : FX_ECHO;
            else if (!strcmp(k, "bfx_beat")) g_set.bfx_beat = v >= 0 && v < NBFX_BEATS ? v : 1;
            else if (!strcmp(k, "bfx_tails")) g_set.bfx_tails = v != 0;
            else if (!strcmp(k, "smp_volume")) g_set.smp_volume = v < 0 ? 0 : v > 200 ? 200 : v;
            else if (!strcmp(k, "limiter")) g_set.limiter = v != 0;
            else if (!strcmp(k, "bpm_range")) g_set.bpm_range = v >= 0 && v < NBPMRANGES ? v : 0;
            else if (!strcmp(k, "out_mode")) g_set.out_mode = v < 0 || v >= NOUTMODES ? 0 : v;
            else if (!strcmp(k, "master_mono")) g_set.master_mono = !!v;
            else if (!strcmp(k, "cue_mix")) g_set.cue_mix = v < 0 ? 0 : v > 100 ? 100 : v;
            else if (!strcmp(k, "cue_level")) g_set.cue_level = v < 0 ? 0 : v > 100 ? 100 : v;
            else if (!strcmp(k, "hp_auto_master")) g_set.hp_auto = v != 0;
            else if (!strcmp(k, "brake_ms")) g_set.brake_ms = v < 0 ? 0 : v > 5000 ? 5000 : v;
            else if (!strcmp(k, "midi_leds")) g_set.midi_leds = v != 0;
            else if (!strcmp(k, "kb_hotkeys")) g_set.kb_hotkeys = v != 0;
            else if (!strcmp(k, "mouse_decks")) g_set.mouse_decks = v != 0;
            else if (!strcmp(k, "helper")) g_set.helper = v != 0;
            else if (!strcmp(k, "helper_x")) g_set.helper_x = v;
            else if (!strcmp(k, "helper_y")) g_set.helper_y = v;
            else if (!strcmp(k, "helper_w")) g_set.helper_w = v < 0 ? 0 : v;
            else if (!strcmp(k, "helper_h")) g_set.helper_h = v < 0 ? 0 : v;
            else if (!strcmp(k, "helper_top")) g_set.helper_top = v != 0;
            else if (!strcmp(k, "win_x")) g_set.win_x = v;
            else if (!strcmp(k, "win_y")) g_set.win_y = v;
            else if (!strcmp(k, "win_w")) g_set.win_w = v < 0 ? 0 : v;
            else if (!strcmp(k, "win_h")) g_set.win_h = v < 0 ? 0 : v;
            else if (!strcmp(k, "helper_sort_desc")) g_set.helper_sort_desc = v != 0;
            else if (!strcmp(k, "helper_sidebar")) g_set.helper_sidebar = v != 0;
            else if (!strcmp(k, "helper_sidebar_w")) g_set.helper_sidebar_w = v < 80 ? 80 : v > 600 ? 600 : v;
        }
        fclose(f);
        od2_log("settings: loaded %s", g_path);
    }
    plat_midi_set_ignore(g_set.midi_ignore);
    ratings_set_file(g_set.ratings_file);             /* read by ratings_poll() on the main thread */
    {                                                 /* before the first MIDI poll: the feed ports are refused as input / lights */
        const char *fp[PLAT_FEEDS];
        for (int p = 0; p < PLAT_FEEDS; p++) fp[p] = g_set.feed_port[p];
        plat_midi_set_feed_ports(fp);
        od2_log("settings: feed ports \"%s\", \"%s\", \"%s\", \"%s\"", plat_midi_feed_name(0), plat_midi_feed_name(1),
                plat_midi_feed_name(2), plat_midi_feed_name(3));
    }
    apply(-1);
}

void settings_save(void) {
    if (!g_path[0]) return;
    FILE *f = fopen(g_path, "w");
    if (!f) { od2_log("settings: cannot write %s", g_path); return; }
    fprintf(f, "# decks4all settings (edit in the app: BROWSE, then R2)\n");
    fprintf(f, "skin = %d\nfps = %d\nhpf_hz = %d\nheadroom_db = %d\nkeylock_default = %d\n"
               "range_pct = %d\nquantize = %d\nshow_stats = %d\nzoom_default = %d\nxcurve = %d\n",
            g_set.skin, g_set.fps, g_set.hpf_hz, g_set.headroom_db, g_set.keylock_default,
            g_set.range_pct, g_set.quantize, g_set.show_stats, g_set.zoom_default, g_set.xcurve);
    fprintf(f, "fx_au = %d\nfx_ad = %d\nfx_bu = %d\nfx_bd = %d\n", g_set.fx[0][0], g_set.fx[0][1], g_set.fx[1][0], g_set.fx[1][1]);
    fprintf(f, "# fx: 0 off 1 low-pass 2 high-pass 3 echo 4 reverb 5 roll 6 gate 7 crush 8 flanger 9 noise\n");
    fprintf(f, "play_quant = %d\n", g_set.play_quant);
    fprintf(f, "# Beat FX at start: bfx_effect as fx above (3-9), bfx_beat 0 1/4 1 1/2 2 3/4 3 1 4 2 5 4; bfx_tails: echo / reverb ring out\n");
    fprintf(f, "bfx_effect = %d\nbfx_beat = %d\nbfx_tails = %d\n", g_set.bfx_effect, g_set.bfx_beat, g_set.bfx_tails);
    fprintf(f, "bpm_range = %d\n", g_set.bpm_range);
    fprintf(f, "brake_ms = %d\n", g_set.brake_ms);
    fprintf(f, "# smp_volume: sampler volume in percent, 0 = off, 100 = unity (Settings 0-150, the SMP_GAIN knob up to 200)\n");
    fprintf(f, "smp_volume = %d\n", g_set.smp_volume);
    fprintf(f, "# limiter: on the master and the headphones, 1 = on (peaks stop at -1 dBFS), 0 = off (soft clip)\n");
    fprintf(f, "limiter = %d\n", g_set.limiter);
    fprintf(f, "# key_engine: key lock and key shift by rubberband (Rubber Band Library) or classic (as before)\n");
    fprintf(f, "key_engine = %s\n", g_set.key_classic ? "classic" : "rubberband");
    fprintf(f, "midi_leds = %d\n", g_set.midi_leds);
    fprintf(f, "# kb_hotkeys: the deck window's keyboard hotkeys (F1 shows them), 1 = on, 0 = off (keys only in menus)\n");
    fprintf(f, "kb_hotkeys = %d\n", g_set.kb_hotkeys);
    fprintf(f, "# mouse_decks: the deck window's buttons and mouse mixer, 1 = on, 0 = off (only the Library and Settings icons)\n");
    fprintf(f, "mouse_decks = %d\n", g_set.mouse_decks);
    fprintf(f, "key_notation = %s\n", KN_CONF[g_set.key_notation >= 0 && g_set.key_notation < NKEYNOTES ? g_set.key_notation : 0]);
    fprintf(f, "out_mode = %d\nmaster_mono = %d\ncue_mix = %d\ncue_level = %d\nhp_auto_master = %d\n", g_set.out_mode, g_set.master_mono, g_set.cue_mix, g_set.cue_level, g_set.hp_auto);
    fprintf(f, "out_dev = %s\ncue_dev = %s\n", g_set.out_dev, g_set.cue_dev);
    fprintf(f, "# midi_ignore: MIDI ports never picked as the controller and never sent lights,\n"
               "# parts of their names separated by ; (max 16, any case), e.g. midi_ignore = My Lights;Drum Pads\n");
    fprintf(f, "midi_ignore = %s\n", g_set.midi_ignore);
    fprintf(f, "# ratings_file: song ratings JSON written by another program (stars in the library; see CONTROLS.md),\n"
               "# read-only, checked every 5 s; empty = off\n");
    fprintf(f, "ratings_file = %s\n", g_set.ratings_file);
    fprintf(f, "# feed_port_*: loopMIDI port names of the stream feeds (Settings > Send stream feeds); a port whose name\n"
               "# contains one (any case) counts. Never used as the controller or for lights. Empty = default. Restart to apply.\n");
    for (int p = 0; p < 4; p++) fprintf(f, "%s = %s\n", FEED_KEY[p], plat_midi_feed_name(p));
    if (g_set.helper_w > 0)                       /* desktop helper window (song list / sampler pads) */
        fprintf(f, "helper = %d\nhelper_x = %d\nhelper_y = %d\nhelper_w = %d\nhelper_h = %d\nhelper_top = %d\n",
                g_set.helper, g_set.helper_x, g_set.helper_y, g_set.helper_w, g_set.helper_h, g_set.helper_top);
    if (g_set.win_w > 0 && g_set.win_h > 0)       /* desktop deck window, as it was last (not fullscreen) */
        fprintf(f, "win_x = %d\nwin_y = %d\nwin_w = %d\nwin_h = %d\n", g_set.win_x, g_set.win_y, g_set.win_w, g_set.win_h);
    {                                             /* its song list: folders or a crate, sort, crate sidebar */
        static const char *SK[] = { "none", "artist", "title", "bpm", "key", "length", "rating" };
        int sk = g_set.helper_sort >= 0 && g_set.helper_sort < 7 ? g_set.helper_sort : 0;
        fprintf(f, "helper_source = %s\nhelper_sort = %s\nhelper_sort_desc = %d\nhelper_sidebar = %d\nhelper_sidebar_w = %d\n",
                g_set.helper_source[0] ? g_set.helper_source : "folders", SK[sk], g_set.helper_sort_desc, g_set.helper_sidebar, g_set.helper_sidebar_w);
    }
    fclose(f);
    od2_log("settings: saved");
}

/* ---- audio routing submenu ------------------------------------------------------
 * Devices come from SDL (PulseAudio / PipeWire sinks on ROCKNIX): the built-in
 * output, a USB DAC or DJ interface on the OTG port, Bluetooth, ... */
static const char *AUD_NAMES[NAUDIO] = {
    "Output mode", "Master output", "Headphone cue output", "Deck A headphone cue",
    "Deck B headphone cue", "Headphone cue / master mix", "Headphone level", "Master channel",
    "Master in headphones when no cue",
};
const char *audio_row_name(int i) { return i >= 0 && i < NAUDIO ? AUD_NAMES[i] : ""; }

static void dev_label(const char *name, char *b, size_t n) {
    if (!name[0]) { snprintf(b, n, "SYSTEM DEFAULT"); return; }
    snprintf(b, n, "%s", name);
}

void audio_row_value(int i, char *b, size_t n) {
    switch (i) {
    case 0: snprintf(b, n, "%s", OUT_MODE_NAMES[g_set.out_mode]); break;
    case 1: dev_label(g_set.out_dev, b, n); break;
    case 2: if (g_set.out_mode != OUT_TWO) snprintf(b, n, "(used in TWO DEVICES mode)"); else dev_label(g_set.cue_dev, b, n); break;
    case 3: case 4: snprintf(b, n, "%s", g_eng.pfl[i - 3] ? "ON" : "OFF"); break;
    case 5: snprintf(b, n, g_set.cue_mix == 0 ? "CUE ONLY" : g_set.cue_mix == 100 ? "MASTER ONLY" : "%d %% master", g_set.cue_mix); break;
    case 6: snprintf(b, n, "%d %%", g_set.cue_level); break;
    case 7: snprintf(b, n, "%s", g_set.master_mono ? "MONO" : "STEREO"); break;
    case 8: snprintf(b, n, "%s", g_set.hp_auto ? "ON" : "OFF"); break;
    default: b[0] = 0;
    }
}

/* step through "system default" and every output SDL can see */
static void cycle_device(char *cur, size_t sz, int dir) {
    int n = SDL_GetNumAudioDevices(0), at = -1;
    for (int k = 0; k < n; k++) { const char *nm = SDL_GetAudioDeviceName(k, 0); if (nm && !strcmp(nm, cur)) at = k; }
    at += dir;
    if (at < -1) at = n - 1;
    if (at >= n) at = -1;
    const char *nm = at >= 0 ? SDL_GetAudioDeviceName(at, 0) : NULL;
    snprintf(cur, sz, "%s", nm ? nm : "");
}

void audio_apply_routing(void) {
    g_eng.out_mode = g_set.out_mode;
    engine_routing_apply(g_set.out_dev, g_set.cue_dev);
}

void audio_row_change(int i, int dir) {
    switch (i) {
    case 0: g_set.out_mode = (g_set.out_mode + dir + NOUTMODES) % NOUTMODES; audio_apply_routing(); break;
    case 1: cycle_device(g_set.out_dev, sizeof g_set.out_dev, dir); audio_apply_routing(); break;
    case 2: if (g_set.out_mode == OUT_TWO) { cycle_device(g_set.cue_dev, sizeof g_set.cue_dev, dir); audio_apply_routing(); } break;
    case 3: case 4: g_eng.pfl[i - 3] = !g_eng.pfl[i - 3]; break;
    case 5: g_set.cue_mix += dir * 10; if (g_set.cue_mix < 0) g_set.cue_mix = 0; if (g_set.cue_mix > 100) g_set.cue_mix = 100; g_eng.cue_mix = g_set.cue_mix / 100.f; break;
    case 6: g_set.cue_level += dir * 5; if (g_set.cue_level < 0) g_set.cue_level = 0; if (g_set.cue_level > 100) g_set.cue_level = 100; g_eng.cue_level = g_set.cue_level / 100.f; break;
    case 7: g_set.master_mono = !g_set.master_mono; g_eng.master_mono = g_set.master_mono; break;
    case 8: g_set.hp_auto = !g_set.hp_auto; g_eng.hp_auto = g_set.hp_auto; break;
    }
}

/* ---- effects submenu --------------------------------------------------------------
 * The two effects of each deck's filter knob (CFX) / stick (rows 0-3, as fx_au / fx_ad /
 * fx_bu / fx_bd), and the Beat FX unit: start effect, start beat, echo / reverb tails.
 * Desktop: the knob's RIGHT is the stick's UP (fx[k][0]). */
const char *effects_row_name(int i) {
    static const char *DESK[4] = { "Deck A filter knob RIGHT", "Deck A filter knob LEFT", "Deck B filter knob RIGHT", "Deck B filter knob LEFT" };
    static const char *HAND[4] = { "Deck A stick UP", "Deck A stick DOWN", "Deck B stick UP", "Deck B stick DOWN" };
    static const char *BFX[3] = { "Beat FX start effect", "Beat FX start beat", "Echo/reverb tails" };
    if (i >= 0 && i < 4) return plat_desktop() ? DESK[i] : HAND[i];
    return i >= 4 && i < NEFFECTS ? BFX[i - 4] : "";
}

void effects_row_value(int i, char *b, size_t n) {
    switch (i) {
    case 0: case 1: case 2: case 3: snprintf(b, n, "%s", FX_NAMES[g_set.fx[i / 2][i % 2]]); break;
    case 4: snprintf(b, n, "%s", FX_NAMES[g_set.bfx_effect]); break;
    case 5: snprintf(b, n, "%s BEAT", BFX_BEAT_NAMES[g_set.bfx_beat]); break;
    case 6: snprintf(b, n, "%s", g_set.bfx_tails ? "ON" : "OFF (stop at once)"); break;
    default: b[0] = 0;
    }
}

void effects_row_change(int i, int dir) {
    switch (i) {
    case 0: case 1: case 2: case 3: {
        int *v = &g_set.fx[i / 2][i % 2]; *v = (*v + dir + NFX) % NFX;
        g_eng.fx_type[i / 2][i % 2] = *v;
        break;
    }
    case 4: {                                         /* also the effect now, so it can be heard */
        int k = bfx_index(g_set.bfx_effect); if (k < 0) k = 0;
        g_set.bfx_effect = BFX_TYPES[((k + dir) % NBFX + NBFX) % NBFX];
        bfx_set_type(g_set.bfx_effect);
        break;
    }
    case 5: g_set.bfx_beat = ((g_set.bfx_beat + dir) % NBFX_BEATS + NBFX_BEATS) % NBFX_BEATS; bfx_set_beat(g_set.bfx_beat); break;
    case 6: g_set.bfx_tails = !g_set.bfx_tails; g_eng.bfx_tails = g_set.bfx_tails; break;
    }
}
