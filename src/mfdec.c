/* Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later */
/* Windows Media Foundation decoding: anything Windows itself can play (MP4 / M4A /
 * AAC, WMA, and WebM / Opus / Ogg when the Web Media Extensions are installed),
 * for the files dr_mp3 / dr_flac / dr_wav do not read. track.c's decoder calls it
 * like the dr_* readers: open, read native-channel int16 frames, close.
 *
 * The Source Reader decodes the first audio stream only; every other stream (the
 * video of a music video) is deselected, so no video frame is ever decoded. Output
 * is asked for as 32-bit float (else 16-bit PCM) at the file's own rate and
 * channels; track.c resamples and folds to stereo as for the other formats.
 * The decoded samples are handed out back to back, as the dr_* readers do (the
 * Source Reader's timestamps are not used: WebM rounds them to milliseconds).
 * Start offset: MF ignores an MP4 / M4A edit list, so the AAC encoder's priming
 * samples (2048 in ffmpeg-made files) would stay in and put the beat grid 46 ms
 * late; the edit list's start is read here and that many frames are dropped, the
 * way ffmpeg does it. Opus pre-skip MF applies itself.
 *
 * Threads: the deck loaders, the library worker and the sampler loader decode;
 * each open initialises COM on its thread (multithreaded; a thread already in
 * single-threaded mode keeps it, which MF accepts) and the close undoes it.
 * MFStartup runs once per process (InitOnce: every caller waits for it to
 * finish). Never on the audio thread.
 * A file is sniffed first (its first bytes must look like a media container),
 * so a random file never reaches Media Foundation. The output format is read
 * after the first decoded sample (HE-AAC reports its real rate only then); a
 * format change later in the stream stops the track with a log line.
 * Other systems: an empty file (track.c keeps the old formats only). */
#if defined(_WIN32) && (!defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0601)
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0601                           /* Windows 7+: InitOnceExecuteOnce */
#endif
#include "od2.h"
#if defined(_WIN32)
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct MfDec {
    IMFSourceReader *rd;
    IMFByteStream   *bs;           /* the file, opened by us so a failed open can close it */
    IMFMediaSource  *src;          /* the demuxer, shut down by us */
    int      ch, rate, is_float, com, eof, opening;
    char     name[96];             /* for the log */
    char     err[96];              /* why fill() stopped, if it says */
    int64_t  skip;                 /* frames still to drop at the start (MP4 edit list) */
    int16_t *buf;                  /* decoded, not yet handed out (native channels) */
    int      buf_n, buf_off, buf_cap;
};

/* ---- MP4 / M4A edit list: where the first audio track's media starts ------ */
static uint64_t be(const unsigned char *p, int n) { uint64_t v = 0; while (n--) v = v << 8 | *p++; return v; }

/* the box of type t inside [from, to) of f: its payload start and end; 0 if none */
static int box_find(FILE *f, int64_t from, int64_t to, const char *t, int64_t *ps, int64_t *pe) {
    unsigned char h[16];
    for (int64_t at = from; at + 8 <= to; ) {
        if (_fseeki64(f, at, SEEK_SET) || fread(h, 1, 8, f) != 8) return 0;
        int64_t sz = (int64_t)be(h, 4), hl = 8;
        if (sz == 1) { if (fread(h + 8, 1, 8, f) != 8) return 0; sz = (int64_t)be(h + 8, 8); hl = 16; }
        else if (sz == 0) sz = to - at;
        if (sz < hl || sz > to - at) return 0;
        if (!memcmp(h + 4, t, 4)) { *ps = at + hl; *pe = at + sz; return 1; }
        at += sz;
    }
    return 0;
}

/* media start of the first sound track's first non-empty edit, in that track's
 * time scale (*scale); 0 when there is no edit list (most MP4 videos) */
