/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* decks4all -- a two-deck DJ player for 720x720 handhelds.
 *
 * Threads:
 *   main      UI, input, rendering (30 fps)
 *   audio     SDL callback: mixes both decks (engine.c)
 *   loader    one per deck load: decode + analyse (track.c)
 *   library   background analysis of the music folder (library.c)
 *
 * Shared-state rules: discrete deck changes (load, cue, play, seek, loop,
 * sync on/off) happen with the audio device locked. Continuous controls
 * (jog, filter, volume, crossfader, tempo) are plain floats/doubles written
 * by the UI and read by the audio thread; aligned loads/stores are atomic
 * on aarch64 and x86_64, and a torn update would only last one block.
 * Decoded PCM is published by the loader through atomic counters.
 */
#ifndef OD2_H
#define OD2_H

#include <SDL2/SDL.h>
#include <math.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>

#define OD2_VERSION "1.3.1"
#define APP_NAME "Redwave"            /* the name people see; data folder, exe and OD2_ names stay decks4all */
#ifdef RW_TEST_BUILD                     /* test builds (-DRW_TEST_BUILD): window titles say so */
#define APP_TITLE APP_NAME " TEST"
#else
#define APP_TITLE APP_NAME
#endif

/* ---- layout ------------------------------------------------------------ */
/* The layout is drawn in logical pixels. 720x720 is the reference: there
 * everything is exactly as designed. Other screens get the same rows
 * stretched to their width, and the waveforms take the spare height
 * (screen_pick() in main.c). */
extern int g_sw, g_sh;
#define SCREEN_W g_sw
#define SCREEN_H g_sh
void screen_pick(int w, int h);

/* ---- PCM storage ------------------------------------------------------- */
/* Decoded audio lives in fixed chunks so the loader can keep appending while
 * the audio thread reads -- no realloc under a reader. Stereo int16 at the
 * output rate: 5.5 min = 58 MB. */
#define CHUNK_SHIFT   16
#define CHUNK_FRAMES  (1 << CHUNK_SHIFT)          /* 65536 frames */
#define CHUNK_MASK    (CHUNK_FRAMES - 1)
#define MAX_CHUNKS    2048                         /* ~50 min @ 44.1 kHz */

/* ---- analysis ---------------------------------------------------------- */
#define WAVE_CPS      150.0   /* waveform columns per second */
#define ENV_RATE      100.0   /* onset envelope rate, Hz */
#define FINE_RATE     1000.0  /* fine low-band envelope, Hz (beat refine) */
#define MAX_WAVE_COLS ((int)(WAVE_CPS * 60 * 50))

enum { BAND_LOW, BAND_MID, BAND_HIGH, NBANDS };

typedef struct Track {
    char     path[1024];
    char     title[256];
    char     artist[256];
    char     key[16];                   /* the tag's TKEY text, as written */
    _Atomic int key_id;                 /* musical key 1-24 (keys.c), 0 unknown: tag, else Mixxx import, else detected */
    _Atomic int key_src;                /* KEYSRC_* */
    int      key_need;                  /* set before the loader starts: detect the key while decoding */

    int      rate;                      /* == engine output rate */
    int16_t *chunk[MAX_CHUNKS];
    _Atomic int64_t frames_ready;       /* decoded, readable */
    _Atomic int     decode_state;       /* 0 running, 1 done, -1 failed */
    int64_t  total_frames;              /* valid once decode_state == 1 */

    uint8_t *wave;                      /* NBANDS bytes per column */
    _Atomic int wave_cols;              /* columns published */

    _Atomic int analysed;               /* bpm / grid valid */
    double   bpm;                       /* native tempo */
    double   first_beat;                /* seconds: a beat on the grid */
    double   audio_start;               /* seconds: first audible sound */
    double   default_cue;               /* seconds */
    float    wave_gain;                 /* display normalisation */

    /* cue points kept in <cache>/<hash>.cues (UI thread only), seconds, -1 = none */
    double   hotcue[8];
    double   saved_cue;

    _Atomic int cancel;
    SDL_Thread *thread;
    _Atomic int refs;                   /* freed when it drops to 0 */
} Track;

/* ---- streaming analyser (analysis.c) ----------------------------------- */
typedef struct Analyzer Analyzer;
Analyzer *analyzer_new(int rate, Track *publish_to);   /* publish_to may be NULL */
void      analyzer_feed(Analyzer *a, const int16_t *stereo, int frames);
/* Finish: tempo, grid, cue. Returns 0 on success. Waveform written to out_wave
 * (malloc'd, NBANDS*ncols) when out_wave != NULL. */
typedef struct {
    double bpm, first_beat, audio_start, default_cue, duration;
    float  wave_gain;
    uint8_t *wave; int wave_cols;
    double confidence;
    int    user_grid;             /* bpm / first_beat come from the grid editor */
    int    key, key_done;         /* detected key 1-24 (0 none found); key_done: detection ran (the cache has a key) */
    double key_conf;
} AnalysisResult;
int       analyzer_finish(Analyzer *a, AnalysisResult *r);
int       analyzer_tempo_near(Analyzer *a, double hint, double span, double *bpm, double *clarity, double *conf, double *phase);   /* TAP BPM */
int       analyzer_beat_pull(const Analyzer *a, double per, double from, double to, double *t0);   /* TAP BPM: beats onto the attacks */
void      analyzer_want_attacks(Analyzer *a);   /* TAP BPM, before the first feed: keep the 1 ms > 3 kHz energy too */
int       analyzer_attack_peaks(const Analyzer *a, double per, double from, double to, double *ph, double *sc, int max);   /* TAP BPM: the beat's attack from the audio alone */
void      analyzer_free(Analyzer *a);
void      analyzer_want_key(Analyzer *a, int on);   /* before the first feed: detect the key from the same stream */
/* key detection on its own (analysis.c): chroma of the whole track -> 24 key profiles */
typedef struct KeyDet KeyDet;
KeyDet   *keydet_new(int rate);
void      keydet_feed(KeyDet *k, const int16_t *stereo, int frames);
int       keydet_finish(KeyDet *k, double *confidence);  /* key 1-24, 0 none */
void      keydet_free(KeyDet *k);
void      keydet_dump(const KeyDet *k, FILE *f);          /* research (keytest) */

/* ---- decoding (track.c) ------------------------------------------------ */
typedef struct Decoder Decoder;
Decoder *decoder_open(const char *path, int out_rate);
const char *decoder_error(void);                 /* why the last decoder_open() on this thread failed, "" if unknown */
/* Windows Media Foundation (mfdec.c, Windows only): .mp4 .m4a .aac .webm .opus .ogg .wma, and the
 * fallback when a dr_* decoder fails. Native channels, int16, the file's rate. Loader threads only. */
typedef struct MfDec MfDec;
MfDec *mfdec_open(const char *path, int *ch, int *rate, char *why, size_t wn);
int    mfdec_read(MfDec *m, int16_t *out, int max_frames);
void   mfdec_close(MfDec *m);
/* Reads up to max frames of stereo int16 at out_rate. Returns frames read,
 * 0 at end, -1 on error. */
int      decoder_read(Decoder *d, int16_t *out, int max);
void     decoder_close(Decoder *d);
int      is_audio_file(const char *name);
void     read_tags(const char *path, char *title, size_t tn, char *artist, size_t an, char *key, size_t kn);
void     tags_from_filename(const char *path, char *title, size_t tn, char *artist, size_t an);   /* no file access */

Track   *track_load(const char *path, int rate, const char *cache_dir);   /* async */
Track   *track_load_named(const char *path, int rate, const char *cache_dir, const char *artist, const char *title);   /* a list's names */
void     track_retain(Track *t);
void     track_release(Track *t);

/* a run of frames as floats, silence where there is no track (yet); engine.c */
void track_read_stereo(const Track *t, int64_t start, int n, float *out);
static inline float track_sample(const Track *t, int64_t frame, int ch) {
    if (frame < 0) return 0.f;
    int64_t ready = atomic_load_explicit(&((Track *)t)->frames_ready, memory_order_acquire);
    if (frame >= ready) return 0.f;
    const int16_t *c = t->chunk[frame >> CHUNK_SHIFT];
    return c[((frame & CHUNK_MASK) << 1) + ch] * (1.0f / 32768.0f);
}

/* ---- cache (track.c) --------------------------------------------------- */
int  cache_load(const char *cache_dir, const char *path, AnalysisResult *r);   /* applies a grid override */
int  cache_load_raw(const char *cache_dir, const char *path, AnalysisResult *r);
int  cache_load_info(const char *cache_dir, const char *path, AnalysisResult *r);   /* header + grid override, no waveform */
void cache_save(const char *cache_dir, const char *path, const AnalysisResult *r);
void cache_set_key(const char *cache_dir, const char *path, int key);   /* adds / replaces the key of a cache file */
/* grid editor overrides: <cache>/<hash>.grid, kept apart from the analysis
 * cache so re-analysis never overwrites a hand-made grid */
