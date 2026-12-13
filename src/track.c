/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* Decoding, tags, the per-deck loader thread and the analysis cache. */
#define _GNU_SOURCE
#include "od2.h"
#include "../third_party/dr_mp3.h"
#include "../third_party/dr_flac.h"
#include "../third_party/dr_wav.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "plat.h"

/* ---- decoder: any supported file -> stereo int16 at out_rate ----------- */

enum { DEC_MP3 = 1, DEC_FLAC, DEC_WAV, DEC_MF };

struct Decoder {
    int      type;
    drmp3    mp3;
    drflac  *flac;
    drwav    wav;
    MfDec   *mf;                   /* Windows: Media Foundation (mfdec.c) */
    int      ch, in_rate, out_rate;
    float    mix[2][8];            /* more than 2 channels: the stereo downmix (downmix_init) */
    int16_t  raw[4096 * 8];        /* native channels */
    /* streaming cubic resampler (only when in_rate != out_rate) */
    float    ib[8192 * 2];         /* stereo input window */
    int64_t  ib_start;             /* absolute input frame of ib[0] */
    int      ib_n;
    double   pos;                  /* absolute input position */
    int      eof;
};

static void downmix_init(Decoder *d);

static const char *ext_of(const char *p) {
    const char *d = strrchr(p, '.');
    return d ? d + 1 : "";
}

/* Redwave: formats only Windows' own decoders read (Media Foundation, mfdec.c);
 * .webm / .opus / .ogg need the Web Media Extensions from the Microsoft Store */
static int mf_ext(const char *e) {
#if defined(_WIN32)
    static const char *const X[] = { "mp4", "m4a", "aac", "webm", "opus", "ogg", "wma" };
    for (size_t i = 0; i < sizeof X / sizeof X[0]; i++) if (!strcasecmp(e, X[i])) return 1;
#else
    (void)e;
#endif
    return 0;
}

int is_audio_file(const char *name) {
    if (name[0] == '.') return 0;                 /* hidden + macOS ._ sidecars */
    const char *e = ext_of(name);
    return !strcasecmp(e, "mp3") || !strcasecmp(e, "flac") || !strcasecmp(e, "wav") ||
           !strcasecmp(e, "aif") || !strcasecmp(e, "aiff") || mf_ext(e);
}

#if defined(_WIN32)
/* a WebM / Matroska or Ogg file by its first bytes (so a broken one is not
 * blamed on missing Web Media Extensions) */
static int webm_or_ogg(const char *path) {
    unsigned char h[4] = { 0 };
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(h, 1, 4, f);
    fclose(f);
    return n == 4 && (!memcmp(h, "\x1a\x45\xdf\xa3", 4) || !memcmp(h, "OggS", 4));
}
#endif

/* why the last decoder_open() on this thread failed ("" if it did not say) */
static _Thread_local char g_dec_err[256];
const char *decoder_error(void) { return g_dec_err; }

Decoder *decoder_open(const char *path, int out_rate) {
    Decoder *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    const char *e = ext_of(path);
    g_dec_err[0] = 0;
    if (mf_ext(e)) goto mf;
    if (!strcasecmp(e, "mp3")) {
        if (!drmp3_init_file(&d->mp3, path, NULL)) goto mf;
        d->type = DEC_MP3; d->ch = d->mp3.channels; d->in_rate = d->mp3.sampleRate;
    } else if (!strcasecmp(e, "flac")) {
        d->flac = drflac_open_file(path, NULL);
        if (!d->flac) goto mf;
        d->type = DEC_FLAC; d->ch = d->flac->channels; d->in_rate = d->flac->sampleRate;
    } else {
        if (!drwav_init_file(&d->wav, path, NULL)) goto mf;
        d->type = DEC_WAV; d->ch = d->wav.channels; d->in_rate = d->wav.sampleRate;
    }
    goto ok;
mf:                                               /* Windows: anything its own decoders read (and a dr_* failure) */
#if defined(_WIN32)
    {
        char why[160];
        d->mf = mfdec_open(path, &d->ch, &d->in_rate, why, sizeof why);
        if (!d->mf) {
            if ((!strcasecmp(e, "webm") || !strcasecmp(e, "opus") || !strcasecmp(e, "ogg")) &&
                (strstr(why, "decoder") || strstr(why, "container")) && webm_or_ogg(path))   /* no WebM / Ogg source or Opus decoder */
                snprintf(g_dec_err, sizeof g_dec_err, "Windows has no decoder for .%s: install Web Media Extensions; %s", e, why);
            else if (why[0]) snprintf(g_dec_err, sizeof g_dec_err, "%s", why);
            free(d); return NULL;
        }
        d->type = DEC_MF;
    }
#else
    free(d); return NULL;
#endif
ok:
    if (d->ch < 1 || d->ch > 8 || d->in_rate < 8000) { decoder_close(d); return NULL; }
    if (d->ch > 2) downmix_init(d);
    d->out_rate = out_rate;
    return d;
}