static int64_t mp4_priming(const wchar_t *wp, uint32_t *scale) {
    FILE *f = _wfopen(wp, L"rb");
    if (!f) return 0;
    int64_t r = 0, ms, me, ts, te, a, b, c, d;
    _fseeki64(f, 0, SEEK_END); int64_t len = _ftelli64(f);
    if (box_find(f, 0, len, "moov", &ms, &me)) {
        for (int64_t at = ms; box_find(f, at, me, "trak", &ts, &te); at = te) {
            unsigned char h[40];
            if (!box_find(f, ts, te, "mdia", &a, &b) || !box_find(f, a, b, "hdlr", &c, &d) || d - c < 12) continue;
            if (_fseeki64(f, c + 8, SEEK_SET) || fread(h, 1, 4, f) != 4 || memcmp(h, "soun", 4)) continue;
            if (!box_find(f, a, b, "mdhd", &c, &d) || d - c < 24 || _fseeki64(f, c, SEEK_SET) || fread(h, 1, 1, f) != 1) break;
            int mv1 = h[0] == 1;
            if (d - c < (mv1 ? 32 : 24) || _fseeki64(f, c, SEEK_SET) || fread(h, 1, mv1 ? 32 : 24, f) != (size_t)(mv1 ? 32 : 24)) break;
            *scale = (uint32_t)(mv1 ? be(h + 20, 4) : be(h + 12, 4));
            if (box_find(f, ts, te, "edts", &a, &b) && box_find(f, a, b, "elst", &c, &d) && d - c >= 8 &&
                !_fseeki64(f, c, SEEK_SET) && fread(h, 1, 8, f) == 8) {
                int v1 = h[0] == 1; uint32_t n = (uint32_t)be(h + 4, 4);
                if ((int64_t)n * (v1 ? 20 : 12) > d - c - 8) n = 0;   /* the entries must fit in the box */
                for (uint32_t i = 0; i < n && i < 8; i++) {
                    if (fread(h, 1, v1 ? 20 : 12, f) != (size_t)(v1 ? 20 : 12)) break;
                    int64_t mt = v1 ? (int64_t)be(h + 8, 8) : (int64_t)(int32_t)be(h + 4, 4);
                    if (mt >= 0) { r = mt; break; }     /* -1: an empty edit (a delay), the next one has the start */
                }
            }
            break;                                    /* the first sound track only, as the Source Reader */
        }
    }
    fclose(f);
    return r;
}

/* MFStartup once per process. InitOnceExecuteOnce makes a second thread wait
 * until the first one's MFStartup has returned (and publishes g_mf_ok). There
 * is no MFShutdown: loader threads may still be decoding when the app quits,
 * and Windows frees it all with the process. */
static INIT_ONCE g_mf_once = INIT_ONCE_STATIC_INIT;
static BOOL g_mf_ok;
static BOOL CALLBACK mf_start_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    g_mf_ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    return TRUE;
}
static int mf_start(void) {
    return InitOnceExecuteOnce(&g_mf_once, mf_start_once, NULL, NULL) && g_mf_ok;
}

/* what the first bytes say the file is: a name whose extension picks MF's
 * demuxer for that content (an AAC file called .mp3 opens as AAC), "" for
 * media whose content says too little (ID3, AIFF: the file's own extension
 * decides), NULL for anything that is not an audio or video file, which then
 * never reaches MF. The hint matters: given a free choice MF tries every
 * demuxer, and the WebM one (Web Media Extensions) leaks handles each time. */
static const wchar_t *sniff(const unsigned char *h) {
    static const char *const BOX[] = { "ftyp", "moov", "mdat", "free", "skip", "wide", "pnot", "styp" };
    for (size_t i = 0; i < sizeof BOX / sizeof BOX[0]; i++) if (!memcmp(h + 4, BOX[i], 4)) return L"a.mp4";
    static const unsigned char ASF[8] = { 0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11 };
    if (!memcmp(h, "\x1a\x45\xdf\xa3", 4)) return L"a.webm";
    if (!memcmp(h, "OggS", 4)) return L"a.ogg";
    if (!memcmp(h, ASF, 8)) return L"a.wma";
    if (!memcmp(h, "RIFF", 4)) return L"a.wav";
    if (!memcmp(h, "fLaC", 4)) return L"a.flac";
    if (!memcmp(h, "ADIF", 4)) return L"a.aac";
    if (!memcmp(h, "FORM", 4)) return L"";
    if (h[0] == 0xFF && (h[1] & 0xF6) == 0xF0) return L"a.aac";   /* ADTS: sync, MPEG-4/2, layer 0 */
    if (h[0] == 0xFF && (h[1] & 0xE0) == 0xE0 && (h[1] & 0x06)) return L"a.mp3";   /* MPEG audio sync, layer not 00 */
    return NULL;
}