int  grid_override_load(const char *cache_dir, const char *path, double *bpm, double *first_beat);
void grid_override_save(const char *cache_dir, const char *path, double bpm, double first_beat);
void grid_override_clear(const char *cache_dir, const char *path);
/* hot cues + main cue: <cache>/<hash>.cues, loaded by track_load(), saved on change */
void cues_save(const Track *t);
const char *track_cache_dir(void);                 /* the cache folder tracks load from */

/* ---- DSP pieces (engine.c) --------------------------------------------- */
typedef struct { float ic1[2], ic2[2]; float cut, cur_cut; int mode; } Svf;

#define WS_N   1024
#define WS_HS  512
#define WS_TOL 384
typedef struct {
    float  tail[WS_HS * 2];       /* overlap from the previous grain */
    float  out[WS_HS * 2];
    int    out_avail, out_read;
    double in_pos;                /* nominal input position, frames */
    double prev_start;            /* start of the previous grain (whole frames unless the key is shifted) */
    int    primed;
    /* what is heard (Deck.pos): output sample k of the current step blends the grain read from
     * prev_start (= this step's grain, at cur_pitch source frames per output frame) with the
     * one before it (pp_start, pp_pitch); the search moves a grain up to WS_TOL from nominal */
    double cur_pitch, pp_start, pp_pitch;
    int    first;                 /* this step's output is a lone first grain (no overlap) */
    double off_s;                 /* heard minus nominal, smoothed (~0.5 s): what Deck.pos carries */
} Wsola;

/* ---- stick FX (fx.c) ---------------------------------------------------- */
enum { FX_OFF, FX_LPF, FX_HPF, FX_ECHO, FX_REVERB, FX_ROLL, FX_GATE, FX_CRUSH, FX_FLANGER, FX_NOISE, NFX };
extern const char *FX_NAMES[NFX], *FX_SHORT[NFX];
#define FL_MAX 1024
typedef struct FxSlot {
    int    type;                  /* effect the state belongs to */
    float  amt, peak, tail, send;
    int    clear_pos;             /* lazy echo-buffer clear, -1 when done */
    float  f_ic[2][2][2], f_cut, f_fade;                 /* filters */
    float *eb; int ew; float ed, elp[2];                 /* echo */
    float  ed_old, exf, e_div, e_pend, target; int e_cnt;
    float *rb; int rc_len[4], rc_pos[4], ra_len[2][2], ra_pos[2][2]; float rc_lp[4];   /* reverb */
    float *ro; int r_state, r_len, r_pos, r_cap; float r_div, r_xf, r_last[2]; double r_slot;  /* roll */
    double g_ph; float g_env;                            /* gate */
    float  c_hold[2], c_ph;                              /* crush */
    float  fl[2][FL_MAX]; int fw; double lfo;            /* flanger */
    uint32_t rng; float n_ic[2];                         /* noise */
    int    eb_max, ro_max;        /* echo / roll buffer length, frames */
    float  div_fix;               /* Beat FX: the beat division from the BEAT buttons (0: from the amount, stick FX) */
    int    bx_mode, bx_type, bx_clr;                     /* Beat FX: state, the effect running, lazy echo clear (-1 done) */
    float  bx_g, bx_mix, bx_tail, bx_quiet;              /* on / off fade, smoothed depth, tail time left, quiet time */
    double bx_energy;                                    /* tests: sum of the squared effect signal (wet - dry) */
} FxSlot;
void  fx_init(FxSlot *s, int rate);
void  fx_process(FxSlot *s, int type, float amount, float *buf, int n, double bpm, double phase0, int rate);
float fx_filter_hz(int type, float amount);
float fx_division(float amount);

/* ---- Beat FX (fx.c): one effect unit for deck A, deck B or both ----------- */
#define NBFX 7                    /* ECHO REVERB ROLL GATE CRUSH FLANGER NOISE */
#define NBFX_BEATS 6              /* 1/4 1/2 3/4 1 2 4 */
extern const int   BFX_TYPES[NBFX];
extern const float BFX_BEATS[NBFX_BEATS];
extern const char *BFX_BEAT_NAMES[NBFX_BEATS];
void fx_init_beat(FxSlot *s, int rate);              /* bigger echo / roll buffers (4 beats at slow tempos) */
/* audio thread: active = on and routed here; cut = RELEASE FX (no tail); tails = echo / reverb ring out after OFF;
 * div in beats; depth 0..1 (smoothed here) */
void fx_beat_process(FxSlot *s, int type, int active, int cut, int tails, float div, float depth,
                     float lv0, float lv1, float *buf, int n, double bpm, double phase0, int rate);
/* lv0 .. lv1: the deck's level over the block (fader x crossfader x loaded); only NOISE, which
 * adds sound of its own, is scaled by it -- the others work on the already faded signal */
int  fx_beat_busy(const FxSlot *s);                  /* sounding (on, tail or fading) */
void fx_beat_idle(FxSlot *s);                        /* audio thread, while not busy: lazy buffer clear */
/* main thread */
int  bfx_index(int type);                            /* position in BFX_TYPES, -1 */
void bfx_select(int dir);                            /* FX SELECT (+1) / SHIFT + FX SELECT (-1), wraps */
void bfx_beat(int dir);                              /* BEAT RIGHT (+1, longer) / LEFT (-1), wraps */
void bfx_set_type(int type);
void bfx_set_beat(int i);
void bfx_toggle(void);                               /* ON / OFF */
void bfx_release(void);                              /* RELEASE FX: off now, no tail */
void bfx_level(float x);                             /* LEVEL / DEPTH 0..1 */
void bfx_channel(int k, int on);                     /* the controller's channel switch: deck k's flag (k 2: a 1&2 note) */
void bfx_route(int mask);                            /* 1 A, 2 B, 3 both */
void bfx_tick(double now);                           /* main loop: the channel switch's toast, once it settles */
void bfx_midi_log(int st, int d1, int d2);           /* log.txt: raw Beat FX section messages (hardware check) */
const char *bfx_route_name(int mask);                /* "A", "B", "A+B" */