/* 3 to 8 channels -> stereo, the standard (ITU-style) downmix for the usual
 * WAV / FLAC / Media Foundation channel orders: centre and surrounds at -3 dB
 * into their side, LFE left out, then scaled by the sum of one side's weights
 * so a full-scale signal on every channel cannot clip. Mono and stereo never
 * come here. */
static void downmix_init(Decoder *d) {
    enum { L, R, C, LFE, LS, RS, CS, LB, RB, NONE };
    static const signed char LAY[9][8] = {
        [3] = { L, R, C },
        [4] = { L, R, LS, RS },
        [5] = { L, R, C, LS, RS },
        [6] = { L, R, C, LFE, LS, RS },
        [7] = { L, R, C, LFE, CS, LS, RS },
        [8] = { L, R, C, LFE, LB, RB, LS, RS },
    };
    const float h = 0.70710678f;
    float sum = 0.f;
    memset(d->mix, 0, sizeof d->mix);
    for (int i = 0; i < d->ch && i < 8; i++) {
        float l = 0.f, r = 0.f;
        switch (LAY[d->ch][i]) {
        case L: l = 1.f; break;
        case R: r = 1.f; break;
        case C: case CS: l = r = h; break;
        case LS: case LB: l = h; break;
        case RS: case RB: r = h; break;
        default: break;                               /* LFE */
        }
        d->mix[0][i] = l; d->mix[1][i] = r; sum += l;
    }
    for (int i = 0; i < 8; i++) { d->mix[0][i] /= sum; d->mix[1][i] /= sum; }
}

/* native read -> stereo int16; returns frames */
static int read_stereo(Decoder *d, int16_t *out, int max) {
    if (max > 4096) max = 4096;
    uint64_t n = 0;
    switch (d->type) {
    case DEC_MP3:  n = drmp3_read_pcm_frames_s16(&d->mp3, max, d->raw); break;
    case DEC_FLAC: n = drflac_read_pcm_frames_s16(d->flac, max, d->raw); break;
    case DEC_WAV:  n = drwav_read_pcm_frames_s16(&d->wav, max, d->raw); break;
#if defined(_WIN32)
    case DEC_MF: { int k = mfdec_read(d->mf, d->raw, max); n = k > 0 ? (uint64_t)k : 0; break; }
#endif
    }
    for (uint64_t i = 0; i < n; i++) {
        if (d->ch == 1) { out[2 * i] = out[2 * i + 1] = d->raw[i]; }
        else if (d->ch == 2) { out[2 * i] = d->raw[i * 2]; out[2 * i + 1] = d->raw[i * 2 + 1]; }
        else {
            const int16_t *s = d->raw + i * d->ch;
            float l = 0.f, r = 0.f;
            for (int c = 0; c < d->ch; c++) { l += d->mix[0][c] * s[c]; r += d->mix[1][c] * s[c]; }
            out[2 * i]     = (int16_t)(l >= 32767.f ? 32767 : l <= -32768.f ? -32768 : lrintf(l));
            out[2 * i + 1] = (int16_t)(r >= 32767.f ? 32767 : r <= -32768.f ? -32768 : lrintf(r));
        }
    }
    return (int)n;
}

static inline float cubic(float y0, float y1, float y2, float y3, float t) {
    float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
    float b = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3;
    float c = -0.5f * y0 + 0.5f * y2;
    return ((a * t + b) * t + c) * t + y1;
}

