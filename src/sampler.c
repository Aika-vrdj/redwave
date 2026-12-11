/* Red Wave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* The sampler: 4 banks x 16 one-shot slots.
 *
 * Files come from <data>/samples/bank1 .. bank4 (OD2_SAMPLES overrides the
 * samples folder); each folder's audio files, sorted by name, fill slots
 * 1..16. A loader thread decodes them at startup to stereo int16 at the
 * engine rate (the decoder resamples) and publishes each slot with a
 * release store. Slots are never freed while the engine runs.
 *
 * The UI triggers slots by bumping atomic counters; sampler_render() (audio
 * thread) notices the change at the next sub-block and starts a voice from a
 * fixed pool. A retrigger fades the slot's old voice out over a few ms and
 * starts it again from the top. No locks, no allocation in the audio path.
 */
#define _GNU_SOURCE
#include "od2.h"
#include "plat.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SMP_N           (SMP_BANKS * SMP_SLOTS)
_Static_assert(SMP_BANKS * SMP_SLOTS <= 64, "g_playing is a 64-bit mask");
#define SMP_VOICES      16            /* voices sounding at once */
#define SMP_FADE        128           /* release fade on retrigger / stop, frames */
#define SMP_MAX_SECONDS 20            /* longer files are cut (memory on handhelds) */

typedef struct { int16_t *pcm; int64_t frames; char name[96]; } SmpSlot;
typedef struct { int slot; int64_t pos; int fade, next; } Voice;   /* slot -1 idle; fade -1 none, else frames left;
                                                                       next: slot to start once the fade ends, -1 none */

static SmpSlot g_slot[SMP_N];
static _Atomic int g_ready[SMP_N];              /* 1 once pcm / frames are published */
static _Atomic unsigned g_trig[SMP_N];          /* UI bumps, audio compares */
static _Atomic unsigned g_trig_any, g_stop_req;
static unsigned g_trig_seen[SMP_N], g_any_seen, g_stop_seen;   /* audio thread */
static Voice    g_v[SMP_VOICES] = { [0 ... SMP_VOICES - 1] = { -1, 0, -1, -1 } };   /* audio thread only */
static float    g_gain_s = 1.f;                                  /* smoothed gain, audio thread */
static _Atomic int g_started;                   /* voices started (stats) */
static _Atomic uint64_t g_playing;              /* audio thread publishes: bit = slot sounding */
static _Atomic int g_done = 1, g_cancel;
static SDL_Thread *g_thread;
static char g_dir[1100];
static int  g_rate;

float g_smp_gain = 1.f;                         /* 0..2, UI writes */
int   g_smp_bank;                               /* 0..3, UI only */
_Atomic int g_smp_loaded;                       /* slots with a sample, set when loading is done */

/* ---- loading (own thread) ------------------------------------------------- */
static int cmp_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static int load_slot(int idx, const char *path, const char *name) {
    Decoder *d = decoder_open(path, g_rate);
    if (!d) return 0;
    int64_t cap = (int64_t)g_rate * 2, max = (int64_t)g_rate * SMP_MAX_SECONDS, n = 0;
    int16_t *pcm = malloc((size_t)cap * 4);
    while (pcm && n < max && !atomic_load(&g_cancel)) {
        if (n + 4096 > cap) {
            int16_t *p2 = realloc(pcm, (size_t)(cap * 2) * 4);
            if (!p2) break;
            pcm = p2; cap *= 2;
        }
        int r = decoder_read(d, pcm + n * 2, 4096);
        if (r <= 0) break;
        n += r;
    }
    decoder_close(d);
    if (n > max) n = max;
    if (!pcm || n == 0) { free(pcm); return 0; }
    if (n == max) {                                     /* cut at SMP_MAX_SECONDS: fade the end so it never clicks */
        int64_t f = n < SMP_FADE ? n : SMP_FADE;
        for (int64_t i = 0; i < f; i++)
            for (int c = 0; c < 2; c++) pcm[(n - f + i) * 2 + c] = (int16_t)(pcm[(n - f + i) * 2 + c] * (float)(f - 1 - i) / f);
        od2_log("sampler: %s cut to %d s", name, SMP_MAX_SECONDS);
    }
    SmpSlot *s = &g_slot[idx];
    s->pcm = pcm; s->frames = n;
    snprintf(s->name, sizeof s->name, "%s", name);
    atomic_store_explicit(&g_ready[idx], 1, memory_order_release);
    return 1;
}