/* ---- decks & mixer (engine.c) ------------------------------------------ */
typedef struct Deck {
    int     id;                   /* 0 = A, 1 = B */
    Track  *track;
    int     load_seq;             /* bumped by deck_load (UI thread), for the now-playing feed */

    double  pos;                  /* frames */
    int     playing;
    double  tempo;                /* pitch fraction, e.g. 0.025 = +2.5 % */
    double  range;                /* 0.08, 0.16, 0.50 */
    int     keylock;
    int     key_shift;            /* semitones -12..12 (UI writes under engine_lock; 0 on load) */
    int     ks_path;              /* audio: key lock off and shifted since the deck started: stays on WSOLA (see deck_render) */
    int     ks_still;             /* audio: key lock off, standing still on the WSOLA path: silent; fade in when it moves again */

    float   jog;                  /* stick, -1..1 */
    _Atomic int spin_req;         /* UI: bump to start a backspin (playing decks only) */
    int     spin_seen, spin;      /* audio thread: last request handled, spin running */
    float   spin_t, spin_v0;      /* seconds into the spin, speed it started from */
    /* vinyl brake (PLAY on a playing deck): the speed falls to 0, then the deck
     * pauses. Started / cancelled by the UI under engine_lock(), run by the
     * audio thread; playing stays 1 until the deck has actually stopped */
    int     brake;                /* running */
    float   brake_t, brake_len;   /* seconds into it, its length */
    double  brake_v0;             /* speed it started from */
    float   brake_gain;           /* audio: fade gain at the end of the last brake block */
    int     brake_cut;            /* PLAY cancelled the brake: the next block joins on smoothly */
    float   filter;               /* net stick FX for display / idle checks: fx_amt[0] - fx_amt[1] */
    float   fx_amt[2];            /* stick FX amounts 0..1: [0] the UP effect, [1] the DOWN effect
                                     (independent, so one can be locked while the other is played) */
    float   volume;               /* channel fader 0..1 */
    float   trim;                 /* TRIM knob 0..1: 0 silent, 0.06 = -10.6 dB, 0.5 = 0 dB, 1 = +12 dB (UI writes) */
    float   trim_g;               /* smoothed trim gain (audio thread) */

    /* MIDI jog wheel: the UI adds wheel ticks, the audio thread takes them */
    _Atomic int mj_ticks;
    _Atomic int mj_msgs;          /* jog diagnostics: wheel messages behind mj_ticks */
    int     mj_touch;             /* top platter touched (UI writes) */
    int     mj_follow;            /* audio: platter mode, the playhead follows mj_target */
    double  mj_target;            /* frames */
    double  mj_speed;             /* audio: platter speed (inertia) */
    float   mj_vel;               /* audio: wheel speed for the nudge, ticks/s */
    float   mj_gain;              /* audio: platter gain of the last block */
    int     mj_was;               /* audio: last block was in platter mode */
    float   mj_last[2], mj_dc[2]; /* audio: last output sample, fading offset after a mode switch */
    float   mj_last2[2];          /* audio: the sample before it (the carry continues the slope) */
    int     mj_touch_was;         /* audio: mj_touch in the last block (release edge) */
    int     mj_coast;             /* audio: released after a flick: coasting back to play speed (playing) or to a stop (paused) */
    int     mj_coast_p;           /* audio: the coast is a paused deck's (toward 0, the deck stays paused) */
    double  mj_coast_t, mj_coast_v0;   /* audio: seconds since the release, speed at the release */
    double  mj_idle;              /* audio: seconds in platter mode with no touch and no ticks (safety cap) */
    int     mj_hist[16], mj_hist_i;    /* audio: wheel ticks per 5 ms bucket, current bucket */
    int     mj_hist_m[16];        /* audio: wheel messages per bucket (jog diagnostics) */
    double  mj_hist_t;            /* audio: seconds into the current bucket */

    double  cue;                  /* frames */
    int     cue_preview;          /* playing only while CUE (or a hot cue pad) is held */
    int     hc_preview;           /* main thread: hot cue pad i+1 whose hold started cue_preview, 0 = CUE / none.
                                   * May be stale after the audio thread ends a preview (end of track, brake):
                                   * readers always check cue_preview too. */

    int     loop_on;
    double  loop_start, loop_end; /* frames */
    float   loop_beats;           /* length chosen for the next loop */

    int     sync;
    int     play_align;           /* PLAY started this stopped deck: the audio thread lines its beat up with the
                                   * playing deck once, at the sub-block where it starts (Settings > Play button quantization) */
    _Atomic int pq_seq;           /* bumped by each such alignment (test builds log it): */
    float   pq_ms, pq_pl, pq_pd;  /*   shift in ms, the lead's and this deck's beat phase (0..1) before it */
    float   pq_wait;              /*   ms of silence before the track starts (pre), 0 = none */
    int     pq_sync;
    double  pre;                  /* PLAY lined up to before the start of the file: frames still to go until 0:00, in
                                   * silence. The deck is playing, pos stays 0 (its beat phase counts pre). 0 = none */
    double  pll;                  /* phase-lock rate correction */
    float   phase_err;            /* beats, for the meter */

    /* dsp state, audio thread only */
    Svf     svf;
    Wsola   ws;
    int     ws_active;
    struct KeyRb *kr;             /* Redwave: key engine RUBBER BAND (keyrb.h), allocated at start; NULL = CLASSIC only */
    double  ws_heard, ws_pos_out; /* the last WSOLA block: what was heard, and the (smoothed) pos it reported */
    int     ws_heard_set;         /* ... for the first block after it: continue from what was heard */
    float   vu;                   /* peak since the UI last read it */
    float   declick;              /* short fade after a jump */
    double  cur_speed;            /* source frames per output frame, 0 when still */

    FxSlot  fx[2];                /* 0 stick up, 1 stick down */
    FxSlot  bfx;                  /* Beat FX, when routed to this deck (after the channel fader) */
    int     bfx_cut_seen;         /* audio: last RELEASE FX handled */
    float   bfx_live;             /* audio: 0..1 ramp, 1 while a track is loaded (NOISE follows it) */

    /* 3-band EQ (isolator): knobs 0..1, 0.5 = 0 dB, 0 = kill, 1 = +6 dB */
    float   eq[3];                /* HI, MID, LOW -- written by MIDI / UI */
    int     eq_kill[3];
    float   eq_g[3];              /* smoothed band gains, audio thread */
    float   eq_s[7][2][2];        /* 7 SVF stages x [ch] x [ic1, ic2] */
    float   eq_w;                 /* 0 = untouched input, 1 = EQ path (20 ms fades) */
    int     eq_idle;              /* frames spent flat while active */

    /* HPF lock: a fixed high-pass latched on/off from the pad */
    int     hpf_lock;
    float   hpf_wet;              /* ramps 0..1 so engaging never clicks */
    float   hp_ic1[2], hp_ic2[2];

    /* published for the UI after every audio block (seqlock in Engine) */
    double  ui_pos, ui_speed;
    _Atomic int jumps;            /* bumped on every discontinuity */
} Deck;

/* ---- limiter (limiter.c, Redwave; audio thread only) ---------------------- */
#define LIM_CEILING 0.8912509f        /* -1 dBFS */
#define LIM_RING 512                  /* lookahead, frames: 1.8 ms up to 284 kHz */
#define LIM_HOLD 4096                 /* lookahead + hold, frames: 13.8 ms up to 296 kHz */
typedef struct {
    int      rate, delay, hold, n1, n2;       /* delay: how late the output is, frames */
    double   k_fast, k_satt, k_srel; float k_switch;
    int      on, used, warm;
    float    w;                       /* 0 = OFF .. 1 = ON */
    uint32_t t, head, tail;           /* frame counter; the queue of gains still held */
    float    qv[LIM_HOLD]; uint32_t qt[LIM_HOLD];
    double   fast, slow;              /* the two release stages (double: a float stops short of 1) */
    float    b1[LIM_RING], b2[LIM_RING]; double sum1, sum2;
    int      ones;                    /* frames the gain has been exactly 1 */
    float    ring[LIM_RING][2];       /* delay line */
    float    over;                    /* tests: the largest sample the safety clamp caught */
} Limiter;
void limiter_init(Limiter *l, int rate);
int  limiter_run(Limiter *l, float *x, float *w, int n, int on, int rate, float *red);
/* the soft clip above -2 dBFS, with the limiter OFF (decks4all's) */
static inline float soft_clip(float x) {
    float ax = fabsf(x);
    if (ax > 0.8f) { float y = 0.8f + 0.2f * tanhf((ax - 0.8f) / 0.2f); return x < 0 ? -y : y; }
    return x;
}

typedef struct Engine {
    SDL_AudioDeviceID dev;
    int     rate;
    int     block;
    int     float_out;
    Deck    deck[2];
    float   xfade;                /* 0 = A only, 1 = B only */
    int     quantize;
    float   master_vu;
    int     limiter;              /* limiter on, master and headphones (Settings > Limiter) */
    int     key_classic;          /* key lock / key shift: 0 Rubber Band, 1 CLASSIC (WSOLA) (Settings > Key engine) */
    float   lim_red;              /* the master's largest gain reduction since the UI last read it, 1 - gain */
    _Atomic int underruns;
    double  cb_load;              /* callback time / block time */
    /* offline rendering */
    int     offline;
    /* settings */
    float   hpf_hz;               /* HPF lock cutoff */
    float   master_gain;          /* linear, from the headroom setting */
    int     xcurve;               /* crossfader curve, see XCURVE_NAMES */
    float   xf_s;                 /* smoothed crossfader position (audio thread) */
    int     fx_type[2][2];        /* [deck][0 up, 1 down] */
    /* Beat FX (the UI writes, the audio thread reads; see fx.c) */
    int     bfx_type;             /* FX_ECHO .. FX_NOISE */
    int     bfx_beat;             /* index into BFX_BEATS */
    int     bfx_on;
    int     bfx_route;            /* 1 deck A, 2 deck B, 3 both */
    int     bfx_tails;            /* echo / reverb ring out after OFF */
    float   bfx_level;            /* LEVEL / DEPTH 0..1 */
    _Atomic int bfx_cut;          /* bumped by RELEASE FX */
    int     play_quant;           /* PLAY on a stopped deck lines its beat up with the playing deck (SYNC or not) */
    int     brake_ms;             /* vinyl brake when PLAY stops a deck, 0 = instant stop */
    /* audio routing (see engine_routing_apply) */
    int     out_mode;             /* OUT_STEREO, OUT_SPLIT, OUT_QUAD, OUT_TWO */
    int     out_channels;         /* channels of the master device as opened */
    int     master_mono;
    int     pfl[2];               /* headphone cue per deck */
    float   pfl_g[2];             /* ramped PFL gains (audio thread) */
    float   cue_mix;              /* 0 cue only .. 1 master only */
    int     hp_auto;              /* 1: no deck cue on -> headphones play the master */
    float   hp_mix;               /* headphones: smoothed cue/master blend (1 = master), audio thread */
    float   cue_level;
    SDL_AudioDeviceID cue_dev;
    int     cue_float;
    char    dev_name[256], cue_name[256];      /* what is actually open ("" = default) */
    /* grid editor preview: plays one track at its own speed with a click on
     * every grid beat (UI writes ed_*, the audio thread plays it) */
    Track  *ed_track;
    double  ed_pos;               /* frames */
    int     ed_playing, ed_metro;
    long    ed_last_beat;
    float   ed_ck_env, ed_ck_ph, ed_ck_inc;
    double  ed_ui_pos;
    _Atomic int ed_jumps;
    /* UI clock: deck ui_pos/ui_speed valid at ui_time (seconds) */
    _Atomic unsigned ui_seq;
    double  ui_time;
} Engine;

extern Engine g_eng;