int decoder_read(Decoder *d, int16_t *out, int max) {
    if (d->in_rate == d->out_rate) return read_stereo(d, out, max);

    double step = (double)d->in_rate / d->out_rate;
    int produced = 0;
    while (produced < max) {
        int64_t ip = (int64_t)floor(d->pos);
        /* need ip-1 .. ip+2 inside the window */
        if (ip + 2 >= d->ib_start + d->ib_n) {
            if (d->eof) {
                if (ip >= d->ib_start + d->ib_n) break;   /* drained */
            } else {
                /* slide: keep from ip-1 onwards */
                int64_t keep_from = ip - 1;
                if (keep_from < d->ib_start) keep_from = d->ib_start;
                int drop = (int)(keep_from - d->ib_start);
                if (drop > 0) {
                    memmove(d->ib, d->ib + drop * 2, (size_t)(d->ib_n - drop) * 2 * sizeof(float));
                    d->ib_n -= drop; d->ib_start += drop;
                }
                int16_t tmp[4096 * 2];
                int room = 8192 - d->ib_n; if (room > 4096) room = 4096;
                int n = read_stereo(d, tmp, room);
                if (n <= 0) { d->eof = 1; continue; }
                for (int i = 0; i < n * 2; i++) d->ib[d->ib_n * 2 + i] = tmp[i];
                d->ib_n += n;
                continue;
            }
        }
        float t = (float)(d->pos - ip);
        int b = (int)(ip - d->ib_start);
        for (int ch = 0; ch < 2; ch++) {
            float y0 = b - 1 >= 0 ? d->ib[(b - 1) * 2 + ch] : d->ib[b * 2 + ch];
            float y1 = d->ib[b * 2 + ch];
            float y2 = b + 1 < d->ib_n ? d->ib[(b + 1) * 2 + ch] : y1;
            float y3 = b + 2 < d->ib_n ? d->ib[(b + 2) * 2 + ch] : y2;
            float v = cubic(y0, y1, y2, y3, t);
            if (v > 32767.f) v = 32767.f; if (v < -32768.f) v = -32768.f;
            out[produced * 2 + ch] = (int16_t)lrintf(v);
        }
        produced++;
        d->pos += step;
    }
    return produced;
}

void decoder_close(Decoder *d) {
    if (!d) return;
    switch (d->type) {
    case DEC_MP3:  drmp3_uninit(&d->mp3); break;
    case DEC_FLAC: drflac_close(d->flac); break;
    case DEC_WAV:  drwav_uninit(&d->wav); break;
#if defined(_WIN32)
    case DEC_MF:   mfdec_close(d->mf); break;
#endif
    }
    free(d);
}

/* ---- tags: ID3v2 TIT2 / TPE1 / TKEY, else "Artist - Title.ext" --------- */

static void utf8_put(char **o, char *end, unsigned cp) {
    char *p = *o;
    if (cp < 0x80) { if (p + 1 >= end) return; *p++ = (char)cp; }
    else if (cp < 0x800) { if (p + 2 >= end) return; *p++ = 0xC0 | (cp >> 6); *p++ = 0x80 | (cp & 63); }
    else if (cp < 0x10000) { if (p + 3 >= end) return; *p++ = 0xE0 | (cp >> 12); *p++ = 0x80 | ((cp >> 6) & 63); *p++ = 0x80 | (cp & 63); }
    else { if (p + 4 >= end) return; *p++ = 0xF0 | (cp >> 18); *p++ = 0x80 | ((cp >> 12) & 63); *p++ = 0x80 | ((cp >> 6) & 63); *p++ = 0x80 | (cp & 63); }
    *o = p;
}

static void id3_text(const unsigned char *f, int len, char *dst, size_t dn) {
    if (len < 1 || dn < 2) return;
    int enc = f[0]; const unsigned char *p = f + 1; const unsigned char *e = f + len;
    char *o = dst, *end = dst + dn - 1;
    if (enc == 0) { for (; p < e && *p; p++) utf8_put(&o, end, *p); }
    else if (enc == 3) { for (; p < e && *p && o < end; p++) *o++ = (char)*p; }
    else {
        int be = (enc == 2);
        if (enc == 1 && e - p >= 2) {
            if (p[0] == 0xFF && p[1] == 0xFE) { be = 0; p += 2; }
            else if (p[0] == 0xFE && p[1] == 0xFF) { be = 1; p += 2; }
        }
        while (p + 1 < e) {
            unsigned u = be ? (p[0] << 8 | p[1]) : (p[1] << 8 | p[0]);
            p += 2;
            if (!u) break;
            if (u >= 0xD800 && u < 0xDC00 && p + 1 < e) {
                unsigned lo = be ? (p[0] << 8 | p[1]) : (p[1] << 8 | p[0]);
                p += 2;
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
            }
            utf8_put(&o, end, u);
        }
    }
    *o = 0;
    /* trim */
    while (o > dst && (o[-1] == ' ' || o[-1] == '\t')) *--o = 0;
}

static void from_filename(const char *path, char *title, size_t tn, char *artist, size_t an) {
    const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
    char tmp[512]; snprintf(tmp, sizeof tmp, "%s", b);
    char *dot = strrchr(tmp, '.'); if (dot) *dot = 0;
    for (char *c = tmp; *c; c++) if (*c == '_') *c = ' ';
    char *sep = strstr(tmp, " - ");
    if (sep && !artist[0]) { *sep = 0; snprintf(artist, an, "%s", tmp); snprintf(title, tn, "%s", sep + 3); }
    else if (!title[0]) snprintf(title, tn, "%s", tmp);
}