static int loader_main(void *p) {
    (void)p;
    plat_lower_thread(8);
    int total = 0;
    for (int b = 0; b < SMP_BANKS && !atomic_load(&g_cancel); b++) {
        char dir[1200]; snprintf(dir, sizeof dir, "%s/bank%d", g_dir, b + 1);
        DIR *dd = opendir(dir);
        if (!dd) continue;                              /* missing bank = empty slots */
        char *names[256]; int nn = 0;
        struct dirent *de;
        while ((de = readdir(dd)) && nn < 256)
            if (is_audio_file(de->d_name) && (names[nn] = strdup(de->d_name))) nn++;
        closedir(dd);
        qsort(names, nn, sizeof names[0], cmp_name);
        int got = 0; double secs = 0;
        for (int i = 0, s = 0; i < nn && s < SMP_SLOTS; i++) {
            char path[1500]; snprintf(path, sizeof path, "%s/%s", dir, names[i]);
            int idx = b * SMP_SLOTS + s;
            if (load_slot(idx, path, names[i])) { got++; s++; secs += (double)g_slot[idx].frames / g_rate; }
            else od2_log("sampler: cannot decode %s", path);
        }
        if (nn > SMP_SLOTS) od2_log("sampler: bank%d has %d files, only the first %d are used", b + 1, nn, SMP_SLOTS);
        for (int i = 0; i < nn; i++) free(names[i]);
        od2_log("sampler: bank%d %d slots (%.1f s of audio)", b + 1, got, secs);
        total += got;
    }
    atomic_store(&g_smp_loaded, total);
    atomic_store(&g_done, 1);
    return 0;
}

void sampler_init(const char *data_dir, int rate) {
    const char *e = getenv("OD2_SAMPLES");
    if (e && *e) snprintf(g_dir, sizeof g_dir, "%s", e);
    else snprintf(g_dir, sizeof g_dir, "%s/samples", data_dir);
    g_rate = rate;
    atomic_store(&g_done, 0);
    g_thread = SDL_CreateThread(loader_main, "od2-sampler", NULL);
    if (!g_thread) atomic_store(&g_done, 1);
    od2_log("sampler: loading from %s", g_dir);
}

int sampler_ready(void) { return atomic_load(&g_done); }

/* after engine_close(): nothing reads the slots any more */
void sampler_close(void) {
    atomic_store(&g_cancel, 1);
    if (g_thread) { SDL_WaitThread(g_thread, NULL); g_thread = NULL; }
    for (int i = 0; i < SMP_N; i++) {
        atomic_store(&g_ready[i], 0);
        free(g_slot[i].pcm); g_slot[i].pcm = NULL;
    }
}

/* ---- UI side ---------------------------------------------------------------- */
void sampler_trigger(int slot) {                        /* slot 0..15 in the current bank */
    int idx = g_smp_bank * SMP_SLOTS + slot;
    if (slot < 0 || slot >= SMP_SLOTS) return;
    if (!atomic_load_explicit(&g_ready[idx], memory_order_acquire)) {
        ui_toast("BANK %d  SLOT %d EMPTY", g_smp_bank + 1, slot + 1); return;
    }
    atomic_fetch_add_explicit(&g_trig[idx], 1, memory_order_release);
    atomic_fetch_add_explicit(&g_trig_any, 1, memory_order_release);
}
void sampler_stop_all(void) { atomic_fetch_add_explicit(&g_stop_req, 1, memory_order_release); }
void sampler_bank(int b) {
    g_smp_bank = ((b % SMP_BANKS) + SMP_BANKS) % SMP_BANKS;
    ui_toast("SAMPLER BANK %d", g_smp_bank + 1);
}
int sampler_voices_started(void) { return atomic_load(&g_started); }
const char *sampler_slot_name(int bank, int slot) {
    if (bank < 0 || bank >= SMP_BANKS || slot < 0 || slot >= SMP_SLOTS) return NULL;
    int idx = bank * SMP_SLOTS + slot;
    return atomic_load_explicit(&g_ready[idx], memory_order_acquire) ? g_slot[idx].name : NULL;
}
uint64_t sampler_playing_mask(void) { return atomic_load_explicit(&g_playing, memory_order_relaxed); }