enum { OUT_STEREO, OUT_SPLIT, OUT_QUAD, OUT_TWO, NOUTMODES };
extern const char *OUT_MODE_NAMES[NOUTMODES];
int     engine_open(int want_rate, int block, int offline);
/* (re)open the output device(s) for the routing settings; keeps the rate */
void    engine_routing_apply(const char *master_dev, const char *cue_dev);
int     engine_limiter_info(int cue, float *over, float *gain);   /* tests (0 master, 1 headphone cue): delay in frames, the most its safety clamp caught (0 = never), gain now */
const float *engine_cue_buffer(void);               /* cue mix of the last render */
void    engine_arrange(float *dst, const float *m, const float *c, int frames, int ch);
void    engine_close(void);
void    engine_render(float *out, int frames);      /* stereo interleaved */
void    engine_lock(void);
#define NXCURVES 5
extern const char *XCURVE_NAMES[NXCURVES];
void    xfade_gains(int curve, float x, float *a, float *b);
void    engine_unlock(void);

/* deck commands -- call from the UI thread */
void    deck_load(Deck *d, Track *t);
void    deck_play(Deck *d);
void    deck_brake(Deck *d);                        /* brake a playing deck now (whatever brake_ms says) */
void    deck_cue_down(Deck *d);
void    deck_cue_up(Deck *d);
void    deck_sync_toggle(Deck *d);
int     deck_sync_held(const Deck *d);     /* stopped and following the playing deck: its tempo controls do nothing (call under engine_lock) */
void    deck_sync_poll(void);              /* UI thread, every frame: the out-of-range message after a load */
void    deck_loop_toggle(Deck *d);
void    deck_loop_scale(Deck *d, float factor);
void    deck_keylock_toggle(Deck *d);
void    deck_tempo_nudge(Deck *d, double delta);    /* user tempo change */
void    deck_tempo_reset(Deck *d);
void    deck_bpm_step(Deck *d, int dir);          /* BPM_UP / BPM_DOWN: effective BPM +-1.0 (a synced follower is unsynced first) */
void    deck_beat_jump(Deck *d, int beats);
void    deck_seek_seconds(Deck *d, double s);
void    deck_hpf_toggle(Deck *d);
void    deck_hotcue(Deck *d, int i);                /* i 0..7: set when empty, jump while playing, else preview while held */
void    deck_hotcue_up(Deck *d, int i);             /* pad released: a preview from it stops back on the hot cue */
void    deck_hotcue_delete(Deck *d, int i);
void    deck_jog_ticks(Deck *d, int ticks);         /* MIDI wheel: nudge / scrub / scratch */
void    deck_jog_touch(Deck *d, int on);
void    jogdiag_poll(double now);                   /* main thread: log the platter's release / coast events (test builds), count touch lines */
extern int g_jogdiag;
void    deck_jog_search(Deck *d, int ticks);        /* fast search */
float   trim_gain(float knob);                      /* 0..1 knob -> linear gain (0, 1, 3.98) */
float   eq_band_gain(float knob);                   /* 0..1 knob -> linear gain */
/* smooth display position in frames (UI thread only) */
double  deck_display_pos(int k, double now);
double  editor_display_pos(double now);             /* frames */
int     deck_ready(const Deck *d);                  /* has a track with frames */
int     deck_has_grid(const Deck *d);
double  deck_bpm(const Deck *d);                    /* effective, 0 if unknown */
double  deck_seconds(const Deck *d);
double  deck_length(const Deck *d);
double  deck_beat_phase(const Deck *d);             /* beats since grid origin */
const char *deck_message(void);                     /* last command feedback */

/* ---- library (library.c) ----------------------------------------------- */
typedef struct {
    char   path[1024];
    char   rel[512];              /* path under the music dir (a list source: the file name) */
    char   title[256], artist[256], key[16];
    double bpm, duration;
    int    state;                 /* 0 pending, 1 analysed, -1 failed (or missing) */
    int    user_grid;             /* grid edited by hand */
    int    kind;                  /* LIB_TRACK, LIB_DIR (a sub-folder), LIB_UP (the parent folder) */
    int    missing;               /* a list source's file that is not on disk: shown, never loaded */
    int    info;                  /* tags / cache / on-disk check done (the worker does it, the UI thread applies it) */
    int    named;                 /* artist / title came from the list (#EXTINF): the tags do not replace them */
    int    key_id, key_src;       /* musical key 1-24 (0 unknown) and where it came from (KEYSRC_*); key[] keeps the tag's text */
} LibEntry;
enum { LIB_TRACK, LIB_DIR, LIB_UP };
enum { LIBSRC_FOLDER, LIBSRC_LIST };

/* one track of a crate (crates.c) / of a list source: strings are malloc'd */
typedef struct { char *path, *artist, *title; int secs; } CrateItem;

/* Threads: the UI thread is the only one that changes e / n (always under mu,
 * and only while the worker is stopped: library_close() joins it). The worker
 * reads e[i].path / kind without the lock (nothing moves under it). Opening a
 * source does no file access per track: the worker reads tags, the cache and
 * whether the file is there, and queues that under mu; library_poll() (UI
 * thread, every frame) copies the queue into e. BPM results of the worker and
 * the track loaders go in through library_note() under mu. */
typedef struct {
    char      root[1024];         /* the folder browsed ("" = the drive list on Windows); kept while a list is open */
    char      cache[1024];
    int       src;                /* LIBSRC_FOLDER: root; LIBSRC_LIST: the paths of a crate */
    char      src_name[256];      /* LIBSRC_LIST: the crate's name */
    LibEntry *e;
    int       n, ntracks, ndirs, nmissing;
    SDL_mutex *mu;
    SDL_Thread *worker;
    _Atomic int stop;
    _Atomic int pause;            /* set while a deck is loading */
    _Atomic int done;
    _Atomic int notes;            /* bumped whenever a BPM / length arrives (re-sorting) */
    int       rate;
    int       gen;                /* bumped whenever e changes (open, rescan, list add / remove) */
    int       infos;              /* bumped (UI thread) whenever library_poll() changed names / keys / missing */
} Library;

extern Library g_lib;
void library_open(const char *root, const char *cache, int rate);
void library_close(void);                /* stops and joins the worker */
void library_reopen(const char *root);   /* browse another folder */
void library_open_list(const char *name, const CrateItem *it, int n);   /* a crate as the source */
void library_list_add(const CrateItem *it, int n);                  /* the open list: more tracks */
void library_list_remove(const char *const *paths, int n);          /* the open list: fewer tracks */
int  library_find(const char *path);     /* index of a path in g_lib.e, -1 */
int  library_poll(void);                 /* UI thread: apply what the worker read; 1 if anything changed */
int  library_wait(int ms);               /* tests: wait for the worker (polling), 1 if done */
void library_parent(const char *dir, char *out, size_t n);   /* "" at the top */
void library_note(const char *path, const AnalysisResult *r);
void library_note_key(const char *path, int key, int src);   /* a key found for a track (loader / worker) */
void library_set_grid(const char *path, double bpm, int user_grid);
/* paths: '\' -> '/' on Windows; same file: separators ignored, case-insensitive on Windows */
void path_norm(char *p);
int  path_same(const char *a, const char *b);
void str_copy(char *dst, size_t n, const char *src);   /* snprintf "%s" without cutting a UTF-8 character */
/* the search fold: UTF-8 code points, A-Z and Latin-1 letters to lower-case ASCII ("Beyoncé" = "beyonce") */
unsigned fold_cp(unsigned c);
unsigned fold_next(const char **s);       /* next code point of s, folded */
int      fold_cmp(const char *a, const char *b);

/* ---- crates (crates.c): <data>/crates/<name>.m3u8, UI thread only ---------- */
#define CRATE_NAME_MAX 100
void crates_init(const char *data_dir);
int  crates_count(void);                  /* sorted by name, case- and accent-insensitive */
const char *crate_name(int i);
int  crate_ntracks(int i);
const char *crate_file(int i);            /* its .m3u8 */
const CrateItem *crate_items(int i, int *n);
int  crate_find(const char *name);        /* -1 */
int  crate_create(const char *name, char *msg, size_t mn);               /* index, -1 (msg says why) */
int  crate_rename(int i, const char *name, char *msg, size_t mn);        /* new index, -1 */
int  crate_delete(int i);                 /* removes the .m3u8 only, never music */
int  crate_has(int i, const char *path);
int  crate_add(int i, const CrateItem *it, int n, int *dups);           /* added; saves */
int  crate_insert_at(int i, const CrateItem *it, const int *pos, int n); /* undo: back where they were */
int  crate_remove(int i, const char *const *paths, int n, CrateItem **out, int **pos);   /* removed (out: copies, malloc'd) */
void crate_items_free(CrateItem *it, int n);
int  crate_file_name(const char *name, char *out, size_t n);             /* tests: sanitized file name */
int  m3u8_read(const char *file, char *name, size_t nn, CrateItem **it, int *n);       /* 0 ok */
int  m3u8_write(const char *file, const char *name, const CrateItem *it, int n);       /* atomic; 0 ok */