void tags_from_filename(const char *path, char *title, size_t tn, char *artist, size_t an) {
    title[0] = artist[0] = 0;
    from_filename(path, title, tn, artist, an);
}

/* ID3v2.3 / 2.4 title, artist and key. Frame by frame: only the three text
 * frames are read, everything else (cover art can be megabytes) is skipped. */
void read_tags(const char *path, char *title, size_t tn, char *artist, size_t an, char *key, size_t kn) {
    title[0] = artist[0] = key[0] = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        unsigned char h[10];
        if (fread(h, 1, 10, f) == 10 && !memcmp(h, "ID3", 3) && (h[3] == 3 || h[3] == 4)) {
            int ver = h[3];
            uint32_t size = (h[6] & 127) << 21 | (h[7] & 127) << 14 | (h[8] & 127) << 7 | (h[9] & 127);
            uint32_t p = 0;
            if (h[5] & 0x40 && size > 4) {             /* extended header */
                unsigned char eh[4];
                if (fread(eh, 1, 4, f) == 4) {
                    uint32_t es = ver == 4 ? ((eh[0] & 127) << 21 | (eh[1] & 127) << 14 | (eh[2] & 127) << 7 | (eh[3] & 127))
                                           : (uint32_t)(eh[0] << 24 | eh[1] << 16 | eh[2] << 8 | eh[3]) + 4;
                    p = es;
                    if (es < 4 || es > size || fseek(f, (long)(10 + es), SEEK_SET) != 0) p = size;
                } else p = size;
            }
            int got = 0;
            unsigned char fr[10], txt[2048];
            while (p + 10 <= size && got < 3 && fread(fr, 1, 10, f) == 10 && fr[0]) {
                uint32_t fs = ver == 4 ? ((fr[4] & 127) << 21 | (fr[5] & 127) << 14 | (fr[6] & 127) << 7 | (fr[7] & 127))
                                       : (uint32_t)(fr[4] << 24 | fr[5] << 16 | fr[6] << 8 | fr[7]);
                if (fs == 0 || fs > size - p - 10) break;   /* p + 10 <= size here: no uint32 wrap (a corrupt v2.3 size looped forever) */
                char *dst = NULL; size_t dn = 0;
                if (!memcmp(fr, "TIT2", 4)) { dst = title; dn = tn; }
                else if (!memcmp(fr, "TPE1", 4)) { dst = artist; dn = an; }
                else if (!memcmp(fr, "TKEY", 4)) { dst = key; dn = kn; }
                if (dst && fs <= sizeof txt) {
                    if (fread(txt, 1, fs, f) != fs) break;
                    id3_text(txt, (int)fs, dst, dn); got++;
                } else if (fs > 0x7FFFFFFF || fseek(f, (long)fs, SEEK_CUR) != 0) break;   /* long is 32-bit on Windows */
                uint32_t np = p + 10 + fs;
                if (np <= p) break;                     /* p only ever moves forward */
                p = np;
            }
        }
        fclose(f);
    }
    if (!title[0] || !artist[0]) from_filename(path, title, tn, artist, an);
}

/* ---- cache ------------------------------------------------------------- */

#define CACHE_MAGIC "OD2C"
#define CACHE_VER 3   /* 3: tempo detection 60-260 BPM (fast tracks were halved) */
/* the file's version word also carries the BPM range the result was made for
 * (Settings > BPM range): another range reads as "not analysed yet" */
static uint32_t cache_ver(void) { return CACHE_VER | (uint32_t)atomic_load(&g_bpm_lo) << 16; }

static void cache_file(const char *dir, const char *path, char *out, size_t n) {
    struct stat st; memset(&st, 0, sizeof st); stat(path, &st);
    const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
    uint64_t h = 1469598103934665603ULL;
    for (const char *c = b; *c; c++) { h ^= (unsigned char)*c; h *= 1099511628211ULL; }
    uint64_t extra[2] = { (uint64_t)st.st_size, (uint64_t)st.st_mtime };
    for (int i = 0; i < 16; i++) { h ^= ((unsigned char *)extra)[i]; h *= 1099511628211ULL; }
    snprintf(out, n, "%s/%016llx.od2", dir, (unsigned long long)h);
}