/* ---- audio thread ------------------------------------------------------------- */
static void voice_start(int idx) {
    Voice *free_v = NULL, *fading = NULL, *oldest = NULL;
    int pending = 0;
    for (int i = 0; i < SMP_VOICES; i++) {
        Voice *v = &g_v[i];
        if (v->slot == idx && v->fade < 0) v->fade = SMP_FADE;   /* retrigger: old one fades out */
        if (v->next == idx) pending = 1;
        if (v->slot < 0) { if (!free_v) free_v = v; }
        else if (v->next >= 0) continue;                         /* already handed to another start */
        else if (v->fade >= 0) { if (!fading || v->fade < fading->fade) fading = v; }   /* nearest the end */
        else if (!oldest || v->pos > oldest->pos) oldest = v;
    }
    if (pending) return;                     /* this slot starts from the top soon anyway: no second copy */
    if (free_v) { free_v->slot = idx; free_v->pos = 0; free_v->fade = -1; free_v->next = -1; }
    else {                                   /* all busy: steal, letting the stolen voice fade first */
        Voice *v = fading ? fading : oldest;
        if (!v) return;                      /* every voice already has a pending start: drop it */
        if (v->fade < 0) v->fade = SMP_FADE;
        v->next = idx;
    }
    atomic_fetch_add_explicit(&g_started, 1, memory_order_relaxed);
}

/* adds the sampler into the stereo master o (n frames) */
void sampler_render(float *o, int n) {
    unsigned st = atomic_load_explicit(&g_stop_req, memory_order_acquire);
    if (st != g_stop_seen) {
        g_stop_seen = st;
        for (int i = 0; i < SMP_VOICES; i++) {
            if (g_v[i].slot >= 0 && g_v[i].fade < 0) g_v[i].fade = SMP_FADE;
            g_v[i].next = -1;
        }
    }
    unsigned any = atomic_load_explicit(&g_trig_any, memory_order_acquire);
    if (any != g_any_seen) {
        g_any_seen = any;
        for (int i = 0; i < SMP_N; i++) {
            unsigned t = atomic_load_explicit(&g_trig[i], memory_order_acquire);
            if (t == g_trig_seen[i]) continue;
            g_trig_seen[i] = t;
            if (atomic_load_explicit(&g_ready[i], memory_order_acquire)) voice_start(i);
        }
    }
    float g1 = g_smp_gain;                              /* gain ramps over the sub-block */
    if (g1 < 0) g1 = 0; if (g1 > 2) g1 = 2;
    g1 *= g_eng.master_gain;                            /* headroom setting, like the decks */
    float g0 = g_gain_s;
    float gs = (g1 - g0) / n;
    g_gain_s = g1;
    for (int k = 0; k < SMP_VOICES; k++) {
        Voice *v = &g_v[k];
        if (v->slot < 0) continue;
        const SmpSlot *s = &g_slot[v->slot];
        for (int i = 0; i < n; i++) {
            if (v->pos >= s->frames || v->fade == 0) {
                if (v->next < 0) { v->slot = -1; break; }
                v->slot = v->next; v->next = -1; v->pos = 0; v->fade = -1;   /* stolen voice: start the new one */
                s = &g_slot[v->slot];
            }
            float g = (g0 + gs * (i + 1)) * (1.0f / 32768.0f);
            if (v->fade > 0) { g *= (float)v->fade / SMP_FADE; v->fade--; }
            const int16_t *p = s->pcm + v->pos * 2;
            o[2 * i] += p[0] * g; o[2 * i + 1] += p[1] * g;
            v->pos++;
        }
    }
    uint64_t mask = 0;                                  /* for the helper window's pads: one store per block */
    for (int k = 0; k < SMP_VOICES; k++)
        if (g_v[k].slot >= 0 && g_v[k].fade < 0) mask |= (uint64_t)1 << g_v[k].slot;
    atomic_store_explicit(&g_playing, mask, memory_order_relaxed);
}
