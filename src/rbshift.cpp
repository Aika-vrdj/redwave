/* Redwave -- Copyright (C) 2026 Aika
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Rubber Band Library (third_party/rubberband, GPL-2.0-or-later) behind a small C
 * interface: the pitch shifter of the key engine (keyrb.c). This is also the one
 * compilation unit of the library: only its live pitch shifter and what that needs,
 * with the built-in FFT and resampler, no threads and no timing code.
 *
 * rbs_new() allocates everything (UI thread, before the audio runs). rbs_run() is
 * the audio thread's: from RBS_PMIN to RBS_PMAX it never allocates, locks, throws or
 * prints. That takes a warm-up at both limits: the library's resamplers grow their
 * buffers (an allocation, and 10-20 frames more delay, for good) whenever the pitch goes
 * further than it ever did. (The library's
 * own logger writes to stderr, so a silent one that only counts is put in its
 * place. Its reset() allocates: never used, the history is simply played out.) */
#define USE_BQRESAMPLER 1
#define NO_TIMING 1
#define NO_THREADING 1
#define NO_THREAD_CHECKS 1
#define USE_BUILTIN_FFT 1

#include "../third_party/rubberband/src/common/Log.cpp"
#include "../third_party/rubberband/src/common/Profiler.cpp"
#include "../third_party/rubberband/src/common/FFT.cpp"
#include "../third_party/rubberband/src/common/Resampler.cpp"
#include "../third_party/rubberband/src/common/BQResampler.cpp"
#include "../third_party/rubberband/src/common/Allocators.cpp"
#include "../third_party/rubberband/src/common/sysutils.cpp"
#include "../third_party/rubberband/src/common/mathmisc.cpp"
#include "../third_party/rubberband/src/finer/R3LiveShifter.cpp"
#include "../third_party/rubberband/src/RubberBandLiveShifter.cpp"

#include "rbshift.h"

using RubberBand::RubberBandLiveShifter;

namespace {
struct Quiet : public RubberBandLiveShifter::Logger {
    int n = 0, missing = 0;                       /* messages; samples the last block came out short */
    void log(const char *) override { n++; }
    void log(const char *, double) override { n++; }
    void log(const char *, double a, double b) override { n++; int m = int(a > b ? a - b : b - a); if (m > missing) missing = m; }
};
}

struct RbShift {
    std::shared_ptr<Quiet> log;
    std::unique_ptr<RubberBandLiveShifter> s;
    int delay1;
};

extern "C" RbShift *rbs_new(int rate) {
    try {
        std::unique_ptr<RbShift> r(new RbShift);
        r->log = std::make_shared<Quiet>();
        r->s.reset(new RubberBandLiveShifter(size_t(rate), 2, r->log, RubberBandLiveShifter::OptionWindowMedium));
        if (r->s->getBlockSize() != RBS_BLOCK) return nullptr;
        r->s->setPitchScale(1.0);
        r->delay1 = int(r->s->getStartDelay());
        float z[RBS_BLOCK] = { 0 }, o[2][RBS_BLOCK];
        const float *in[2] = { z, z }; float *out[2] = { o[0], o[1] };
        r->s->shift(in, out);                     /* past the first block, where setPitchScale() allocates */
        for (int i = 0; i < 4; i++)               /* both limits, twice each (two buffers take turns), then back */
            for (double p : { RBS_PMAX, RBS_PMAX * 0.999, RBS_PMIN, RBS_PMIN * 1.001 }) { r->s->setPitchScale(p); r->s->shift(in, out); }
        r->s->setPitchScale(1.0);
        for (int i = 0; i < 16; i++) r->s->shift(in, out);
        /* the delay as it now is, from where a click comes out (getStartDelay() leaves out what the
         * buffers grew by), then silence until it is all played out */
        float best = 0;
        for (int i = 0; i < 24; i++) {
            z[0] = i ? 0.f : 1.f;
            r->s->shift(in, out);
            for (int j = 0; j < RBS_BLOCK; j++)
                if (std::fabs(o[0][j]) > best) { best = std::fabs(o[0][j]); r->delay1 = i * RBS_BLOCK + j; }
        }
        r->log->n = 0;
        return r.release();
    } catch (...) { return nullptr; }
}
extern "C" void rbs_free(RbShift *r) { delete r; }

extern "C" void rbs_run(RbShift *r, const float *const in[2], float *const out[2], double pitch) noexcept {
    r->log->missing = 0;
    r->s->setPitchScale(pitch);
    r->s->shift(in, out);
    /* Right after some pitch changes the library's resampler comes out a sample or so short (and
     * says how many): draw the block's end on from the two samples before it, not a step to nothing. */
    int m = r->log->missing;
    if (m > 0 && m <= 8)
        for (int c = 0; c < 2; c++) {
            float *e = out[c] + RBS_BLOCK - m - 1, d = e[0] - e[-1];
            for (int i = 1; i <= m; i++) e[i] = e[0] + d * i;
        }
}
extern "C" int rbs_delay1(const RbShift *r) { return r->delay1; }
extern "C" int rbs_complaints(const RbShift *r) { return r->log->n; }