typedef struct {
    char   magic[4];
    uint32_t ver;
    double bpm, first_beat, audio_start, default_cue, duration, confidence;
    float  wave_gain;
    uint32_t wave_cols;
} CacheHdr;

/* After the waveform an optional key trailer ("OD2K", int32 key 0-24): it is
 * there once key detection ran for the track (key 0 = no key found). Caches
 * written before it have none: they load as before, with key_done 0, and the
 * track gets a key the next time it is analysed or loaded (key only, the rest
 * of the cache is kept). */
#define KEY_MAGIC "OD2K"
typedef struct { char magic[4]; int32_t key; } KeyTrailer;
static void key_trailer_read(FILE *f, AnalysisResult *r) {
    KeyTrailer kt;
    if (fread(&kt, sizeof kt, 1, f) == 1 && !memcmp(kt.magic, KEY_MAGIC, 4) && kt.key >= 0 && kt.key <= 24) { r->key = kt.key; r->key_done = 1; }
}

static void grid_file(const char *dir, const char *path, char *out, size_t n) {
    cache_file(dir, path, out, n);
    size_t l = strlen(out);
    if (l > 4 && !strcmp(out + l - 4, ".od2")) snprintf(out + l - 4, n - (l - 4), ".grid");
}

int grid_override_load(const char *dir, const char *path, double *bpm, double *fb) {
    char fn[1200]; grid_file(dir, path, fn, sizeof fn);
    FILE *f = fopen(fn, "r");
    if (!f) return 0;
    double b = 0, o = -1; char line[128];
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, " bpm = %lf", &b) == 1) continue;
        sscanf(line, " first_beat = %lf", &o);
    }
    fclose(f);
    if (b < 30 || b > 300 || o < 0) return 0;
    *bpm = b; *fb = o;
    return 1;
}

void grid_override_save(const char *dir, const char *path, double bpm, double fb) {
    char fn[1200], tmp[1300]; grid_file(dir, path, fn, sizeof fn);
    snprintf(tmp, sizeof tmp, "%s.tmp", fn);
    FILE *f = fopen(tmp, "w");
    if (!f) { od2_log("grid: cannot write %s", fn); return; }
    const char *b = strrchr(path, '/');
    fprintf(f, "# decks4all grid edit for %s\nbpm = %.6f\nfirst_beat = %.6f\n", b ? b + 1 : path, bpm, fb);
    if (fclose(f) == 0) plat_replace_file(tmp, fn); else remove(tmp);
}

/* ---- cue points: <cache>/<hash>.cues ("cue = s", "hotcue N = s") ---------- */
/* keyed by the full path only (not size / date like the analysis cache), so
 * editing a track's tags keeps its cues: <cache>/p<hash of the path>.cues */
static void cues_file(const char *dir, const char *path, char *out, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (const char *c = path; *c; c++) {
        unsigned char ch = (unsigned char)(*c == '\\' ? '/' : *c);
#if defined(_WIN32)
        if (ch >= 'A' && ch <= 'Z') ch += 32;        /* Windows paths ignore case */
#endif
        h ^= ch; h *= 1099511628211ULL;
    }
    snprintf(out, n, "%s/p%016llx.cues", dir, (unsigned long long)h);
}
/* first version: keyed like the analysis cache (name + size + date) */
static void cues_file_old(const char *dir, const char *path, char *out, size_t n) {
    cache_file(dir, path, out, n);
    size_t l = strlen(out);
    if (l > 4 && !strcmp(out + l - 4, ".od2")) snprintf(out + l - 4, n - (l - 4), ".cues");
}

static int cues_read(const char *fn, Track *t) {
    FILE *f = fopen(fn, "r");
    if (!f) return 0;
    char line[128]; int i; double v;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, " hotcue %d = %lf", &i, &v) == 2) { if (i >= 1 && i <= 8 && isfinite(v) && v >= 0 && v < 86400) t->hotcue[i - 1] = v; }
        else if (sscanf(line, " cue = %lf", &v) == 1 && isfinite(v) && v >= 0 && v < 86400) t->saved_cue = v;
    }
    fclose(f);
    return 1;
}

static char g_cache_dir[1024];

static void cues_load(const char *dir, Track *t) {
    for (int i = 0; i < 8; i++) t->hotcue[i] = -1;
    t->saved_cue = -1;
    char fn[1200]; cues_file(dir, t->path, fn, sizeof fn);
    if (cues_read(fn, t)) return;
    cues_file_old(dir, t->path, fn, sizeof fn);
    if (cues_read(fn, t)) {                           /* move it to the path-keyed name */
        snprintf(g_cache_dir, sizeof g_cache_dir, "%s", dir);
        cues_save(t);
        od2_log("cues: moved %s to the path-keyed name", fn);
    }
}