static const wchar_t *media_magic(const wchar_t *wp) {
    unsigned char h[16] = { 0 };
    FILE *f = _wfopen(wp, L"rb");
    if (!f) return NULL;
    _fseeki64(f, 0, SEEK_END);
    int64_t len = _ftelli64(f), at = 0;
    const wchar_t *r = NULL;
    for (int tags = 0; ; tags++) {
        memset(h, 0, sizeof h);
        if (_fseeki64(f, at, SEEK_SET) || fread(h, 1, sizeof h, f) < 12) { r = at ? L"" : NULL; break; }
        if (memcmp(h, "ID3", 3)) { r = sniff(h); if (!r && at) r = L""; break; }
        /* an ID3v2 tag (MP3, and AAC / ADTS too): look at what follows it */
        int64_t sz = (int64_t)(h[6] & 0x7F) << 21 | (h[7] & 0x7F) << 14 | (h[8] & 0x7F) << 7 | (h[9] & 0x7F);
        at += sz + 10 + (h[5] & 0x10 ? 10 : 0);
        if (at >= len || tags >= 3) { r = L""; break; }   /* larger than the file, or tag after tag: the extension decides */
    }
    fclose(f);
    return r;
}

static const char *hr_text(HRESULT hr) {
    switch (hr) {
    case (HRESULT)MF_E_UNSUPPORTED_BYTESTREAM_TYPE: return "unsupported container";
    case (HRESULT)MF_E_INVALIDMEDIATYPE:            return "no audio decoder";
    case (HRESULT)MF_E_TOPO_CODEC_NOT_FOUND:        return "no audio decoder";
    case (HRESULT)MF_E_NO_MORE_TYPES:               return "no audio decoder";
    case (HRESULT)MF_E_INVALIDSTREAMNUMBER:         return "no audio stream";
    case (HRESULT)MF_E_UNSUPPORTED_FORMAT:          return "unsupported format";
    case (HRESULT)HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND): return "file not found";
    default: return "cannot open";
    }
}

static void mf_free(MfDec *m) {
    if (!m) return;
    if (m->rd) IMFSourceReader_Release(m->rd);
    if (m->src) { IMFMediaSource_Shutdown(m->src); IMFMediaSource_Release(m->src); }
    if (m->bs) { IMFByteStream_Close(m->bs); IMFByteStream_Release(m->bs); }
    free(m->buf);
    if (m->com) CoUninitialize();
    free(m);
}

/* the reader's current output: channels, rate, float or PCM16; 0 if unusable */
static int read_type(MfDec *m, char *why, size_t wn) {
    IMFMediaType *cur = NULL;
    UINT32 c = 0, r = 0, bits = 0; GUID sub;
    int fl = m->is_float;
    if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(m->rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &cur))) {
        IMFMediaType_GetUINT32(cur, &MF_MT_AUDIO_NUM_CHANNELS, &c);
        IMFMediaType_GetUINT32(cur, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &r);
        IMFMediaType_GetUINT32(cur, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        if (SUCCEEDED(IMFMediaType_GetGUID(cur, &MF_MT_SUBTYPE, &sub))) fl = IsEqualGUID(&sub, &MFAudioFormat_Float);
        IMFMediaType_Release(cur);
    }
    if (c < 1 || c > 8 || r < 8000 || r > 384000 || (fl ? bits != 32 : bits != 16)) {
        if (why) snprintf(why, wn, "unusable output (%u ch, %u Hz, %u bits)", c, r, bits);
        return 0;
    }
    m->ch = (int)c; m->rate = (int)r; m->is_float = fl;
    return 1;
}

static int fill(MfDec *m);