/* ---- grid editor (editor.c) -------------------------------------------- */
typedef struct {
    int    open;
    Track *t;
    double orig_bpm, orig_fb;
    int    orig_user, have_orig;
    double anchor;                /* seconds: BPM changes pivot on this beat, <0 none */
    float  zoom;                  /* seconds across the main waveform */
    int    user_grid;             /* current grid is a hand edit */
    int    dirty;                 /* not yet written to disk */
    double dirty_at;
    int    parked;                /* moved to the cue once analysis arrived */
} Editor;
extern Editor g_ed;
void   editor_open(const char *path, const char *cache_dir);
void   editor_close(void);
void   editor_poll(void);         /* every frame */
double editor_pos(void);          /* seconds, as displayed */
void   editor_seek(double seconds);
void   editor_seek_beats(int beats);
void   editor_toggle_play(void);
void   editor_shift_ms(double ms);
void   editor_bpm_set(double bpm);
void   editor_set_downbeat(void);
void   editor_snap_to_hit(void);
void   editor_beat_here(void);
void   editor_round_bpm(void);
void   editor_revert(void);
void   editor_auto(void);
int    editor_bar_beat(double s, int *bar, int *beat); /* 0 before the grid */
void   deck_grid_snap(int k);     /* live deck: nearest beat onto the playhead, saved as .grid */
void   deck_grid_undo(int k);     /* the grid (and BPM) from before that deck's last snap or tap */
void   deck_tap_bpm(int k);       /* TAP BPM: k 0 / 1 a deck, 2 the grid editor (editor.c) */
int    deck_tap_status(int k, double now, double *bpm);   /* taps so far (0 none, -1 finding the beat), the running BPM */
void   tap_poll(void);            /* every frame: applies a finished TAP BPM search */
extern double (*g_tap_clock)(void);   /* the taps' clock: now_seconds (tests: the test time) */

/* ---- pad buttons (named by the label printed on the R36 Ultra) ---------- */
enum { B_A, B_B, B_X, B_Y, B_L1, B_R1, B_L2, B_R2, B_SELECT, B_START, B_L3, B_R3,
       B_UP, B_DOWN, B_LEFT, B_RIGHT, B_COUNT };
extern const char *BNAME[B_COUNT];

/* ---- button & MIDI mapping (mapping.c) ---------------------------------- */
enum {
    ACT_NONE,
    ACT_A_CUE, ACT_A_PLAY, ACT_A_SYNC, ACT_A_LOOP, ACT_A_LOOP_X2, ACT_A_LOOP_HALF,
    ACT_A_KEYLOCK, ACT_A_HPF, ACT_A_TEMPO0, ACT_A_JUMP_FWD, ACT_A_JUMP_BACK, ACT_A_PFL,
    ACT_A_KILL_HI, ACT_A_KILL_MID, ACT_A_KILL_LOW, ACT_A_EQ_RESET,
    ACT_A_HOTCUE_1, ACT_A_HOTCUE_2, ACT_A_HOTCUE_3, ACT_A_HOTCUE_4, ACT_A_HOTCUE_5, ACT_A_HOTCUE_6, ACT_A_HOTCUE_7, ACT_A_HOTCUE_8,
    ACT_A_HOTCUE_DEL_1, ACT_A_HOTCUE_DEL_2, ACT_A_HOTCUE_DEL_3, ACT_A_HOTCUE_DEL_4,
    ACT_A_HOTCUE_DEL_5, ACT_A_HOTCUE_DEL_6, ACT_A_HOTCUE_DEL_7, ACT_A_HOTCUE_DEL_8,
    ACT_A_JOG_TOUCH, ACT_A_GRID_SNAP, ACT_A_GRID_UNDO, ACT_A_BRAKE,
    ACT_A_KEY_UP, ACT_A_KEY_DOWN, ACT_A_KEY_RESET, ACT_A_KEY_SYNC,
    ACT_A_JUMP_FWD_8, ACT_A_JUMP_BACK_8, ACT_A_SYNC_RESET,
    ACT_A_BPM_UP, ACT_A_BPM_DOWN,
    ACT_B_CUE, ACT_B_PLAY, ACT_B_SYNC, ACT_B_LOOP, ACT_B_LOOP_X2, ACT_B_LOOP_HALF,
    ACT_B_KEYLOCK, ACT_B_HPF, ACT_B_TEMPO0, ACT_B_JUMP_FWD, ACT_B_JUMP_BACK, ACT_B_PFL,
    ACT_B_KILL_HI, ACT_B_KILL_MID, ACT_B_KILL_LOW, ACT_B_EQ_RESET,
    ACT_B_HOTCUE_1, ACT_B_HOTCUE_2, ACT_B_HOTCUE_3, ACT_B_HOTCUE_4, ACT_B_HOTCUE_5, ACT_B_HOTCUE_6, ACT_B_HOTCUE_7, ACT_B_HOTCUE_8,
    ACT_B_HOTCUE_DEL_1, ACT_B_HOTCUE_DEL_2, ACT_B_HOTCUE_DEL_3, ACT_B_HOTCUE_DEL_4,
    ACT_B_HOTCUE_DEL_5, ACT_B_HOTCUE_DEL_6, ACT_B_HOTCUE_DEL_7, ACT_B_HOTCUE_DEL_8,
    ACT_B_JOG_TOUCH, ACT_B_GRID_SNAP, ACT_B_GRID_UNDO, ACT_B_BRAKE,
    ACT_B_KEY_UP, ACT_B_KEY_DOWN, ACT_B_KEY_RESET, ACT_B_KEY_SYNC,
    ACT_B_JUMP_FWD_8, ACT_B_JUMP_BACK_8, ACT_B_SYNC_RESET,
    ACT_B_BPM_UP, ACT_B_BPM_DOWN,
    ACT_XF_LEFT, ACT_XF_RIGHT, ACT_XF_A, ACT_XF_B, ACT_XF_CENTRE,
    ACT_ZOOM_IN, ACT_ZOOM_OUT, ACT_QUANTIZE, ACT_BROWSER,
    ACT_SMP_1, ACT_SMP_2, ACT_SMP_3, ACT_SMP_4, ACT_SMP_5, ACT_SMP_6, ACT_SMP_7, ACT_SMP_8,
    ACT_SMP_9, ACT_SMP_10, ACT_SMP_11, ACT_SMP_12, ACT_SMP_13, ACT_SMP_14, ACT_SMP_15, ACT_SMP_16,
    ACT_SMP_BANK_NEXT, ACT_SMP_BANK_PREV, ACT_SMP_BANK_1, ACT_SMP_BANK_2, ACT_SMP_BANK_3, ACT_SMP_BANK_4,
    ACT_SMP_STOP_ALL,
    ACT_BROWSE_UP, ACT_BROWSE_DOWN, ACT_BROWSE_ENTER, ACT_BROWSE_BACK, ACT_LOAD_A, ACT_LOAD_B,
    ACT_VIEW_SONGS, ACT_VIEW_SAMPLES, ACT_HELPER_TOGGLE, ACT_WINDOW_SWITCH,
    ACT_CRATE_NEXT, ACT_CRATE_PREV,
    /* continuous: MIDI faders / knobs only */
    ACT_XFADER, ACT_A_VOL, ACT_B_VOL, ACT_A_FX, ACT_B_FX, ACT_A_TEMPO, ACT_B_TEMPO, ACT_CUE_MIX, ACT_CUE_VOL,
    ACT_A_EQ_HI, ACT_A_EQ_MID, ACT_A_EQ_LOW, ACT_B_EQ_HI, ACT_B_EQ_MID, ACT_B_EQ_LOW,
    ACT_SMP_GAIN,
    ACT_A_TRIM, ACT_B_TRIM,
    /* relative CC (64 +- n; BROWSE_SCROLL / CRATE_SCROLL two's complement): the handler gets the signed delta */
    ACT_A_JOG, ACT_B_JOG, ACT_A_JOG_TOP, ACT_B_JOG_TOP, ACT_A_JOG_SEARCH, ACT_B_JOG_SEARCH,
    ACT_BROWSE_SCROLL, ACT_CRATE_SCROLL,
    /* Beat FX (added last, so the numbers above stay the same) */
    ACT_BFX_NEXT, ACT_BFX_PREV, ACT_BFX_BEAT_DOWN, ACT_BFX_BEAT_UP, ACT_BFX_ON, ACT_BFX_RELEASE,
    ACT_BFX_LEVEL, ACT_BFX_CH1, ACT_BFX_CH2, ACT_BFX_DECK_A, ACT_BFX_DECK_B, ACT_BFX_DECK_BOTH,
    ACT_BFX_ON_2, ACT_BFX_RELEASE_2, ACT_BFX_CH3, ACT_BFX_ON_3, ACT_BFX_RELEASE_3,
    /* TAP BPM (added after Beat FX, same reason) */
    ACT_A_TAP_BPM, ACT_B_TAP_BPM,
    NACT
};
typedef struct { uint8_t type, ch, num; } MidiBind;      /* type 0 none, 1 note, 2 CC */
extern int      g_pad_map[2][B_COUNT];                    /* [0 plain, 1 with SELECT][button] */
extern MidiBind g_midi_map[NACT];
extern float    g_midi_fx[2];                             /* MIDI FX knobs, -1..1 */
const char *action_name(int act);
int         action_deck(int act);                         /* 0 A, 1 B, -1 neither */
int         action_continuous(int act);                   /* 1 fader / knob, 2 relative wheel */
const char *mapping_action_key(int act);                  /* its mapping.conf name */
int         action_hidden(int act);                       /* left out of the mapping menu (still works when mapped) */
int         mapping_menu_rows(void);                      /* mapping menu: row 0 = restore defaults, then the shown actions */
int         mapping_menu_act(int row);                    /* row -> action (0 for row 0) */
int         mapping_menu_row(int act);                    /* action -> row (a hidden one: the row of the shown one before it in the menu order) */
void        mapping_defaults(void);
void        mapping_load(const char *data_dir);
void        mapping_save(void);
void        mapping_pad_press(int btn, int select);       /* deck screen */
void        mapping_pad_release(int btn);
int         mapping_held_action(int btn);                 /* action a held button triggered */
int         mapping_pad_of(int act, int *layer, int *btn);/* first pad binding, 0 if none */
int         mapping_assign_pad(int act, int layer, int btn, char *msg, size_t n);
void        mapping_clear(int act, char *msg, size_t n);
int         mapping_midi_poll(void);                      /* every frame; bytes handled */
const char *mapping_midi_device(void);
void        mapping_midi_learn(int act);                  /* -1 stops */
int         mapping_midi_learning(void);
void        midi_bind_text(const MidiBind *m, char *b, size_t n);
void        mapping_midi_inject(const uint8_t *b, int n);     /* tests */
int         mapping_run_action(const char *key, int value);  /* tests: by mapping.conf key, 0 if unknown */
void        mapping_act_down(int act);                    /* the deck window's keyboard: an action pressed ... */
void        mapping_act_up(int act);                      /* ... and let go (CUE / hot cue hold) */
void        mapping_mouse_moved(int act);                 /* the mouse moved this fader / knob: its MIDI control picks up (soft takeover) */
int         mapping_pickup_waiting(int act);              /* 1: this control's MIDI waits for the pickup (marked on screen) */
int         mapping_pickup_count(void);                   /* how many wait */
int         map_keys_mode(void);                          /* main.c: the mapping page shows keyboard keys (a computer, no gamepad) */
double      deck_jog_sec_per_tick(void);                  /* a platter tick, in song seconds (engine.c) */
void        deck_drop_hover(int outside);                 /* a song dragged out of the library window: show the deck under it */
int         deck_drop_now(void);                          /* ... let go: that deck (0 / 1), -1 none; ends the highlight */
int         ui_deck_at(int y);                            /* the deck screen: deck 0 / 1 at layout y, -1 the mixer */
/* The deck window's keyboard layout (main.c), by physical key (SDL scancode), fixed:
 * shift = 1 only with Shift (the arrows), 0 with or without it. cap: the F1 map's caption. */