const char *track_cache_dir(void) { return g_cache_dir; }

void cues_save(const Track *t) {
    if (!g_cache_dir[0] || !t) return;
    char fn[1200], tmp[1300]; cues_file(g_cache_dir, t->path, fn, sizeof fn);
    snprintf(tmp, sizeof tmp, "%s.tmp", fn);
    FILE *f = fopen(tmp, "w");
    if (!f) { od2_log("cues: cannot write %s", fn); return; }
    const char *b = strrchr(t->path, '/');
    fprintf(f, "# decks4all cue points for %s (seconds)\n", b ? b + 1 : t->path);
    if (t->saved_cue >= 0) fprintf(f, "cue = %.6f\n", t->saved_cue);
    for (int i = 0; i < 8; i++) if (t->hotcue[i] >= 0) fprintf(f, "hotcue %d = %.6f\n", i + 1, t->hotcue[i]);
    if (fclose(f) == 0) plat_replace_file(tmp, fn); else remove(tmp);
}

void grid_override_clear(const char *dir, const char *path) {
    char fn[1200]; grid_file(dir, path, fn, sizeof fn);
    remove(fn);
}

int cache_load(const char *dir, const char *path, AnalysisResult *r) {
    if (cache_load_raw(dir, path, r) != 0) return -1;
    double b, o;
    if (grid_override_load(dir, path, &b, &o)) { r->bpm = b; r->first_beat = o; r->user_grid = 1; }
    return 0;
}

int cache_load_raw(const char *dir, const char *path, AnalysisResult *r) {
    char fn[1200]; cache_file(dir, path, fn, sizeof fn);
    FILE *f = fopen(fn, "rb");
    if (!f) return -1;
    CacheHdr h;
    int ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, CACHE_MAGIC, 4) && h.ver == cache_ver() &&
             h.wave_cols <= (uint32_t)MAX_WAVE_COLS;
    if (ok) {
        memset(r, 0, sizeof *r);
        r->bpm = h.bpm; r->first_beat = h.first_beat; r->audio_start = h.audio_start;
        r->default_cue = h.default_cue; r->duration = h.duration; r->confidence = h.confidence;
        r->wave_gain = h.wave_gain; r->wave_cols = h.wave_cols;
        r->wave = malloc((size_t)h.wave_cols * NBANDS + 1);
        ok = fread(r->wave, NBANDS, h.wave_cols, f) == h.wave_cols;
        if (!ok) { free(r->wave); r->wave = NULL; }
        else key_trailer_read(f, r);
    }
    fclose(f);
    return ok ? 0 : -1;
}

/* the library's lists only need BPM / length: read the header, skip the waveform */
int cache_load_info(const char *dir, const char *path, AnalysisResult *r) {
    char fn[1200]; cache_file(dir, path, fn, sizeof fn);
    FILE *f = fopen(fn, "rb");
    if (!f) return -1;
    CacheHdr h;
    int ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, CACHE_MAGIC, 4) && h.ver == cache_ver() &&
             h.wave_cols <= (uint32_t)MAX_WAVE_COLS;
    if (!ok) { fclose(f); return -1; }
    memset(r, 0, sizeof *r);
    if (fseek(f, (long)(sizeof h + (size_t)h.wave_cols * NBANDS), SEEK_SET) == 0) key_trailer_read(f, r);
    fclose(f);
    r->bpm = h.bpm; r->first_beat = h.first_beat; r->audio_start = h.audio_start;
    r->default_cue = h.default_cue; r->duration = h.duration; r->confidence = h.confidence;
    r->wave_gain = h.wave_gain; r->wave_cols = h.wave_cols;
    double b, o;
    if (grid_override_load(dir, path, &b, &o)) { r->bpm = b; r->first_beat = o; r->user_grid = 1; }
    return 0;
}