MfDec *mfdec_open(const char *path, int *ch, int *rate, char *why, size_t wn) {
    if (why && wn) why[0] = 0;
    wchar_t wp[1100];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, (int)(sizeof wp / sizeof wp[0]))) { if (why) snprintf(why, wn, "bad path"); return NULL; }
    const wchar_t *hint = media_magic(wp);
    if (!hint) { if (why) snprintf(why, wn, "not an audio or video file"); return NULL; }
    if (!hint[0]) hint = wp;
    MfDec *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    const char *base = strrchr(path, '/'), *b2 = strrchr(path, '\\');
    if (b2 > base) base = b2;
    snprintf(m->name, sizeof m->name, "%s", base ? base + 1 : path);
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    m->com = SUCCEEDED(hr);                           /* RPC_E_CHANGED_MODE: already single-threaded here, fine */
    if (!mf_start()) { if (why) snprintf(why, wn, "Media Foundation is not available"); mf_free(m); return NULL; }
    IMFAttributes *at = NULL;
    if (SUCCEEDED(MFCreateAttributes(&at, 1)))
        IMFAttributes_SetUINT32(at, &MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, FALSE);
    /* byte stream, demuxer (by the sniffed content) and reader made one by one:
     * MFCreateSourceReaderFromURL leaked about 4 handles every time it failed
     * on a damaged file; here every piece is released (and the source shut
     * down) whatever happens */
    hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, wp, &m->bs);
    IMFSourceResolver *res = NULL;
    if (SUCCEEDED(hr)) hr = MFCreateSourceResolver(&res);
    if (SUCCEEDED(hr)) {
        MF_OBJECT_TYPE ot = MF_OBJECT_INVALID; IUnknown *obj = NULL;
        hr = IMFSourceResolver_CreateObjectFromByteStream(res, m->bs, hint, MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_READ, NULL, &ot, &obj);
        if (SUCCEEDED(hr)) {
            hr = IUnknown_QueryInterface(obj, &IID_IMFMediaSource, (void **)&m->src);
            IUnknown_Release(obj);
        }
        IMFSourceResolver_Release(res);
    }
    if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromMediaSource(m->src, at, &m->rd);
    if (at) IMFAttributes_Release(at);
    if (FAILED(hr)) { if (why) snprintf(why, wn, "%s (0x%08lx)", hr_text(hr), (unsigned long)hr); m->rd = NULL; mf_free(m); return NULL; }
    /* only the first audio stream: no video frame is ever decoded */
    IMFSourceReader_SetStreamSelection(m->rd, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    hr = IMFSourceReader_SetStreamSelection(m->rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (FAILED(hr)) { if (why) snprintf(why, wn, "no audio stream (0x%08lx)", (unsigned long)hr); mf_free(m); return NULL; }
    /* float, else 16-bit PCM, at the stream's own rate and channels */
    const GUID *subs[2] = { &MFAudioFormat_Float, &MFAudioFormat_PCM };
    HRESULT last = E_FAIL;
    for (int i = 0; i < 2; i++) {
        IMFMediaType *mt = NULL;
        if (FAILED(MFCreateMediaType(&mt))) break;
        IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
        IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, subs[i]);
        if (i == 1) IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        last = IMFSourceReader_SetCurrentMediaType(m->rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, mt);
        IMFMediaType_Release(mt);
        if (SUCCEEDED(last)) { m->is_float = i == 0; break; }
    }
    if (FAILED(last)) { if (why) snprintf(why, wn, "%s (0x%08lx)", hr_text(last), (unsigned long)last); mf_free(m); return NULL; }
    if (!read_type(m, why, wn)) { mf_free(m); return NULL; }
    /* decode the first sample now: HE-AAC (SBR) and some streams settle their
     * real rate / channels only then (CURRENTMEDIATYPECHANGED), and the caller
     * needs the final ones */
    m->opening = 1;
    int got = fill(m);
    m->opening = 0;
    if (!got) {
        if (why && !why[0]) snprintf(why, wn, "%s", m->err[0] ? m->err : "no audio decoded");
        mf_free(m); return NULL;
    }
    uint32_t scale = 0;
    int64_t pm = mp4_priming(wp, &scale);
    if (pm > 0 && scale) {
        m->skip = (int64_t)((double)pm * m->rate / scale + 0.5);
        if (m->skip > m->rate * 2) m->skip = 0;       /* not encoder priming (an edited clip): leave it */
        int k = m->skip < m->buf_n ? (int)m->skip : m->buf_n;   /* the first sample is already here */
        m->buf_off = k; m->skip -= k;
    }
    *ch = m->ch; *rate = m->rate;
    return m;
}