typedef struct { int sc, shift, act; const char *cap; } KeyBind;
extern const KeyBind KEY_LAYOUT[];
extern const int     KEY_LAYOUT_N;
int         mapping_learn_key(const char *key);               /* tests: MIDI learn by key */

/* ---- controller lights: MIDI output (midiout.c, main thread) -------------- */
void        midiout_connect(const char *in_name, int first); /* after the input opened: its output port */
void        midiout_retry(const char *in_name, double now); /* output closed, input open: again every ~2 s */
int         midiout_known_controller(const char *name);   /* a controller with extras (FLX4): output allowed */
void        midiout_fail_test(int n);                     /* tests: the next n fake sends fail */
void        midiout_input_note(int status, int num);      /* input parser: echo a controller's mode-button press */
void        midiout_fake(const char *name, double now);   /* tests: a fake output that logs */
void        midiout_disconnect(int lights_off);           /* 1 at quit (all dark), 0 when unplugged */
void        midiout_enable(int on);                       /* settings: midi_leds */
void        midiout_frame(double now);                    /* every frame: changed lights, keep-alive, meters */
const char *midiout_device(void);
void        midiout_stats(void);                          /* tests: log counters */

/* ---- sampler (sampler.c) ------------------------------------------------ */
#define SMP_BANKS 4
#define SMP_SLOTS 16
extern float g_smp_gain;                                  /* 0..2, mixed into the master */
extern int   g_smp_bank;                                  /* current bank 0..3 (UI) */
extern _Atomic int g_smp_loaded;                          /* slots holding a sample */
void sampler_init(const char *data_dir, int rate);        /* starts the loader thread */
int  sampler_ready(void);                                 /* loader finished */
void sampler_close(void);                                 /* after engine_close() */
void sampler_trigger(int slot);                           /* UI: slot 0..15 of the current bank */
void sampler_stop_all(void);
void sampler_bank(int b);
int  sampler_voices_started(void);
void sampler_render(float *o, int n);                     /* audio thread: adds into the master */
const char *sampler_slot_name(int bank, int slot);        /* file name, NULL while empty / loading */
uint64_t sampler_playing_mask(void);                      /* bit bank*16+slot: sounding now (atomics only) */

/* ---- now-playing feed (nowplaying.c, UI thread) -------------------------- */
void nowplaying_init(const char *data_dir);
void nowplaying_poll(double now);                         /* every frame */
void nowplaying_close(void);
void json_str(FILE *f, const char *s);                    /* a JSON string (valid UTF-8, escaped) or null */
int  nowplaying_was_played(const char *path);             /* went ON AIR this session */
int  nowplaying_played_count(void);
/* How loud deck k is on the master, the same rule for nowplaying.json and the stream feeds:
 * fader^2 x crossfader gain x TRIM gain (all amplitude gains, as the engine applies them);
 * -1 when it does not count as audible (stopped, fader < 10 %, crossfader or TRIM nearly shut). */
float deck_air_level(int k);
#define AIR_SWITCH_RATIO 1.41f                     /* the other deck must be this much louder (x1.41 in amplitude = 3 dB) to take over */

/* ---- UI (ui.c) --------------------------------------------------------- */
typedef struct {
    int   browser;                /* browser overlay open */
    int   sel;                    /* selected library row */
    int   scroll;
    int   select_held;
    int   kb_hints;               /* hint bar shows keyboard keys (last input was the keyboard) */
    int   keymap;                 /* F1: the keyboard map is shown over the deck window */
    int   keymap_btn[4];          /* its HOTKEYS ON / OFF switch: x, y, w, h (layout pixels), for a click */
    int   mouse_held[2];          /* deck buttons held by the mouse: bit 1 << DB_... */
    int   drop_deck;              /* a song dragged out of the library window is over deck drop_deck - 1 (0: none) */
    int   reanalyse;              /* the BPM range changed: re-analyse when Settings closes */
    int   fx_lock[2][2];          /* [deck][0 up, 1 down] stick FX locked (stick + SELECT) */
    float fx_lock_val[2][2];      /* the locked amounts, 0..1 */
    float zoom;                   /* seconds visible in the deck waveforms */
    char  toast[160];
    Uint32 toast_until;
    float fps;
    int   show_pad_debug;
    char  pad_debug[96];
    float vu[2], vu_peak[2];
    float lim_db;                 /* master limiter: gain reduction in dB, falls back slowly */
    int   settings;               /* settings page open (from the browser) */
    int   set_sel;
    int   set_scroll;             /* first visible settings row */
    int   sub;                    /* settings submenu: 0 none, 1 mapping, 2 audio, 3 credits, 4 effects */
    int   sub_sel, sub_scroll;
    int   map_wait;               /* waiting for a pad button to assign */
    Uint32 map_wait_until;
    int   map_confirm;
} UiState;