void cache_save(const char *dir, const char *path, const AnalysisResult *r) {
    /* the library worker and a deck loader can save the same track at once
     * (cache_set_key too): each write gets its own temporary file */
    static _Atomic unsigned tmp_seq;
    char fn[1200], tmp[1300];
    cache_file(dir, path, fn, sizeof fn);
    snprintf(tmp, sizeof tmp, "%s.%u.tmp", fn, atomic_fetch_add(&tmp_seq, 1));
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    CacheHdr h; memset(&h, 0, sizeof h);
    memcpy(h.magic, CACHE_MAGIC, 4); h.ver = cache_ver();
    h.bpm = r->bpm; h.first_beat = r->first_beat; h.audio_start = r->audio_start;
    h.default_cue = r->default_cue; h.duration = r->duration; h.confidence = r->confidence;
    h.wave_gain = r->wave_gain; h.wave_cols = r->wave_cols;
    int ok = fwrite(&h, sizeof h, 1, f) == 1 &&
             (r->wave_cols == 0 || fwrite(r->wave, NBANDS, r->wave_cols, f) == (size_t)r->wave_cols);
    if (ok && r->key_done) {
        KeyTrailer kt; memcpy(kt.magic, KEY_MAGIC, 4); kt.key = r->key >= 0 && r->key <= 24 ? r->key : 0;
        ok = fwrite(&kt, sizeof kt, 1, f) == 1;
    }
    ok &= fclose(f) == 0;
    if (ok) plat_replace_file(tmp, fn); else remove(tmp);
}

void cache_set_key(const char *dir, const char *path, int key) {
    AnalysisResult r;
    if (cache_load_raw(dir, path, &r) != 0) return;       /* no cache (yet): the analysis writes one */
    r.key = key; r.key_done = 1;
    cache_save(dir, path, &r);
    free(r.wave);
}

/* ---- tracks ------------------------------------------------------------ */

extern _Atomic int g_loaders;          /* library.c pauses while > 0 */

void track_retain(Track *t) { if (t) atomic_fetch_add(&t->refs, 1); }

void track_release(Track *t) {
    if (!t) return;
    if (atomic_fetch_sub(&t->refs, 1) != 1) { atomic_store(&t->cancel, 1); return; }
    for (int i = 0; i < MAX_CHUNKS && t->chunk[i]; i++) free(t->chunk[i]);
    free(t->wave);
    free(t);
}

static void lower_priority(int niceness) {
    plat_lower_thread(niceness);
}

static void apply_result(Track *t, const AnalysisResult *r) {
    t->bpm = r->bpm; t->first_beat = r->first_beat; t->audio_start = r->audio_start;
    t->default_cue = r->default_cue; t->wave_gain = r->wave_gain;
    atomic_store_explicit(&t->analysed, r->bpm > 0 ? 1 : -1, memory_order_release);
}