/* the next decoded sample into buf; 0 at the end */
static int fill(MfDec *m) {
    while (!m->eof) {
        DWORD idx = 0, flags = 0; LONGLONG ts = 0; IMFSample *s = NULL;
        HRESULT hr = IMFSourceReader_ReadSample(m->rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &idx, &flags, &ts, &s);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) { if (s) IMFSample_Release(s); m->eof = 1; break; }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) m->eof = 1;
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            int ch = m->ch, rate = m->rate, fl = m->is_float;
            char why[96] = "";
            if (!read_type(m, why, sizeof why)) {
                snprintf(m->err, sizeof m->err, "%s", why);
                od2_log("mfdec: %s: the audio format changed to one Redwave cannot use (%s): stopped", m->name, why);
                if (s) IMFSample_Release(s);
                m->eof = 1; break;
            }
            if (!m->opening && (m->ch != ch || m->rate != rate || m->is_float != fl)) {   /* the deck has its rate and channels already */
                od2_log("mfdec: %s: the audio format changed mid-track (%d ch %d Hz -> %d ch %d Hz): stopped there", m->name, ch, rate, m->ch, m->rate);
                m->ch = ch; m->rate = rate; m->is_float = fl;
                if (s) IMFSample_Release(s);
                m->eof = 1; break;
            }
        }
        if (!s) continue;                             /* a stream tick (a gap): nothing to hand out */
        IMFMediaBuffer *b = NULL; BYTE *p = NULL; DWORD len = 0;
        if (FAILED(IMFSample_ConvertToContiguousBuffer(s, &b)) || FAILED(IMFMediaBuffer_Lock(b, &p, NULL, &len))) {
            if (b) IMFMediaBuffer_Release(b);
            IMFSample_Release(s); continue;
        }
        int bps = m->is_float ? 4 : 2, n = (int)(len / (DWORD)(bps * m->ch));
        if (n > m->buf_cap) {
            int16_t *nb = realloc(m->buf, (size_t)n * m->ch * sizeof(int16_t));
            if (!nb) { IMFMediaBuffer_Unlock(b); IMFMediaBuffer_Release(b); IMFSample_Release(s); m->eof = 1; break; }
            m->buf = nb; m->buf_cap = n;
        }
        int ns = n * m->ch;
        if (m->is_float) {
            const float *f = (const float *)p;
            for (int i = 0; i < ns; i++) {
                float v = f[i] * 32768.f;
                if (v != v) v = 0.f;                  /* NaN -> silence */
                m->buf[i] = (int16_t)(v >= 32767.f ? 32767 : v <= -32768.f ? -32768 : lrintf(v));
            }
        } else memcpy(m->buf, p, (size_t)ns * sizeof(int16_t));
        IMFMediaBuffer_Unlock(b); IMFMediaBuffer_Release(b); IMFSample_Release(s);
        m->buf_n = n; m->buf_off = 0;
        if (n <= 0) continue;
        if (m->skip > 0) {                            /* priming at the start (MP4 edit list) */
            int k = m->skip < n ? (int)m->skip : n;
            m->buf_off = k; m->skip -= k;
        }
        if (m->buf_off < m->buf_n) return 1;
    }
    return 0;
}

int mfdec_read(MfDec *m, int16_t *out, int max) {
    int got = 0;
    while (got < max) {
        if (m->buf_off >= m->buf_n && !fill(m)) break;
        int k = m->buf_n - m->buf_off; if (k > max - got) k = max - got;
        memcpy(out + (size_t)got * m->ch, m->buf + (size_t)m->buf_off * m->ch, (size_t)k * m->ch * sizeof(int16_t));
        m->buf_off += k; got += k;
    }
    return got;
}

void mfdec_close(MfDec *m) { mf_free(m); }

#else
typedef int mfdec_unused;                             /* ISO C: no empty translation unit */
#endif