/* ---- settings (main.c) -------------------------------------------------- */
typedef struct {
    int skin;                     /* 0 classic, 1 neon, 2 daylight, 3 candy, 4 retro, 5 booth, 6 sakura, 7 redwave, 8 midnight, 9 graphite */
    int fps;                      /* 30 / 60 */
    int hpf_hz;
    int headroom_db;              /* 0, -3, -6, -9 */
    int keylock_default;
    int range_pct;                /* 8, 16, 50 */
    int quantize;
    int show_stats;
    int zoom_default;             /* seconds */
    int xcurve;
    int fx[2][2];                 /* [deck][0 stick up / filter knob right, 1 stick down / knob left] */
    int play_quant;               /* 0 off, 1 PLAY lines up with the playing deck */
    int out_mode, master_mono, cue_mix, cue_level;      /* percent for mix / level */
    int hp_auto;                  /* headphones play the master while no deck cue is on */
    int bpm_range;                /* tempo analysis range: 0 AUTO, k = (50 + 10k) .. 2x that BPM */
    char out_dev[256], cue_dev[256];                    /* "" = system default */
    /* desktop helper window: shown, position / size (helper_w 0 = never placed), always on top */
    int helper, helper_x, helper_y, helper_w, helper_h, helper_top;
    /* desktop deck window: position / size of the plain window (win_w 0 = never saved) */
    int win_x, win_y, win_w, win_h;
    int brake_ms;                 /* vinyl brake when PLAY stops a playing deck: 0 off, 250, 500, 1000 (default), 2000 */
    int midi_leds;                /* controller lights (MIDI output), default on */
    /* helper song list: source ("folders" or "crate:NAME"), sort (0 none, 1 artist, 2 title, 3 bpm,
     * 4 key, 5 length; desc), crate sidebar shown / width */
    char helper_source[CRATE_NAME_MAX + 16];
    int helper_sort, helper_sort_desc, helper_sidebar, helper_sidebar_w;
    int key_notation;             /* KEYN_CAMELOT (default), KEYN_MUSICAL, KEYN_OPENKEY */
    int feeds;                    /* Redwave: send the stream feeds over loopMIDI (feeds.c); per session only:
                                   * always starts off, never saved (Redwave and Mixxx must not both feed) */
    char midi_ignore[256];        /* Redwave: "name1;name2;..." MIDI ports treated as virtual (plat_midi_set_ignore);
                                   * settings.conf only, "" = none */
    char feed_port[4][64];        /* Redwave: stream feed port names, settings.conf feed_port_bpm / _samplers / _hud /
                                   * _lights (plat_midi_set_feed_ports); trimmed, "" = the default; restart to change */
    int bfx_effect, bfx_beat, bfx_tails;   /* Beat FX at start: FX_* type, BFX_BEATS index; echo / reverb tails */
    char ratings_file[1024];      /* Redwave: song ratings JSON (ratings.c), settings.conf only; "" = off */
    int smp_volume;               /* Redwave: sampler volume in percent (g_smp_gain x 100): Settings 0..150 in 5 % steps,
                                   * the SMP_GAIN knob 0..200; settings.conf smp_volume, missing = 100 */
    int limiter;                  /* Redwave: limiter, master and headphones; settings.conf limiter, missing = 1 (on) */
    int key_classic;              /* Redwave: settings.conf key_engine = rubberband (0, also when missing) / classic (1) */
    int kb_hotkeys;               /* Redwave: the deck window's keyboard hotkeys; settings.conf kb_hotkeys, missing = 1 (on).
                                   * 0: no key acts on a deck, the mixer or the crossfader (main.c key_event) */
    int mouse_decks;              /* Redwave 1.3: the deck window's buttons and mixer take the mouse (desktop);
                                   * settings.conf mouse_decks, missing = 1 (on). 0: no deck buttons, full-height
                                   * waveforms, only the Library and Settings icons take a click */
} Settings;
extern Settings g_set;
#define NSETTINGS 25
#define SET_PLAYQ 10
#define SET_BRAKE 11
#define SET_LEDS 12
#define SET_KBHOT 13                   /* Redwave: Keyboard hotkeys */
#define SET_MOUSE 14                   /* Redwave 1.3: Mouse control on the decks */
#define SET_BPM_RANGE 15
#define SET_KEYNOTE 16
#define SET_FEEDS 17                   /* Redwave: Send stream feeds (loopMIDI) */
#define SET_SMPVOL 18                  /* Redwave: Sampler volume */
#define SET_LIMITER 19                 /* Redwave: Limiter */
#define SET_KEYENG 20                  /* Redwave: Key engine */
#define SET_EFFECTS 21
#define SET_MAPPING 22
#define SET_AUDIO 23
#define SET_CREDITS 24                 /* sub-pages: g_ui.sub 1 mapping, 2 audio, 3 credits, 4 effects */
const char *settings_name(int i);
void        settings_value(int i, char *buf, size_t n);
void        settings_change(int i, int dir);
void        settings_save(void);
void        settings_load(const char *data_dir);
void        settings_smp_knob(float x);      /* SMP_GAIN knob 0..1: sampler gain 0..2, also the Sampler volume setting */
int         settings_take_dirty(void);       /* changed outside the Settings page since the last call: save at quit */
/* audio routing submenu rows (settings.c) */
#define NAUDIO 9
const char *audio_row_name(int i);
void        audio_row_value(int i, char *buf, size_t n);
void        audio_row_change(int i, int dir);
void        audio_apply_routing(void);
/* effects submenu rows (settings.c): the filter knob / stick FX, Beat FX start values, tails */
#define NEFFECTS 7
const char *effects_row_name(int i);
void        effects_row_value(int i, char *buf, size_t n);
void        effects_row_change(int i, int dir);

extern UiState g_ui;
/* tempo analysis range (analysis.c): 0 = AUTO, else the lowest BPM of a one-octave range
 * (results land in lo .. 2*lo); set from Settings, read by the analysis threads */
extern _Atomic int g_bpm_lo;
#define NBPMRANGES 9
int  ui_init(SDL_Renderer *r);
/* drawing for other windows (helper.c): same fonts and skin colours */
typedef struct { Uint8 r, g, b, a; } UiCol;
enum { UC_BG, UC_PANEL, UC_LINE, UC_TEXT, UC_DIM, UC_FAINT, UC_DECK_A, UC_DECK_B, UC_SEL,
       UC_GOOD, UC_LOOP, UC_CUE, UC_HPF, UC_BAR };
SDL_Texture *ui_atlas_create(SDL_Renderer *r);           /* the glyph atlas for another renderer */
void  ui_target_push(SDL_Renderer *r, SDL_Texture *atlas);
void  ui_target_pop(void);                               /* flushes text, back to the deck window */
UiCol ui_color(int which);
void  ui_fill(int x, int y, int w, int h, UiCol c);
void  ui_frame(int x, int y, int w, int h, UiCol c);
float ui_text(int bold, int px, float x, float y, UiCol c, const char *s);   /* top-left; returns the advance */
float ui_text_w(int bold, int px, const char *s);
void  ui_text_fit(int bold, int px, float x, float y, float maxw, UiCol c, const char *s);
void  ui_text_flush(void);
float ui_stars(float x, float y, float h, int halves, UiCol off);   /* five rating stars, halves 0..10 gold; returns the width */
float ui_stars_col(float x, float y, float h, int halves, UiCol on, UiCol off);   /* the same in other colours (a preview) */
float ui_stars_w(float h);
int   ui_skin_gen(void);                                 /* bumps when the skin changes */
void ui_draw(SDL_Renderer *r);
void ui_toast(const char *fmt, ...);
/* The deck window's mouse (desktop only): each frame ui_draw() records what it drew
 * that a click can reach; main.c asks what is under the pointer. Later entries lie
 * on top. Coordinates are layout pixels (SDL maps the window's to them). */
enum {
    HIT_NONE, HIT_LIBRARY, HIT_SETTINGS, HIT_BACK,
    HIT_ROW,          /* a settings / audio / effects row (a = row), mapping row (a = shown row), BROWSE row (a = entry) */
    HIT_DEC, HIT_INC, /* the < > of the selected row (a = row) */
    HIT_MAP_PAD, HIT_MAP_MIDI, HIT_MAP_CLEAR,   /* the selected mapping row's buttons (a = action) */
    HIT_CANCEL,       /* the "press a button / move a control" box: any click cancels */
    /* the decks by mouse (Settings > Mouse control on the decks) */
    HIT_DECK_BTN,     /* a deck button (a = deck * DB_N + DB_...) */
    HIT_FADER,        /* a mixer fader or knob (a = deck * MX_N + MX_...) */
    HIT_XFADER, HIT_QUANT,
    HIT_OVERVIEW,     /* the whole-track strip (a = deck): a click jumps there */
    HIT_WAVE,         /* the waveform (a = deck): a drag scrubs it */
    HIT_TAP,          /* the deck's BPM number (a = deck): a click is a TAP BPM tap */
};
enum { DB_CUE, DB_PLAY, DB_SYNC, DB_PFL, DB_JB8, DB_JF8, DB_LHALF, DB_LOOP, DB_LX2, DB_HOT1, DB_HOT2, DB_HOT3, DB_HOT4, DB_N };
enum { MX_VOL, MX_TRIM, MX_HI, MX_MID, MX_LOW, MX_N };
int    ui_deck_mouse(void);                 /* the deck buttons and mouse mixer are drawn (desktop, the switch on) */
double ui_overview_seconds(int k, int x);   /* the song time under x on deck k's overview, -1 none */
double ui_wave_spp(int k);                  /* deck k's waveform: song seconds per layout pixel */
void   ui_mixer_geom(int *fader_h, int *xf_w);   /* fader travel and crossfader width, layout pixels */
typedef struct { int kind, a, x, y, w, h; } UiHit;
int  ui_hit_at(int x, int y, UiHit *out);   /* 0 nothing there */
int  ui_mouse_ui(void);                     /* the mouse buttons are drawn (desktop) */
const char *ui_btn(int b);              /* a button's name as the user presses it: key (keyboard) or pad button */
void ui_apply_skin(int skin);
#define NSKINS 10
#define SKIN_REDWAVE 7                  /* the default skin when settings.conf has no skin line (new users) */
extern const char *SKIN_NAMES[NSKINS];