static int loader_main(void *p) {
    Track *t = p;
    lower_priority(8);
    atomic_fetch_add(&g_loaders, 1);
    double t0 = now_seconds();
    int cached = atomic_load(&t->analysed) != 0;

    Decoder *dec = decoder_open(t->path, t->rate);
    if (!dec) {
        const char *why = decoder_error();
        if (why[0]) od2_log("load: cannot decode %s (%s)", t->path, why);
        else od2_log("load: cannot open %s", t->path);
        atomic_store(&t->decode_state, -1);
        atomic_fetch_sub(&g_loaders, 1);
        track_release(t);
        return 0;
    }
    Analyzer *an = cached ? NULL : analyzer_new(t->rate, t);
    if (an && t->key_need) analyzer_want_key(an, 1);
    KeyDet *kd = cached && t->key_need ? keydet_new(t->rate) : NULL;   /* analysis cached, key not: the key only */
    double kd_ms = 0;
    int16_t buf[4096 * 2];
    int64_t f = 0;
    while (!atomic_load(&t->cancel)) {
        int n = decoder_read(dec, buf, 4096);
        if (n <= 0) break;
        int64_t done = 0;
        while (done < n) {
            int64_t fr = f + done;
            int ci = (int)(fr >> CHUNK_SHIFT);
            if (ci >= MAX_CHUNKS) break;
            if (!t->chunk[ci]) t->chunk[ci] = malloc((size_t)CHUNK_FRAMES * 2 * sizeof(int16_t));
            int off = (int)(fr & CHUNK_MASK);
            int take = CHUNK_FRAMES - off; if (take > n - done) take = (int)(n - done);
            memcpy(t->chunk[ci] + off * 2, buf + done * 2, (size_t)take * 2 * sizeof(int16_t));
            done += take;
        }
        if (an) analyzer_feed(an, buf, (int)done);
        if (kd) { double k0 = now_seconds(); keydet_feed(kd, buf, (int)done); kd_ms += (now_seconds() - k0) * 1000; }
        f += done;
        atomic_store_explicit(&t->frames_ready, f, memory_order_release);
        if (done < n) break;                                /* too long */
    }
    decoder_close(dec);
    t->total_frames = f;
    int cancelled = atomic_load(&t->cancel);
    atomic_store_explicit(&t->decode_state, cancelled ? -1 : 1, memory_order_release);
    od2_log("load: %s decoded %.1f s of audio in %.2f s%s", t->title, (double)f / t->rate,
            now_seconds() - t0, cancelled ? " (cancelled)" : "");
    if (kd) {
        if (!cancelled) {
            double conf; double k0 = now_seconds();
            int key = keydet_finish(kd, &conf);
            kd_ms += (now_seconds() - k0) * 1000;
            cache_set_key(g_cache_dir, t->path, key);
            if (key && !atomic_load(&t->key_id)) { atomic_store(&t->key_src, KEYSRC_DETECTED); atomic_store(&t->key_id, key); }
            library_note_key(t->path, key, KEYSRC_DETECTED);
            char kb[8]; key_text_in(key, KEYN_CAMELOT, kb, sizeof kb);
            od2_log("key: %s -> %s (detected on load, %.0f ms, conf %.3f)", t->title, key ? kb : "none", kd_ms, conf);
        }
        keydet_free(kd);
    }

    if (an) {
        if (!cancelled) {
            AnalysisResult r;
            if (analyzer_finish(an, &r) == 0) {
                cache_save(g_cache_dir, t->path, &r);
                double gb, go;                      /* a hand-made grid wins */
                if (grid_override_load(g_cache_dir, t->path, &gb, &go)) { r.bpm = gb; r.first_beat = go; r.user_grid = 1; }
                apply_result(t, &r);
                if (r.key_done && r.key && !atomic_load(&t->key_id)) { atomic_store(&t->key_src, KEYSRC_DETECTED); atomic_store(&t->key_id, r.key); }
                library_note(t->path, &r);
                od2_log("analysis: %s  %.2f BPM  first beat %.3f s  cue %.3f s  (conf %.2f)",
                        t->title, r.bpm, r.first_beat, r.default_cue, r.confidence);
                if (r.key_done) { char kb[8]; key_text_in(r.key, KEYN_CAMELOT, kb, sizeof kb); od2_log("key: %s -> %s (detected with the analysis, conf %.3f)", t->title, r.key ? kb : "none", r.key_conf); }
            } else {
                t->audio_start = r.audio_start; t->default_cue = r.audio_start; t->wave_gain = r.wave_gain;
                atomic_store(&t->analysed, -1);
            }
            free(r.wave);
        }
        analyzer_free(an);
    }
    atomic_fetch_sub(&g_loaders, 1);
    track_release(t);
    return 0;
}

Track *track_load(const char *path, int rate, const char *cache_dir) { return track_load_named(path, rate, cache_dir, NULL, NULL); }

/* names: songs.tsv, then the list's names (a crate's #EXTINF; title NULL / "" = none), then the tags, then the file name */
Track *track_load_named(const char *path, int rate, const char *cache_dir, const char *artist, const char *title) {
    snprintf(g_cache_dir, sizeof g_cache_dir, "%s", cache_dir);
    Track *t = calloc(1, sizeof *t);
    snprintf(t->path, sizeof t->path, "%s", path);
    read_tags(path, t->title, sizeof t->title, t->artist, sizeof t->artist, t->key, sizeof t->key);
    if (title && title[0]) { str_copy(t->title, sizeof t->title, title); if (artist && artist[0]) str_copy(t->artist, sizeof t->artist, artist); }   /* no artist in the list: keep the tag's */
    songs_apply(path, t->title, sizeof t->title, t->artist, sizeof t->artist);
    t->rate = rate;
    t->wave_gain = 2.f;
    cues_load(cache_dir, t);
    t->wave = calloc((size_t)MAX_WAVE_COLS, NBANDS);
    atomic_store(&t->refs, 2);                       /* caller + loader */

    AnalysisResult r;
    int detected = 0, key_done = 0;
    if (cache_load(cache_dir, path, &r) == 0) {
        int n = r.wave_cols < MAX_WAVE_COLS ? r.wave_cols : MAX_WAVE_COLS;
        memcpy(t->wave, r.wave, (size_t)n * NBANDS);
        atomic_store(&t->wave_cols, n);
        apply_result(t, &r);
        detected = r.key; key_done = r.key_done;
        free(r.wave);
    }
    int src, key = key_resolve(t->key, path, detected, &src);   /* tag > Mixxx > detected */
    atomic_store(&t->key_id, key); atomic_store(&t->key_src, src);
    t->key_need = !key && !key_done;
    t->thread = SDL_CreateThread(loader_main, "od2-loader", t);
    if (t->thread) SDL_DetachThread(t->thread);
    else { atomic_store(&t->decode_state, -1); track_release(t); }
    return t;
}
