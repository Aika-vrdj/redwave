/* Redwave -- Copyright (C) 2026 Aika
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Key engine RUBBER BAND: one deck's pitch shifter and its timeline (keyrb.c) */
#ifndef KEYRB_H
#define KEYRB_H
#include "od2.h"
#include "rbshift.h"

#define KR_RING 8192                               /* frames of timeline kept (power of two) */
#define KR_PRE  1024                               /* warm-up starts this many frames before the playhead */
#define KR_XF   512                                /* crossfade into / out of the shifter, frames */
#define KR_MIN  RBS_PMIN                           /* speeds and pitches outside these: CLASSIC */
#define KR_MAX  RBS_PMAX

enum { KR_OFF, KR_DRY, KR_WARM, KR_FADE, KR_RUN };

typedef struct KeyRb {
    struct RbShift *sh;
    int     rate;
    /* the feed: input frame i (counted from the warm-up's start) is the track at ring_w[i];
     * the shifter gives one frame out for each frame in, delay frames late */
    int64_t in_n, rd;                              /* frames fed (= produced); next output frame to play */
    double  fu, fw;                                /* feed head: unwrapped (ignores loop wraps), and in the track */
    double  ring_u[KR_RING], ring_w[KR_RING];
    float   out[2][KR_RING];                       /* the shifter's output, by output frame */
    double  blk_fs[KR_RING / 512], blk_sp[KR_RING / 512];   /* per fed block: its read step, the deck's speed */
    double  delay, p;                              /* in frames, gliding; pitch of the last block */
    double  nomu;                                  /* where the playhead should be now, unwrapped */
    double  speed, shift; int lock;                /* this sub-block's */
    int     l_on; double l_s, l_e;                 /* the loop the feed was made with */
    /* engine.c's state machine */
    int     state, cont;                           /* KR_*; the last block was this deck playing on */
    int     cover_ws;                              /* while warming up: 1 CLASSIC plays, 0 the plain track */
    double  pos_out;                               /* Deck.pos as the last block left it */
    int     load_seq;
    double  was_speed;                             /* the deck's speed in the last block */
    double  cv_pos;                                /* KR_FADE out of the plain track: its playhead */
    int     fade, unity;                           /* frames into the fade; frames at pitch 1 */
    float   tail[KR_XF * 2]; int tail_n;           /* the last frames of what was left, fading out under what took over */
    int     no_wrap;                               /* a tail is being made: it plays on past the loop's end */
    int     was_ws; double was_pitch;              /* the last block was CLASSIC's, at this pitch */
    int     reserve;                               /* frames always kept waiting (staggers the two decks) */
    unsigned n_warm, n_blocks;                     /* for the test log */
} KeyRb;

KeyRb *kr_new(int rate);                           /* NULL if it cannot allocate */
void   kr_free(KeyRb *k);
/* all below: audio thread, no allocation */
void   kr_begin(KeyRb *k, const Deck *d, double pos);  /* start warming up for a playhead at pos */
int    kr_ready(const KeyRb *k);                   /* warmed up: the output for now is there */
void   kr_block(KeyRb *k, const Deck *d);          /* feed and shift one block */
void   kr_start(KeyRb *k, double nominal);         /* the output takes over; nominal: the cover's playhead */
int    kr_level(const KeyRb *k);                   /* output frames waiting */
void   kr_pull(KeyRb *k, const Deck *d, float *o, int n);   /* n stereo frames out */
double kr_heard(const KeyRb *k, double *u);        /* track position of the next output frame; u: unwrapped */
int    kr_plain(const Deck *d, double *pos, double speed, float *o, int n);   /* the track itself at this speed (n <= 64), loops included; 1: wrapped */
int    kr_loop_ok(KeyRb *k, const Deck *d);        /* what was read ahead still fits the deck's loop (then the feed goes on with it) */
#endif