/* ---- browsing the shared selection g_ui.sel (main.c) --------------------- */
void browse_load(int k);          /* the selected track onto deck k (opens a folder instead) */
void browse_open(void);           /* the selected folder / up row */
void browse_back(void);           /* the parent folder (in a crate: back to FOLDERS) */
/* sources: FOLDERS (index 0) and the crates (1..n) */
void source_folders(void);        /* back to the folder browsed last */
void source_crate(int i);         /* a crate as the song list */
int  source_index(void);          /* 0 FOLDERS, 1 + crate */
void source_step(int d, int wrap);/* CRATE_SCROLL / CRATE_NEXT / CRATE_PREV */
void source_poll(double now);     /* every frame: opens the source the crate knob rested on */
int  source_pending(void);        /* where the crate knob is while it turns (as source_index), -1 */
void source_reload(void);         /* the open list after its crate changed / was renamed */
void browse_drop_path(const char *p);   /* a folder / file dropped: browse there (main window rule) */

/* ---- helper window (helper.c, desktop): song list / sampler pads ---------- */
int    window_clamp(const SDL_Rect *disp, int n, int title_h, int *x, int *y, int *w, int *h);   /* fit a saved window onto one of n displays; 0 none */
int    helper_open(SDL_Window *main_win);   /* creates it (hidden unless g_set.helper); 0 ok */
void   helper_close(void);                  /* stores the geometry in g_set */
int    helper_exists(void);
int    helper_visible(void);
void   helper_show(int on);
void   helper_toggle(void);
void   helper_focus_switch(void);           /* F3 / WINDOW_SWITCH: focus the other window (shows the helper) */
void   helper_focus_search(void);           /* Ctrl+F: show + focus the helper, songs view, ready to type */
int    helper_view(void);                   /* 0 songs, 1 samples */
void   helper_set_view(int v);
void   helper_set_top(int on);
void   helper_step(int delta);              /* move g_ui.sel, following the helper's filter */
int    helper_hides_sel(void);              /* the helper's search hides the selected row */
int    helper_event(const SDL_Event *e);    /* 1: the event was the helper's */
void   helper_frame(double now);            /* every frame: redraws only on change */
int    helper_settings_changed(void);       /* geometry / visibility changed since the last call */
void   helper_settings_dirty(void);         /* something in g_set's helper part changed: save at quit */
void   helper_source_changed(void);         /* the list source changed: search / multi-select start over */
void   helper_toast(const char *fmt, ...);  /* a message in the helper (the deck window when it is hidden) */
void   helper_poll(double now);             /* every frame (also in tests): re-sort when BPMs arrive */
/* tests */
void   helper_search(const char *s);
void   helper_sort_by_name(const char *s);  /* "bpm", "bpm-" (descending), "none", ... */
void   helper_test_drop(int x, int y, const char *const *paths, int n);   /* an Explorer drop at x, y */
void helper_test_mouse(int x, int y);               /* tests: where the next wheel events happen (-1: the real mouse) */
void   helper_resize(int w, int h);
int    helper_shot(const char *path);
void   helper_log(void);
Uint32 helper_window_id(void);

/* ---- musical keys (keys.c) ------------------------------------------------
 * One number everywhere: Mixxx's ChromaticKey, 1-12 = C Db D Eb E F F# G Ab A Bb B
 * major, 13-24 = Cm C#m Dm D#m Em Fm F#m Gm G#m Am Bbm Bm, 0 = unknown. */
enum { KEYN_CAMELOT, KEYN_MUSICAL, KEYN_OPENKEY, NKEYNOTES };
extern const char *KEYN_NAMES[NKEYNOTES];
enum { KEYSRC_NONE, KEYSRC_TAG, KEYSRC_MIXXX, KEYSRC_DETECTED };
int   key_parse(const char *s);                   /* any notation ("F#m", "Gb minor", "8A", "1m") -> 1-24, 0 */
void  key_text_in(int id, int notation, char *b, size_t n);
const char *key_text(int id);                     /* in g_set.key_notation (a small rotating buffer), "" for 0 */
int   key_rank(int id);                           /* Camelot wheel order 0..23 (1A 1B 2A ...), -1 for 0 */
int   key_transpose(int id, int semis);
int   key_camelot(int id);                        /* 1..12 */
int   key_compatible(int a, int b);               /* same key or relative major / minor (same Camelot number) */
/* songs database (songs.c): <data>/songs.tsv (tools/import_mixxx_songs.py), clean artist / title names;
 * read-only, loaded once at start: any thread may look up afterwards */
void  songs_load(const char *data_dir);
int   songs_get(const char *path, const char **artist, const char **title);   /* 1 if listed; "" = no override */
int   songs_apply(const char *path, char *title, size_t tn, char *artist, size_t an);   /* overrides the listed fields */
int   songs_count(void);
/* song ratings (ratings.c): settings.conf ratings_file, a JSON file another program writes
 * (see CONTROLS.md); read-only. Main thread only: loaded and reloaded by ratings_poll()
 * (the file's stamp every 5 s), looked up by the library list and the helper window. */
typedef struct { float avg; int votes, certified, halves, mine; } Rating;   /* halves: avg in half stars 0..10, 0 when no votes; mine: own rating */
void  ratings_set_file(const char *path);         /* "" = off */
int   ratings_poll(double now);                   /* 1 if the table changed */
int   ratings_on(void);
int   ratings_gen(void);                          /* bumped whenever the table changes */
int   ratings_count(void);
int   ratings_find(const char *artist, const char *title, Rating *out);   /* 1 if the song has an entry */
int   ratings_matched(void);                      /* library tracks (g_lib) that have an entry */
/* own ratings (ratings.c): <data>/my_ratings.json and ratings_history.jsonl, written by Redwave;
 * main thread only. Never mixed with the ratings file above. */
void  myrate_load(const char *data_dir);          /* at start; a damaged file is kept as .bad */
void  myrate_close(void);                         /* at quit: retries a save that failed */
int   myrate_get(const char *artist, const char *title);   /* 1..5, 0 none */
int   myrate_set(const char *const *artist, const char *const *title, int n, int stars, int *changed);   /* 0 clears; -1 own ratings off; saved by myrate_poll */
void  myrate_poll(double now);                    /* main loop: the delayed save (a writer thread), and its result */
int   myrate_count(void);
int   myrate_writable(void);                      /* 0: the file could not be read this run (never replaced) */
int   rating_shown(const char *artist, const char *title, Rating *out);   /* the RATING column: the file's stars, else own */
void  keys_import_load(const char *data_dir);     /* <data>/keys_imported.tsv (tools/import_mixxx_keys.py) */
int   keys_import_get(const char *path);          /* any thread after the load; 0 if none */
int   keys_import_count(void);
int   key_resolve(const char *tag_text, const char *path, int detected, int *src);   /* tag > Mixxx > detected */
/* decks: the track's key, shifted by key_shift and (keylock off) by the tempo */
int    deck_key(const Deck *d);                   /* track key, 0 unknown */
double deck_key_semis(const Deck *d);             /* key_shift + 12 log2(1 + tempo) when keylock is off */
int    deck_key_effective(const Deck *d);         /* 0 unknown */
void   deck_key_shift(Deck *d, int delta);        /* KEY_UP / KEY_DOWN: +-1 semitone, range +-12 */
void   deck_key_reset(Deck *d);
void   deck_sync_reset(Deck *d);                  /* RESET SYNC: sync off, tempo 0, key shift 0 (the track's own BPM and key) */
int    deck_key_sync(Deck *d);                    /* KEY_SYNC: the shift chosen, or -99 when a key is unknown */
int    deck_key_matched(const Deck *d);           /* in key with the other deck by KEY SYNC's rule (KEY_SYNC light) */
int    key_sync_class(int k, int other);          /* 0 same, 1 relative, 2 next number same letter, 3 next other letter, -1 no */
int    key_sync_choose(int base, int other, int *cls);   /* KEY SYNC's shift (-2..+2) for base against other, -99 none */
void   key_action_log(const Deck *d, const char *action, int shift_before);   /* one log line per key action */

/* misc */
double now_seconds(void);
/* Stream feeds (feeds.c, Redwave): the loopMIDI streams of the Mixxx scripts that feed these ports; main thread */
void feeds_enable(int on, double now);   /* the setting: opens / closes the ports, final "nothing on air" */
int  feeds_on(void);
void feeds_frame(double now);            /* every frame: beats, samplers, HUD; 100 ms ticks: BPM, on air, lights */
void feeds_fake(int on, double now);     /* tests: fake ports that log "feedout:" */
void feeds_fake_missing(const char *port);
void feeds_stats(void);
void   od2_log(const char *fmt, ...);

#endif
