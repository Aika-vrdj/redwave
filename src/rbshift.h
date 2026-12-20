/* Redwave -- Copyright (C) 2026 Aika
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* C interface to the Rubber Band live pitch shifter (rbshift.cpp) */
#ifndef RBSHIFT_H
#define RBSHIFT_H
#ifdef __cplusplus
extern "C" {
#endif
#define RBS_BLOCK 512                              /* frames in and out of every rbs_run() */
#define RBS_PMIN  0.6                              /* pitches rbs_run() may be given: inside these it never allocates */
#define RBS_PMAX  1.7
typedef struct RbShift RbShift;
RbShift *rbs_new(int rate);                        /* stereo; allocates; NULL if it cannot */
void     rbs_free(RbShift *r);
/* audio thread: one block in, one block out (not the same buffers), pitch = output / input frequency */
void     rbs_run(RbShift *r, const float *const in[2], float *const out[2], double pitch)
#ifdef __cplusplus
noexcept
#endif
;
int      rbs_delay1(const RbShift *r);             /* frames the output is late at pitch 1 */
int      rbs_complaints(const RbShift *r);         /* messages the library wanted to print (a block that came out a sample or so short, mended) */
#ifdef __cplusplus
}
#endif
#endif
