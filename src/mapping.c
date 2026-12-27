/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* Button & MIDI mapping for the deck screen.
 *
 * Every deck-screen function is an action; pad buttons point at actions on
 * two layers (plain, and with SELECT held), and any action can also take one
 * MIDI note or CC. The default table is exactly the original fixed layout.
 * Two things stay fixed so the app can never lock you out: SELECT is the
 * layer key, SELECT + START quits, and BROWSE always keeps a pad button.
 *
 * MIDI bytes come from the platform backend in plat.c (ALSA raw MIDI on
 * Linux, WinMM on Windows, CoreMIDI on macOS) and are parsed here, once per
 * frame, without blocking. Plugging a controller in or out is noticed within
 * two seconds.
 */
#define _GNU_SOURCE
#include "od2.h"
#include "plat.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int      g_pad_map[2][B_COUNT];
MidiBind g_midi_map[NACT];
float    g_midi_fx[2];
static char g_path[1100];

/* hide = 1: left out of the Button & MIDI mapping menu (Redwave leaves out
 * actions most setups don't need). A hidden action still works from mapping.conf and
 * the pad defaults, and load / save keep it. */
static const struct { const char *key, *name; int deck, cont, hide; } ACT[NACT] = {
    [ACT_NONE]         = { "NONE", "--", -1, 0 },
    [ACT_A_CUE]        = { "A_CUE", "Deck A  CUE", 0, 0 },
    [ACT_A_PLAY]       = { "A_PLAY", "Deck A  PLAY / PAUSE", 0, 0 },
    [ACT_A_SYNC]       = { "A_SYNC", "Deck A  SYNC", 0, 0 },
    [ACT_A_LOOP]       = { "A_LOOP", "Deck A  LOOP on / off", 0, 0 },
    [ACT_A_LOOP_X2]    = { "A_LOOP_X2", "Deck A  loop x2", 0, 0 },
    [ACT_A_LOOP_HALF]  = { "A_LOOP_HALF", "Deck A  loop \xC3\xB7" "2", 0, 0 },
    [ACT_A_KEYLOCK]    = { "A_KEYLOCK", "Deck A  KEY LOCK", 0, 0, 1 },
    [ACT_A_HPF]        = { "A_HPF", "Deck A  HPF LOCK", 0, 0, 1 },
    [ACT_A_TEMPO0]     = { "A_TEMPO0", "Deck A  tempo to 0", 0, 0, 1 },
    [ACT_A_JUMP_FWD]   = { "A_JUMP_FWD", "Deck A  beat jump +16", 0, 0 },
    [ACT_A_JUMP_BACK]  = { "A_JUMP_BACK", "Deck A  beat jump -16", 0, 0 },
    [ACT_A_PFL]        = { "A_PFL", "Deck A  headphone cue", 0, 0 },
    [ACT_A_KILL_HI]    = { "A_KILL_HI", "Deck A  EQ HI kill", 0, 0 },
    [ACT_A_KILL_MID]   = { "A_KILL_MID", "Deck A  EQ MID kill", 0, 0 },
    [ACT_A_KILL_LOW]   = { "A_KILL_LOW", "Deck A  EQ LOW kill", 0, 0 },
    [ACT_A_EQ_RESET]   = { "A_EQ_RESET", "Deck A  EQ reset (flat)", 0, 0, 1 },
    [ACT_A_HOTCUE_1] = { "A_HOTCUE_1", "Deck A  hot cue 1", 0, 0 },
    [ACT_A_HOTCUE_2] = { "A_HOTCUE_2", "Deck A  hot cue 2", 0, 0 },
    [ACT_A_HOTCUE_3] = { "A_HOTCUE_3", "Deck A  hot cue 3", 0, 0 },
    [ACT_A_HOTCUE_4] = { "A_HOTCUE_4", "Deck A  hot cue 4", 0, 0 },
    [ACT_A_HOTCUE_5] = { "A_HOTCUE_5", "Deck A  hot cue 5", 0, 0 },
    [ACT_A_HOTCUE_6] = { "A_HOTCUE_6", "Deck A  hot cue 6", 0, 0 },
    [ACT_A_HOTCUE_7] = { "A_HOTCUE_7", "Deck A  hot cue 7", 0, 0 },
    [ACT_A_HOTCUE_8] = { "A_HOTCUE_8", "Deck A  hot cue 8", 0, 0 },
    [ACT_A_HOTCUE_DEL_1] = { "A_HOTCUE_DEL_1", "Deck A  delete hot cue 1", 0, 0 },
    [ACT_A_HOTCUE_DEL_2] = { "A_HOTCUE_DEL_2", "Deck A  delete hot cue 2", 0, 0 },
    [ACT_A_HOTCUE_DEL_3] = { "A_HOTCUE_DEL_3", "Deck A  delete hot cue 3", 0, 0 },
    [ACT_A_HOTCUE_DEL_4] = { "A_HOTCUE_DEL_4", "Deck A  delete hot cue 4", 0, 0 },
    [ACT_A_HOTCUE_DEL_5] = { "A_HOTCUE_DEL_5", "Deck A  delete hot cue 5", 0, 0 },
    [ACT_A_HOTCUE_DEL_6] = { "A_HOTCUE_DEL_6", "Deck A  delete hot cue 6", 0, 0 },
    [ACT_A_HOTCUE_DEL_7] = { "A_HOTCUE_DEL_7", "Deck A  delete hot cue 7", 0, 0 },
    [ACT_A_HOTCUE_DEL_8] = { "A_HOTCUE_DEL_8", "Deck A  delete hot cue 8", 0, 0 },
    [ACT_A_JOG_TOUCH] = { "A_JOG_TOUCH", "Deck A  jog top touch (MIDI note)", 0, 0 },
    [ACT_A_GRID_SNAP] = { "A_GRID_SNAP", "Deck A  beat grid: beat 1 on the playhead", 0, 0 },
    [ACT_A_GRID_UNDO] = { "A_GRID_UNDO", "Deck A  beat grid: undo the last snap", 0, 0, 1 },
    [ACT_A_BRAKE]     = { "A_BRAKE", "Deck A  vinyl brake (stop slowly)", 0, 0, 1 },
    [ACT_A_KEY_UP]    = { "A_KEY_UP", "Deck A  key +1 semitone", 0, 0 },
    [ACT_A_KEY_DOWN]  = { "A_KEY_DOWN", "Deck A  key -1 semitone", 0, 0 },
    [ACT_A_KEY_RESET] = { "A_KEY_RESET", "Deck A  key shift back to 0", 0, 0, 1 },
    [ACT_A_KEY_SYNC]  = { "A_KEY_SYNC", "Deck A  KEY SYNC (match deck B's key)", 0, 0 },
    [ACT_A_JUMP_FWD_8]  = { "A_JUMP_FWD_8", "Deck A  beat jump +8", 0, 0 },
    [ACT_A_JUMP_BACK_8] = { "A_JUMP_BACK_8", "Deck A  beat jump -8", 0, 0 },
    [ACT_A_SYNC_RESET]  = { "A_SYNC_RESET", "Deck A  RESET SYNC (sync off, own BPM and key)", 0, 0 },
    [ACT_A_BPM_UP]      = { "A_BPM_UP", "Deck A  tempo +1 BPM", 0, 0 },
    [ACT_A_BPM_DOWN]    = { "A_BPM_DOWN", "Deck A  tempo -1 BPM", 0, 0 },
    [ACT_B_CUE]        = { "B_CUE", "Deck B  CUE", 1, 0 },
    [ACT_B_PLAY]       = { "B_PLAY", "Deck B  PLAY / PAUSE", 1, 0 },
    [ACT_B_SYNC]       = { "B_SYNC", "Deck B  SYNC", 1, 0 },
    [ACT_B_LOOP]       = { "B_LOOP", "Deck B  LOOP on / off", 1, 0 },
    [ACT_B_LOOP_X2]    = { "B_LOOP_X2", "Deck B  loop x2", 1, 0 },
    [ACT_B_LOOP_HALF]  = { "B_LOOP_HALF", "Deck B  loop \xC3\xB7" "2", 1, 0 },
    [ACT_B_KEYLOCK]    = { "B_KEYLOCK", "Deck B  KEY LOCK", 1, 0, 1 },
    [ACT_B_HPF]        = { "B_HPF", "Deck B  HPF LOCK", 1, 0, 1 },
    [ACT_B_TEMPO0]     = { "B_TEMPO0", "Deck B  tempo to 0", 1, 0, 1 },
    [ACT_B_JUMP_FWD]   = { "B_JUMP_FWD", "Deck B  beat jump +16", 1, 0 },
    [ACT_B_JUMP_BACK]  = { "B_JUMP_BACK", "Deck B  beat jump -16", 1, 0 },
    [ACT_B_PFL]        = { "B_PFL", "Deck B  headphone cue", 1, 0 },
    [ACT_B_KILL_HI]    = { "B_KILL_HI", "Deck B  EQ HI kill", 1, 0 },
    [ACT_B_KILL_MID]   = { "B_KILL_MID", "Deck B  EQ MID kill", 1, 0 },
    [ACT_B_KILL_LOW]   = { "B_KILL_LOW", "Deck B  EQ LOW kill", 1, 0 },
    [ACT_B_EQ_RESET]   = { "B_EQ_RESET", "Deck B  EQ reset (flat)", 1, 0, 1 },
    [ACT_B_HOTCUE_1] = { "B_HOTCUE_1", "Deck B  hot cue 1", 1, 0 },
    [ACT_B_HOTCUE_2] = { "B_HOTCUE_2", "Deck B  hot cue 2", 1, 0 },
    [ACT_B_HOTCUE_3] = { "B_HOTCUE_3", "Deck B  hot cue 3", 1, 0 },
    [ACT_B_HOTCUE_4] = { "B_HOTCUE_4", "Deck B  hot cue 4", 1, 0 },
    [ACT_B_HOTCUE_5] = { "B_HOTCUE_5", "Deck B  hot cue 5", 1, 0 },
    [ACT_B_HOTCUE_6] = { "B_HOTCUE_6", "Deck B  hot cue 6", 1, 0 },
    [ACT_B_HOTCUE_7] = { "B_HOTCUE_7", "Deck B  hot cue 7", 1, 0 },
    [ACT_B_HOTCUE_8] = { "B_HOTCUE_8", "Deck B  hot cue 8", 1, 0 },
    [ACT_B_HOTCUE_DEL_1] = { "B_HOTCUE_DEL_1", "Deck B  delete hot cue 1", 1, 0 },
    [ACT_B_HOTCUE_DEL_2] = { "B_HOTCUE_DEL_2", "Deck B  delete hot cue 2", 1, 0 },
    [ACT_B_HOTCUE_DEL_3] = { "B_HOTCUE_DEL_3", "Deck B  delete hot cue 3", 1, 0 },
    [ACT_B_HOTCUE_DEL_4] = { "B_HOTCUE_DEL_4", "Deck B  delete hot cue 4", 1, 0 },
    [ACT_B_HOTCUE_DEL_5] = { "B_HOTCUE_DEL_5", "Deck B  delete hot cue 5", 1, 0 },
    [ACT_B_HOTCUE_DEL_6] = { "B_HOTCUE_DEL_6", "Deck B  delete hot cue 6", 1, 0 },
    [ACT_B_HOTCUE_DEL_7] = { "B_HOTCUE_DEL_7", "Deck B  delete hot cue 7", 1, 0 },
    [ACT_B_HOTCUE_DEL_8] = { "B_HOTCUE_DEL_8", "Deck B  delete hot cue 8", 1, 0 },
    [ACT_B_JOG_TOUCH] = { "B_JOG_TOUCH", "Deck B  jog top touch (MIDI note)", 1, 0 },
    [ACT_B_GRID_SNAP] = { "B_GRID_SNAP", "Deck B  beat grid: beat 1 on the playhead", 1, 0 },
    [ACT_B_GRID_UNDO] = { "B_GRID_UNDO", "Deck B  beat grid: undo the last snap", 1, 0, 1 },
    [ACT_B_BRAKE]     = { "B_BRAKE", "Deck B  vinyl brake (stop slowly)", 1, 0, 1 },
    [ACT_B_KEY_UP]    = { "B_KEY_UP", "Deck B  key +1 semitone", 1, 0 },
    [ACT_B_KEY_DOWN]  = { "B_KEY_DOWN", "Deck B  key -1 semitone", 1, 0 },
    [ACT_B_KEY_RESET] = { "B_KEY_RESET", "Deck B  key shift back to 0", 1, 0, 1 },
    [ACT_B_KEY_SYNC]  = { "B_KEY_SYNC", "Deck B  KEY SYNC (match deck A's key)", 1, 0 },
    [ACT_B_JUMP_FWD_8]  = { "B_JUMP_FWD_8", "Deck B  beat jump +8", 1, 0 },
    [ACT_B_JUMP_BACK_8] = { "B_JUMP_BACK_8", "Deck B  beat jump -8", 1, 0 },
    [ACT_B_SYNC_RESET]  = { "B_SYNC_RESET", "Deck B  RESET SYNC (sync off, own BPM and key)", 1, 0 },
    [ACT_B_BPM_UP]      = { "B_BPM_UP", "Deck B  tempo +1 BPM", 1, 0 },
    [ACT_B_BPM_DOWN]    = { "B_BPM_DOWN", "Deck B  tempo -1 BPM", 1, 0 },
    [ACT_XF_LEFT]      = { "XF_LEFT", "Crossfader towards A (hold slides)", -1, 0, 1 },
    [ACT_XF_RIGHT]     = { "XF_RIGHT", "Crossfader towards B (hold slides)", -1, 0, 1 },
    [ACT_XF_A]         = { "XF_A", "Crossfader hard A", -1, 0, 1 },
    [ACT_XF_B]         = { "XF_B", "Crossfader hard B", -1, 0, 1 },
    [ACT_XF_CENTRE]    = { "XF_CENTRE", "Crossfader centre", -1, 0, 1 },
    [ACT_ZOOM_IN]      = { "ZOOM_IN", "Waveform zoom in", -1, 0 },
    [ACT_ZOOM_OUT]     = { "ZOOM_OUT", "Waveform zoom out", -1, 0 },
    [ACT_QUANTIZE]     = { "QUANTIZE", "Quantize on / off", -1, 0, 1 },
    [ACT_BROWSER]      = { "BROWSER", "Open BROWSE", -1, 0, 1 },
    [ACT_SMP_1]        = { "SMP_1", "Sampler  slot 1 (current bank)", -1, 0 },
    [ACT_SMP_2]        = { "SMP_2", "Sampler  slot 2 (current bank)", -1, 0 },
    [ACT_SMP_3]        = { "SMP_3", "Sampler  slot 3 (current bank)", -1, 0 },
    [ACT_SMP_4]        = { "SMP_4", "Sampler  slot 4 (current bank)", -1, 0 },
    [ACT_SMP_5]        = { "SMP_5", "Sampler  slot 5 (current bank)", -1, 0 },
    [ACT_SMP_6]        = { "SMP_6", "Sampler  slot 6 (current bank)", -1, 0 },
    [ACT_SMP_7]        = { "SMP_7", "Sampler  slot 7 (current bank)", -1, 0 },
    [ACT_SMP_8]        = { "SMP_8", "Sampler  slot 8 (current bank)", -1, 0 },
    [ACT_SMP_9]        = { "SMP_9", "Sampler  slot 9 (current bank)", -1, 0 },
    [ACT_SMP_10]       = { "SMP_10", "Sampler  slot 10 (current bank)", -1, 0 },
    [ACT_SMP_11]       = { "SMP_11", "Sampler  slot 11 (current bank)", -1, 0 },
    [ACT_SMP_12]       = { "SMP_12", "Sampler  slot 12 (current bank)", -1, 0 },
    [ACT_SMP_13]       = { "SMP_13", "Sampler  slot 13 (current bank)", -1, 0 },
    [ACT_SMP_14]       = { "SMP_14", "Sampler  slot 14 (current bank)", -1, 0 },
    [ACT_SMP_15]       = { "SMP_15", "Sampler  slot 15 (current bank)", -1, 0 },
    [ACT_SMP_16]       = { "SMP_16", "Sampler  slot 16 (current bank)", -1, 0 },
    [ACT_SMP_BANK_NEXT] = { "SMP_BANK_NEXT", "Sampler  next bank", -1, 0 },
    [ACT_SMP_BANK_PREV] = { "SMP_BANK_PREV", "Sampler  previous bank", -1, 0 },
    [ACT_SMP_BANK_1]   = { "SMP_BANK_1", "Sampler  bank 1", -1, 0 },
    [ACT_SMP_BANK_2]   = { "SMP_BANK_2", "Sampler  bank 2", -1, 0 },
    [ACT_SMP_BANK_3]   = { "SMP_BANK_3", "Sampler  bank 3", -1, 0 },
    [ACT_SMP_BANK_4]   = { "SMP_BANK_4", "Sampler  bank 4", -1, 0 },
    [ACT_SMP_STOP_ALL] = { "SMP_STOP_ALL", "Sampler  stop all", -1, 0 },
    [ACT_BROWSE_UP]    = { "BROWSE_UP", "Browse  selection up", -1, 0, 1 },
    [ACT_BROWSE_DOWN]  = { "BROWSE_DOWN", "Browse  selection down", -1, 0, 1 },
    [ACT_BROWSE_ENTER] = { "BROWSE_ENTER", "Browse  open folder (knob press)", -1, 0 },
    [ACT_BROWSE_BACK]  = { "BROWSE_BACK", "Browse  parent folder", -1, 0 },
    [ACT_LOAD_A]       = { "LOAD_A", "Deck A  LOAD the selected track", 0, 0 },
    [ACT_LOAD_B]       = { "LOAD_B", "Deck B  LOAD the selected track", 1, 0 },
    [ACT_VIEW_SONGS]   = { "VIEW_SONGS", "Helper window: songs", -1, 0 },
    [ACT_VIEW_SAMPLES] = { "VIEW_SAMPLES", "Helper window: sampler pads", -1, 0 },
    [ACT_HELPER_TOGGLE] = { "HELPER_TOGGLE", "Helper window show / hide", -1, 0 },
    [ACT_WINDOW_SWITCH] = { "WINDOW_SWITCH", "Switch keyboard focus: decks / library window", -1, 0 },
    [ACT_CRATE_NEXT]   = { "CRATE_NEXT", "Library  next crate (FOLDERS, then the crates)", -1, 0 },
    [ACT_CRATE_PREV]   = { "CRATE_PREV", "Library  previous crate", -1, 0 },
    [ACT_XFADER]       = { "XFADER", "Crossfader (MIDI fader)", -1, 1 },
    [ACT_A_VOL]        = { "A_VOL", "Deck A  volume (MIDI fader)", 0, 1 },
    [ACT_B_VOL]        = { "B_VOL", "Deck B  volume (MIDI fader)", 1, 1 },
    [ACT_A_FX]         = { "A_FX", "Deck A  stick FX amount (MIDI knob)", 0, 1 },
    [ACT_B_FX]         = { "B_FX", "Deck B  stick FX amount (MIDI knob)", 1, 1 },
    [ACT_A_TEMPO]      = { "A_TEMPO", "Deck A  tempo (MIDI fader)", 0, 1 },
    [ACT_B_TEMPO]      = { "B_TEMPO", "Deck B  tempo (MIDI fader)", 1, 1 },
    [ACT_CUE_MIX]      = { "CUE_MIX", "Headphone cue / master mix (MIDI knob)", -1, 1 },
    [ACT_CUE_VOL]      = { "CUE_VOL", "Headphone level (MIDI knob)", -1, 1 },
    [ACT_A_EQ_HI]      = { "A_EQ_HI", "Deck A  EQ HI (MIDI knob)", 0, 1 },
    [ACT_A_EQ_MID]     = { "A_EQ_MID", "Deck A  EQ MID (MIDI knob)", 0, 1 },
    [ACT_A_EQ_LOW]     = { "A_EQ_LOW", "Deck A  EQ LOW (MIDI knob)", 0, 1 },
    [ACT_B_EQ_HI]      = { "B_EQ_HI", "Deck B  EQ HI (MIDI knob)", 1, 1 },
    [ACT_B_EQ_MID]     = { "B_EQ_MID", "Deck B  EQ MID (MIDI knob)", 1, 1 },
    [ACT_B_EQ_LOW]     = { "B_EQ_LOW", "Deck B  EQ LOW (MIDI knob)", 1, 1 },
    [ACT_SMP_GAIN]     = { "SMP_GAIN", "Sampler  level (MIDI knob)", -1, 1 },
    [ACT_A_TRIM]       = { "A_TRIM", "Deck A  TRIM / gain (MIDI knob)", 0, 1 },
    [ACT_B_TRIM]       = { "B_TRIM", "Deck B  TRIM / gain (MIDI knob)", 1, 1 },
    [ACT_A_JOG]        = { "A_JOG", "Deck A  jog wheel side (relative CC)", 0, 2 },
    [ACT_B_JOG]        = { "B_JOG", "Deck B  jog wheel side (relative CC)", 1, 2 },
    [ACT_A_JOG_TOP]    = { "A_JOG_TOP", "Deck A  jog top platter (relative CC)", 0, 2 },
    [ACT_B_JOG_TOP]    = { "B_JOG_TOP", "Deck B  jog top platter (relative CC)", 1, 2 },
    [ACT_A_JOG_SEARCH] = { "A_JOG_SEARCH", "Deck A  jog fast search (relative CC)", 0, 2 },
    [ACT_B_JOG_SEARCH] = { "B_JOG_SEARCH", "Deck B  jog fast search (relative CC)", 1, 2 },
    [ACT_BROWSE_SCROLL] = { "BROWSE_SCROLL", "Browse  scroll (rotary knob, relative CC)", -1, 2 },
    [ACT_CRATE_SCROLL] = { "CRATE_SCROLL", "Library  crate scroll (rotary knob, relative CC)", -1, 2 },
    /* Beat FX: one unit for deck A, B or both (fx.c) */
    [ACT_BFX_NEXT]      = { "BFX_NEXT", "Beat FX  FX SELECT: next effect", -1, 0 },
    [ACT_BFX_PREV]      = { "BFX_PREV", "Beat FX  previous effect (SHIFT + FX SELECT)", -1, 0 },
    [ACT_BFX_BEAT_DOWN] = { "BFX_BEAT_DOWN", "Beat FX  BEAT LEFT: shorter beat", -1, 0 },
    [ACT_BFX_BEAT_UP]   = { "BFX_BEAT_UP", "Beat FX  BEAT RIGHT: longer beat", -1, 0 },
    [ACT_BFX_ON]        = { "BFX_ON", "Beat FX  ON / OFF", -1, 0 },
    [ACT_BFX_RELEASE]   = { "BFX_RELEASE", "Beat FX  RELEASE FX: off now, no tail (SHIFT + ON / OFF)", -1, 0 },
    [ACT_BFX_LEVEL]     = { "BFX_LEVEL", "Beat FX  LEVEL / DEPTH (MIDI knob)", -1, 1 },
    [ACT_BFX_CH1]       = { "BFX_CH1", "Beat FX  channel switch: deck 1 (note on / off)", -1, 0 },
    [ACT_BFX_CH2]       = { "BFX_CH2", "Beat FX  channel switch: deck 2 (note on / off)", -1, 0 },
    [ACT_BFX_DECK_A]    = { "BFX_DECK_A", "Beat FX  on deck A", -1, 0 },
    [ACT_BFX_DECK_B]    = { "BFX_DECK_B", "Beat FX  on deck B", -1, 0 },
    [ACT_BFX_DECK_BOTH] = { "BFX_DECK_BOTH", "Beat FX  on decks A + B", -1, 0 },
    /* the FLX4 sends ON / OFF on 0x95 while its switch is on 2: a second note for the same thing */
    [ACT_BFX_ON_2]      = { "BFX_ON_2", "Beat FX  ON / OFF (second note)", -1, 0, 1 },
    [ACT_BFX_RELEASE_2] = { "BFX_RELEASE_2", "Beat FX  RELEASE FX (second note)", -1, 0, 1 },
    [ACT_BFX_CH3]       = { "BFX_CH3", "Beat FX  channel switch: 1&2 note (note on / off)", -1, 0, 1 },
    [ACT_BFX_ON_3]      = { "BFX_ON_3", "Beat FX  ON / OFF (third note)", -1, 0, 1 },
    [ACT_BFX_RELEASE_3] = { "BFX_RELEASE_3", "Beat FX  RELEASE FX (third note)", -1, 0, 1 },
    [ACT_A_TAP_BPM]     = { "A_TAP_BPM", "Deck A  TAP BPM (tap 8 beats: fixes a wrong BPM)", 0, 0 },
    [ACT_B_TAP_BPM]     = { "B_TAP_BPM", "Deck B  TAP BPM (tap 8 beats: fixes a wrong BPM)", 1, 0 },
};

/* Beat FX defaults: the Pioneer DDJ-FLX4's BEAT FX section (from the Mixxx DDJ-FLX4 mapping).
 * Part of the default mapping. A mapping.conf without the line "beatfx_defaults 1" (saved
 * before Beat FX existed) gets them on load too, each one only where that note / CC is free
 * (nothing is written then). Every save writes that line, so a binding cleared in the menu
 * stays cleared. */
/* grp: defaults that only make sense together are added together or not at all (a channel
 * switch with one flag, or ON / OFF without its RELEASE, would leave the unit half working) */
static const struct { int act; uint8_t type, ch, num, grp; } BFX_DEF[] = {
    { ACT_BFX_CH1, 1, 4, 0x10, 1 }, { ACT_BFX_CH2, 1, 5, 0x11, 1 },
    { ACT_BFX_NEXT, 1, 4, 0x63, 0 }, { ACT_BFX_PREV, 1, 4, 0x64, 0 },
    { ACT_BFX_BEAT_DOWN, 1, 4, 0x4A, 0 }, { ACT_BFX_BEAT_UP, 1, 4, 0x4B, 0 },
    { ACT_BFX_LEVEL, 2, 4, 0x02, 0 },
    { ACT_BFX_ON, 1, 4, 0x47, 2 }, { ACT_BFX_RELEASE, 1, 4, 0x43, 2 },
    { ACT_BFX_ON_2, 1, 5, 0x47, 2 }, { ACT_BFX_RELEASE_2, 1, 5, 0x43, 2 },
    /* in case the switch has a third MIDI channel for 1&2 (the DDJ-400 uses 0x96 0x14; unused on
     * the FLX4). No ON / RELEASE defaults there: on the FLX4 0x96 is the browse section (0x46 / 0x47
     * LOAD A / B); BFX_ON_3 / BFX_RELEASE_3 stay as hidden actions to learn */
    { ACT_BFX_CH3, 1, 6, 0x14, 3 },
};
#define NBFX_DEF (int)(sizeof BFX_DEF / sizeof BFX_DEF[0])
static int bfx_def_owner(int i) {                     /* the other action on this default's note / CC, or 0 */
    for (int b = 1; b < NACT; b++)
        if (b != BFX_DEF[i].act && g_midi_map[b].type == BFX_DEF[i].type && g_midi_map[b].ch == BFX_DEF[i].ch && g_midi_map[b].num == BFX_DEF[i].num) return b;
    return 0;
}
static void bfx_defaults(int log) {
    for (int i = 0; i < NBFX_DEF; i++) {
        int a = BFX_DEF[i].act, g = BFX_DEF[i].grp, used = 0, j = i;
        if (g_midi_map[a].type) continue;                 /* already bound: kept */
        if (g) {                                          /* a group: the first free note taken elsewhere stops all */
            for (int m = 0; m < NBFX_DEF && !used; m++)
                if (BFX_DEF[m].grp == g && !g_midi_map[BFX_DEF[m].act].type && (used = bfx_def_owner(m))) j = m;
        } else used = bfx_def_owner(i);
        if (used) {
            if (log) od2_log("mapping: Beat FX default for %s not added: %s %d ch %d is %s%s", ACT[a].key,
                             BFX_DEF[j].type == 1 ? "note" : "cc", BFX_DEF[j].num, BFX_DEF[j].ch + 1, ACT[used].key,
                             j != i ? " (its group goes together)" : "");
            continue;
        }
        g_midi_map[a].type = BFX_DEF[i].type; g_midi_map[a].ch = BFX_DEF[i].ch; g_midi_map[a].num = BFX_DEF[i].num;
        if (log) od2_log("mapping: Beat FX default added: %s %d ch %d -> %s", BFX_DEF[i].type == 1 ? "note" : "cc",
                         BFX_DEF[i].num, BFX_DEF[i].ch + 1, ACT[a].key);
    }
}

const char *action_name(int a) { return a > 0 && a < NACT ? ACT[a].name : "--"; }
int action_deck(int a) { return a > 0 && a < NACT ? ACT[a].deck : -1; }
int action_continuous(int a) { return a > 0 && a < NACT ? ACT[a].cont : 0; }
int action_hidden(int a) { return a > 0 && a < NACT ? ACT[a].hide : 0; }
const char *mapping_action_key(int a) { return a > 0 && a < NACT ? ACT[a].key : "NONE"; }

/* the mapping menu's rows: 0 = restore the defaults, then every action that is not hidden,
 * in MENU_ORDER (by what it is for, not by the enum, whose numbers stay as they are). Every
 * action is listed exactly once, hidden ones too: a hidden one is placed after the shown one
 * whose row it lands on. menu_build() checks the list; an action missing from it is still
 * shown, at the end, with a line in the log. */
static const int MENU_ORDER[] = {
    ACT_A_CUE, ACT_A_PLAY, ACT_A_PFL,
    ACT_A_SYNC, ACT_A_SYNC_RESET, ACT_A_BPM_UP, ACT_A_BPM_DOWN, ACT_A_TEMPO, ACT_A_TEMPO0,
    ACT_A_JUMP_BACK, ACT_A_JUMP_BACK_8, ACT_A_JUMP_FWD_8, ACT_A_JUMP_FWD,
    ACT_A_LOOP, ACT_A_LOOP_HALF, ACT_A_LOOP_X2,
    ACT_A_HOTCUE_1, ACT_A_HOTCUE_2, ACT_A_HOTCUE_3, ACT_A_HOTCUE_4, ACT_A_HOTCUE_5, ACT_A_HOTCUE_6, ACT_A_HOTCUE_7, ACT_A_HOTCUE_8,
    ACT_A_HOTCUE_DEL_1, ACT_A_HOTCUE_DEL_2, ACT_A_HOTCUE_DEL_3, ACT_A_HOTCUE_DEL_4,
    ACT_A_HOTCUE_DEL_5, ACT_A_HOTCUE_DEL_6, ACT_A_HOTCUE_DEL_7, ACT_A_HOTCUE_DEL_8,
    ACT_A_KEY_DOWN, ACT_A_KEY_UP, ACT_A_KEY_SYNC, ACT_A_KEY_RESET, ACT_A_KEYLOCK,
    ACT_A_VOL, ACT_A_TRIM, ACT_A_EQ_HI, ACT_A_EQ_MID, ACT_A_EQ_LOW, ACT_A_EQ_RESET,
    ACT_A_KILL_HI, ACT_A_KILL_MID, ACT_A_KILL_LOW, ACT_A_FX, ACT_A_HPF,
    ACT_A_JOG, ACT_A_JOG_TOP, ACT_A_JOG_SEARCH, ACT_A_JOG_TOUCH, ACT_A_BRAKE,
    ACT_A_GRID_SNAP, ACT_A_GRID_UNDO, ACT_A_TAP_BPM,
    ACT_B_CUE, ACT_B_PLAY, ACT_B_PFL,
    ACT_B_SYNC, ACT_B_SYNC_RESET, ACT_B_BPM_UP, ACT_B_BPM_DOWN, ACT_B_TEMPO, ACT_B_TEMPO0,
    ACT_B_JUMP_BACK, ACT_B_JUMP_BACK_8, ACT_B_JUMP_FWD_8, ACT_B_JUMP_FWD,
    ACT_B_LOOP, ACT_B_LOOP_HALF, ACT_B_LOOP_X2,
    ACT_B_HOTCUE_1, ACT_B_HOTCUE_2, ACT_B_HOTCUE_3, ACT_B_HOTCUE_4, ACT_B_HOTCUE_5, ACT_B_HOTCUE_6, ACT_B_HOTCUE_7, ACT_B_HOTCUE_8,
    ACT_B_HOTCUE_DEL_1, ACT_B_HOTCUE_DEL_2, ACT_B_HOTCUE_DEL_3, ACT_B_HOTCUE_DEL_4,
    ACT_B_HOTCUE_DEL_5, ACT_B_HOTCUE_DEL_6, ACT_B_HOTCUE_DEL_7, ACT_B_HOTCUE_DEL_8,
    ACT_B_KEY_DOWN, ACT_B_KEY_UP, ACT_B_KEY_SYNC, ACT_B_KEY_RESET, ACT_B_KEYLOCK,
    ACT_B_VOL, ACT_B_TRIM, ACT_B_EQ_HI, ACT_B_EQ_MID, ACT_B_EQ_LOW, ACT_B_EQ_RESET,
    ACT_B_KILL_HI, ACT_B_KILL_MID, ACT_B_KILL_LOW, ACT_B_FX, ACT_B_HPF,
    ACT_B_JOG, ACT_B_JOG_TOP, ACT_B_JOG_SEARCH, ACT_B_JOG_TOUCH, ACT_B_BRAKE,
    ACT_B_GRID_SNAP, ACT_B_GRID_UNDO, ACT_B_TAP_BPM,
    ACT_SMP_1, ACT_SMP_2, ACT_SMP_3, ACT_SMP_4, ACT_SMP_5, ACT_SMP_6, ACT_SMP_7, ACT_SMP_8,
    ACT_SMP_9, ACT_SMP_10, ACT_SMP_11, ACT_SMP_12, ACT_SMP_13, ACT_SMP_14, ACT_SMP_15, ACT_SMP_16,
    ACT_SMP_BANK_NEXT, ACT_SMP_BANK_PREV, ACT_SMP_BANK_1, ACT_SMP_BANK_2, ACT_SMP_BANK_3, ACT_SMP_BANK_4,
    ACT_SMP_STOP_ALL, ACT_SMP_GAIN,
    ACT_BROWSE_SCROLL, ACT_BROWSE_UP, ACT_BROWSE_DOWN, ACT_BROWSE_ENTER, ACT_BROWSE_BACK, ACT_LOAD_A, ACT_LOAD_B,
    ACT_CRATE_NEXT, ACT_CRATE_PREV, ACT_CRATE_SCROLL, ACT_VIEW_SONGS, ACT_VIEW_SAMPLES, ACT_HELPER_TOGGLE,
    ACT_BFX_NEXT, ACT_BFX_PREV, ACT_BFX_BEAT_DOWN, ACT_BFX_BEAT_UP, ACT_BFX_ON, ACT_BFX_ON_2, ACT_BFX_ON_3,
    ACT_BFX_RELEASE, ACT_BFX_RELEASE_2, ACT_BFX_RELEASE_3, ACT_BFX_LEVEL,
    ACT_BFX_CH1, ACT_BFX_CH2, ACT_BFX_CH3, ACT_BFX_DECK_A, ACT_BFX_DECK_B, ACT_BFX_DECK_BOTH,
    ACT_XFADER, ACT_XF_LEFT, ACT_XF_RIGHT, ACT_XF_A, ACT_XF_B, ACT_XF_CENTRE,
    ACT_CUE_MIX, ACT_CUE_VOL, ACT_ZOOM_IN, ACT_ZOOM_OUT, ACT_QUANTIZE, ACT_BROWSER, ACT_WINDOW_SWITCH,
};
_Static_assert(sizeof MENU_ORDER / sizeof MENU_ORDER[0] == NACT - 1, "MENU_ORDER: every action once");
static int g_menu_n, g_menu_act[NACT], g_menu_row[NACT];   /* rows (0 = restore); action -> row */
static void menu_build(void) {
    if (g_menu_n) return;
    int seen[NACT] = { 0 }, row = 0, bad = 0;
    g_menu_act[0] = 0; g_menu_n = 1;
    for (size_t i = 0; i < sizeof MENU_ORDER / sizeof MENU_ORDER[0]; i++) {
        int a = MENU_ORDER[i];
        if (a <= 0 || a >= NACT || seen[a]++) { od2_log("mapping: MENU_ORDER: action %d listed twice or out of range", a); bad = 1; continue; }
        if (!ACT[a].hide) { row = g_menu_n; g_menu_act[g_menu_n++] = a; }
        g_menu_row[a] = row;
    }
    for (int a = 1; a < NACT; a++) if (!seen[a]) {    /* never lose an action: at the end */
        od2_log("mapping: MENU_ORDER: %s is missing (shown at the end)", ACT[a].key); bad = 1;
        if (!ACT[a].hide) row = g_menu_n, g_menu_act[g_menu_n++] = a;
        g_menu_row[a] = row;
    }
    if (bad) od2_log("mapping: MENU_ORDER needs fixing (src/mapping.c)");
}
int mapping_menu_rows(void) { menu_build(); return g_menu_n; }
int mapping_menu_act(int row) { menu_build(); return row > 0 && row < g_menu_n ? g_menu_act[row] : 0; }
int mapping_menu_row(int act) { menu_build(); return act > 0 && act < NACT ? g_menu_row[act] : 0; }   /* a hidden action: the row of the shown one before it */

/* the original fixed layout */
void mapping_defaults(void) {
    memset(g_pad_map, 0, sizeof g_pad_map);
    int *p = g_pad_map[0], *s = g_pad_map[1];
    p[B_Y] = ACT_A_CUE;  p[B_X] = ACT_A_PLAY;  p[B_B] = ACT_B_CUE;  p[B_A] = ACT_B_PLAY;
    p[B_L1] = ACT_A_SYNC; p[B_R1] = ACT_B_SYNC; p[B_L2] = ACT_A_LOOP; p[B_R2] = ACT_B_LOOP;
    p[B_LEFT] = ACT_XF_LEFT; p[B_RIGHT] = ACT_XF_RIGHT; p[B_UP] = ACT_ZOOM_IN; p[B_DOWN] = ACT_ZOOM_OUT;
    p[B_START] = ACT_BROWSER; p[B_L3] = ACT_A_JUMP_FWD; p[B_R3] = ACT_B_JUMP_FWD;
    s[B_Y] = ACT_A_KEYLOCK; s[B_X] = ACT_A_HPF; s[B_B] = ACT_B_KEYLOCK; s[B_A] = ACT_B_HPF;
    s[B_L1] = ACT_A_LOOP_X2; s[B_L2] = ACT_A_LOOP_HALF; s[B_R1] = ACT_B_LOOP_X2; s[B_R2] = ACT_B_LOOP_HALF;
    s[B_LEFT] = ACT_XF_A; s[B_RIGHT] = ACT_XF_B; s[B_DOWN] = ACT_XF_CENTRE; s[B_UP] = ACT_QUANTIZE;
    s[B_L3] = ACT_A_TEMPO0; s[B_R3] = ACT_B_TEMPO0;
    memset(g_midi_map, 0, sizeof g_midi_map);
    bfx_defaults(0);                                  /* the DDJ-FLX4's BEAT FX section */
}

/* ---- doing things -------------------------------------------------------- */
static const float ZOOMS[] = { 2, 3, 4, 6, 8, 12, 16 };

static void zoom_step(int dir) {
    int z = 3;
    for (int i = 0; i < 7; i++) if (fabsf(ZOOMS[i] - g_ui.zoom) < 0.01f) z = i;
    z += dir; if (z < 0) z = 0; if (z > 6) z = 6;
    g_ui.zoom = ZOOMS[z];
    ui_toast("ZOOM %g s", g_ui.zoom);
}

static void pfl_toggle(int k) {
    g_eng.pfl[k] = !g_eng.pfl[k];
    ui_toast("DECK %c HEADPHONE CUE %s", 'A' + k, g_eng.pfl[k] ? "ON" : "OFF");
}

static const char *BAND[3] = { "HI", "MID", "LOW" };
static void eq_kill(int k, int band) {
    Deck *d = &g_eng.deck[k];
    d->eq_kill[band] = !d->eq_kill[band];
    ui_toast("DECK %c  %s %s", 'A' + k, BAND[band], d->eq_kill[band] ? "KILLED" : "BACK");
}
static void eq_reset(int k) {
    Deck *d = &g_eng.deck[k];
    for (int b = 0; b < 3; b++) { d->eq[b] = 0.5f; d->eq_kill[b] = 0; }
    ui_toast("DECK %c  EQ FLAT", 'A' + k);
}

static void action_down(int a) {
    Deck *A = &g_eng.deck[0], *B = &g_eng.deck[1];
    switch (a) {
    case ACT_A_CUE: deck_cue_down(A); break;          case ACT_B_CUE: deck_cue_down(B); break;
    case ACT_A_PLAY: deck_play(A); break;             case ACT_B_PLAY: deck_play(B); break;
    case ACT_A_SYNC: deck_sync_toggle(A); break;      case ACT_B_SYNC: deck_sync_toggle(B); break;
    case ACT_A_LOOP: deck_loop_toggle(A); break;      case ACT_B_LOOP: deck_loop_toggle(B); break;
    case ACT_A_LOOP_X2: deck_loop_scale(A, 2.f); break;   case ACT_B_LOOP_X2: deck_loop_scale(B, 2.f); break;
    case ACT_A_LOOP_HALF: deck_loop_scale(A, .5f); break; case ACT_B_LOOP_HALF: deck_loop_scale(B, .5f); break;
    case ACT_A_KEYLOCK: deck_keylock_toggle(A); break; case ACT_B_KEYLOCK: deck_keylock_toggle(B); break;
    case ACT_A_HPF: deck_hpf_toggle(A); break;        case ACT_B_HPF: deck_hpf_toggle(B); break;
    case ACT_A_TEMPO0: deck_tempo_reset(A); break;    case ACT_B_TEMPO0: deck_tempo_reset(B); break;
    case ACT_A_JUMP_FWD: deck_beat_jump(A, 16); break; case ACT_B_JUMP_FWD: deck_beat_jump(B, 16); break;
    case ACT_A_JUMP_BACK: deck_beat_jump(A, -16); break; case ACT_B_JUMP_BACK: deck_beat_jump(B, -16); break;
    case ACT_A_JUMP_FWD_8: deck_beat_jump(A, 8); break; case ACT_B_JUMP_FWD_8: deck_beat_jump(B, 8); break;
    case ACT_A_JUMP_BACK_8: deck_beat_jump(A, -8); break; case ACT_B_JUMP_BACK_8: deck_beat_jump(B, -8); break;
    case ACT_A_SYNC_RESET: deck_sync_reset(A); break; case ACT_B_SYNC_RESET: deck_sync_reset(B); break;
    case ACT_A_BPM_UP: deck_bpm_step(A, +1); break;   case ACT_B_BPM_UP: deck_bpm_step(B, +1); break;
    case ACT_A_BPM_DOWN: deck_bpm_step(A, -1); break; case ACT_B_BPM_DOWN: deck_bpm_step(B, -1); break;
    case ACT_A_PFL: pfl_toggle(0); break;             case ACT_B_PFL: pfl_toggle(1); break;
    case ACT_A_KILL_HI: eq_kill(0, 0); break;         case ACT_B_KILL_HI: eq_kill(1, 0); break;
    case ACT_A_KILL_MID: eq_kill(0, 1); break;        case ACT_B_KILL_MID: eq_kill(1, 1); break;
    case ACT_A_KILL_LOW: eq_kill(0, 2); break;        case ACT_B_KILL_LOW: eq_kill(1, 2); break;
    case ACT_A_EQ_RESET: eq_reset(0); break;          case ACT_B_EQ_RESET: eq_reset(1); break;
    case ACT_XF_LEFT:  g_eng.xfade -= 0.05f; if (g_eng.xfade < 0) g_eng.xfade = 0; break;
    case ACT_XF_RIGHT: g_eng.xfade += 0.05f; if (g_eng.xfade > 1) g_eng.xfade = 1; break;
    case ACT_XF_A: g_eng.xfade = 0.f; ui_toast("CROSSFADER: A"); break;
    case ACT_XF_B: g_eng.xfade = 1.f; ui_toast("CROSSFADER: B"); break;
    case ACT_XF_CENTRE: g_eng.xfade = .5f; ui_toast("CROSSFADER: centre"); break;
    case ACT_ZOOM_IN: zoom_step(-1); break;
    case ACT_ZOOM_OUT: zoom_step(+1); break;
    case ACT_QUANTIZE: g_eng.quantize = !g_eng.quantize; g_set.quantize = g_eng.quantize; ui_toast("QUANTIZE %s", g_eng.quantize ? "ON" : "OFF"); break;
    case ACT_BROWSER: g_ui.browser = 1; break;
    case ACT_SMP_BANK_NEXT: sampler_bank(g_smp_bank + 1); break;
    case ACT_SMP_BANK_PREV: sampler_bank(g_smp_bank - 1); break;
    case ACT_SMP_BANK_1: case ACT_SMP_BANK_2: case ACT_SMP_BANK_3: case ACT_SMP_BANK_4: sampler_bank(a - ACT_SMP_BANK_1); break;
    case ACT_SMP_STOP_ALL: sampler_stop_all(); break;
    case ACT_A_JOG_TOUCH: deck_jog_touch(A, 1); break;
    case ACT_B_JOG_TOUCH: deck_jog_touch(B, 1); break;
    case ACT_A_GRID_SNAP: deck_grid_snap(0); break;   case ACT_B_GRID_SNAP: deck_grid_snap(1); break;
    case ACT_A_GRID_UNDO: deck_grid_undo(0); break;   case ACT_B_GRID_UNDO: deck_grid_undo(1); break;
    case ACT_A_TAP_BPM: deck_tap_bpm(0); break;       case ACT_B_TAP_BPM: deck_tap_bpm(1); break;
    case ACT_BROWSE_UP: helper_step(-1); break;
    case ACT_BROWSE_DOWN: helper_step(+1); break;
    case ACT_BROWSE_ENTER: browse_open(); break;
    case ACT_BROWSE_BACK: browse_back(); break;
    case ACT_LOAD_A: browse_load(0); break;
    case ACT_LOAD_B: browse_load(1); break;
    case ACT_VIEW_SONGS: helper_set_view(0); break;
    case ACT_VIEW_SAMPLES: helper_set_view(1); break;
    case ACT_HELPER_TOGGLE: helper_toggle(); break;
    case ACT_WINDOW_SWITCH: helper_focus_switch(); break;
    case ACT_CRATE_NEXT: source_step(+1, 1); break;
    case ACT_CRATE_PREV: source_step(-1, 1); break;
    case ACT_A_BRAKE: deck_brake(A); break;           case ACT_B_BRAKE: deck_brake(B); break;
    case ACT_A_KEY_UP: deck_key_shift(A, +1); break;  case ACT_B_KEY_UP: deck_key_shift(B, +1); break;
    case ACT_A_KEY_DOWN: deck_key_shift(A, -1); break; case ACT_B_KEY_DOWN: deck_key_shift(B, -1); break;
    case ACT_A_KEY_RESET: deck_key_reset(A); break;   case ACT_B_KEY_RESET: deck_key_reset(B); break;
    case ACT_A_KEY_SYNC: deck_key_sync(A); break;     case ACT_B_KEY_SYNC: deck_key_sync(B); break;
    case ACT_BFX_NEXT: bfx_select(+1); break;         case ACT_BFX_PREV: bfx_select(-1); break;
    case ACT_BFX_BEAT_UP: bfx_beat(+1); break;        case ACT_BFX_BEAT_DOWN: bfx_beat(-1); break;
    case ACT_BFX_ON: case ACT_BFX_ON_2: case ACT_BFX_ON_3: bfx_toggle(); break;
    case ACT_BFX_RELEASE: case ACT_BFX_RELEASE_2: case ACT_BFX_RELEASE_3: bfx_release(); break;
    case ACT_BFX_CH1: bfx_channel(0, 1); break;      case ACT_BFX_CH2: bfx_channel(1, 1); break;
    case ACT_BFX_CH3: bfx_channel(2, 1); break;
    case ACT_BFX_DECK_A: bfx_route(1); break;         case ACT_BFX_DECK_B: bfx_route(2); break;
    case ACT_BFX_DECK_BOTH: bfx_route(3); break;
    default:
        if (a >= ACT_SMP_1 && a <= ACT_SMP_16) sampler_trigger(a - ACT_SMP_1);   /* one-shot: release does nothing */
        else if (a >= ACT_A_HOTCUE_1 && a <= ACT_A_HOTCUE_8) deck_hotcue(A, a - ACT_A_HOTCUE_1);
        else if (a >= ACT_B_HOTCUE_1 && a <= ACT_B_HOTCUE_8) deck_hotcue(B, a - ACT_B_HOTCUE_1);
        else if (a >= ACT_A_HOTCUE_DEL_1 && a <= ACT_A_HOTCUE_DEL_8) deck_hotcue_delete(A, a - ACT_A_HOTCUE_DEL_1);
        else if (a >= ACT_B_HOTCUE_DEL_1 && a <= ACT_B_HOTCUE_DEL_8) deck_hotcue_delete(B, a - ACT_B_HOTCUE_DEL_1);
        break;
    }
}

static void action_up(int a) {
    if (a == ACT_A_CUE) deck_cue_up(&g_eng.deck[0]);
    else if (a == ACT_B_CUE) deck_cue_up(&g_eng.deck[1]);
    else if (a == ACT_A_JOG_TOUCH) deck_jog_touch(&g_eng.deck[0], 0);
    else if (a == ACT_B_JOG_TOUCH) deck_jog_touch(&g_eng.deck[1], 0);
    else if (a >= ACT_A_HOTCUE_1 && a <= ACT_A_HOTCUE_8) deck_hotcue_up(&g_eng.deck[0], a - ACT_A_HOTCUE_1);   /* ends a hold-to-preview */
    else if (a >= ACT_B_HOTCUE_1 && a <= ACT_B_HOTCUE_8) deck_hotcue_up(&g_eng.deck[1], a - ACT_B_HOTCUE_1);
    /* SHIFT pressed mid-hold: the FLX4 sends the pad's release as the delete pad's note off */
    else if (a >= ACT_A_HOTCUE_DEL_1 && a <= ACT_A_HOTCUE_DEL_8) deck_hotcue_up(&g_eng.deck[0], a - ACT_A_HOTCUE_DEL_1);
    else if (a >= ACT_B_HOTCUE_DEL_1 && a <= ACT_B_HOTCUE_DEL_8) deck_hotcue_up(&g_eng.deck[1], a - ACT_B_HOTCUE_DEL_1);
    else if (a == ACT_BFX_CH1) bfx_channel(0, 0);     /* the switch left that position (note off / 0x00) */
    else if (a == ACT_BFX_CH2) bfx_channel(1, 0);
    else if (a == ACT_BFX_CH3) bfx_channel(2, 0);
}

/* relative controls: jog wheels are 64-centred, delta = value - 64 (DDJ-FLX4 and
 * most Pioneer / generic jogs); the browse and crate knobs are two's complement,
 * 1 = one step clockwise, 127 = one step back (the FLX4's rotary selector, plain
 * and with SHIFT) */
static int rel_delta(int a, int v) {
    if (a == ACT_BROWSE_SCROLL || a == ACT_CRATE_SCROLL) return v < 64 ? v : v - 128;
    return v - 64;
}
static void action_rel(int a, int delta) {
    if (!delta) return;
    switch (a) {
    case ACT_BROWSE_SCROLL: helper_step(delta); break;
    case ACT_CRATE_SCROLL: source_step(delta, 0); break;
    case ACT_A_JOG: case ACT_A_JOG_TOP: deck_jog_ticks(&g_eng.deck[0], delta); break;   /* mode follows the touch */
    case ACT_B_JOG: case ACT_B_JOG_TOP: deck_jog_ticks(&g_eng.deck[1], delta); break;
    case ACT_A_JOG_SEARCH: deck_jog_search(&g_eng.deck[0], delta); break;
    case ACT_B_JOG_SEARCH: deck_jog_search(&g_eng.deck[1], delta); break;
    }
}

/* Tempo fader pickup (soft takeover). The MIDI tempo fader is absolute, so
 * after anything else moved the tempo (SYNC, TEMPO 0, RESET SYNC, BPM +-1,
 * keyboard / pad nudges, a pitch-range change) its next move would make the
 * tempo jump. That is noticed here, on the fader's own messages: the deck's
 * tempo (or range) is no longer what this fader last set, so the fader is
 * "not picked up" and its values are ignored until it reaches the current
 * tempo -- within 1 % of the fader's travel of it, or crossing it between two
 * messages. Then it takes over as before (on a synced deck that turns SYNC
 * off, as a fader move always did). At start the fader's position is
 * unknown: on a stopped or empty deck the first move simply takes over
 * (nothing audible jumps), on a playing or synced deck it only tells where the
 * fader is. A fader that repeats its position does nothing. On a stopped deck
 * that follows the playing one (deck_sync_held) the fader does nothing either,
 * and needs pickup afterwards; one toast per load says so. Loading a track does
 * not touch the tempo, so it leaves the pickup state alone. Main thread only;
 * one toast per un-pick. */
typedef struct { int known, picked, hinted, have_prev, held; float f; double set, range; } TempoPick;   /* f: the fader's last position, -1..1 */
static TempoPick g_tpick[2];

/* A deck can let go of SYNC with its tempo beyond the fader's range (TAP BPM keeps the exact
 * speed, the phase lock's share included). The fader's end stop on that side then counts as
 * picking up, and the tempo glides to the fader's value (TGLIDE_RATE, inaudible) instead of
 * stepping; fader moves during the glide only move its goal. Stopped by SYNC or a deck that
 * follows. Clock: g_tap_clock (the test clock in test mode). */
#define TGLIDE_RATE 0.01                               /* tempo per second (1 %/s) */
static struct { int on; double goal, last, at; } g_tglide[2];   /* at: the tempo the glide last set */
static void tempo_glide_poll(void) {
    double now = g_tap_clock();
    for (int k = 0; k < 2; k++) {
        if (!g_tglide[k].on) continue;
        Deck *d = &g_eng.deck[k];
        double dt = now - g_tglide[k].last; g_tglide[k].last = now;
        if (dt < 0) dt = 0; if (dt > 0.1) dt = 0.1;
        engine_lock();
        int stop = d->sync || deck_sync_held(d) || fabs(d->tempo - g_tglide[k].at) > 1e-9, done = 0;   /* SYNC, or moved by something else */
        if (!stop) {
            double diff = g_tglide[k].goal - d->tempo, st = TGLIDE_RATE * dt;
            if (fabs(diff) <= st) { d->tempo = g_tglide[k].goal; done = 1; }
            else d->tempo += diff > 0 ? st : -st;
        }
        double tnow = d->tempo; g_tglide[k].at = tnow;
        engine_unlock();
        g_tpick[k].set = tnow; g_tpick[k].range = d->range;
        if (stop || done) {
            g_tglide[k].on = 0;
            od2_log("mapping: tempo fader %c glide %s at %+.3f%%", 'A' + k, stop ? "stopped (SYNC or another tempo change)" : "done", tnow * 100);
        }
    }
}

static void tempo_fader(Deck *d, int k, int v) {
    float f = (v - 64) / 63.f; if (abs(v - 64) <= 1) f = 0; if (f < -1) f = -1;
    double want = f * d->range, cur = d->tempo, diff = want - cur, near = 0.02 * d->range;
    TempoPick *p = &g_tpick[k];
    float pf = p->f;
    if (p->known && f == pf) return;                  /* a resting fader repeating itself */
    p->f = f;
    engine_lock();
    int held = deck_sync_held(d);
    engine_unlock();
    if (held) {
        p->known = p->have_prev = 1; p->picked = p->hinted = 0;
        int seq = g_eng.deck[0].load_seq + g_eng.deck[1].load_seq + 1;
        if (p->held != seq) { p->held = seq; ui_toast("DECK %c follows deck %c", 'A' + k, 'A' + !k); od2_log("mapping: tempo fader %c ignored, the deck follows deck %c", 'A' + k, 'A' + !k); }
        return;
    }
    p->held = 0;
    if (!p->known) {
        p->known = 1; p->have_prev = 0; p->hinted = 0;
        int live = (d->playing && d->track) || d->sync;
        p->picked = !live || fabs(diff) <= near;
        if (live && p->picked) { p->set = cur; p->range = d->range; return; }
    }
    else if (p->picked && (fabs(cur - p->set) > 1e-9 || p->range != d->range)) {   /* moved by something else */
        p->picked = 0; p->have_prev = 0; p->hinted = 0;
        od2_log("mapping: tempo fader %c not picked up (tempo %+.3f%%)", 'A' + k, cur * 100);
    }
    int beyond = fabs(cur) > d->range + 1e-9;          /* SYNC let go with the tempo outside the range */
    if (!p->picked) {
        int crossed = p->have_prev && ((pf * d->range < cur) != (want < cur));
        int stop = beyond && ((f >= 1 && cur > 0) || (f <= -1 && cur < 0));   /* the end stop on that side picks up */
        if (!crossed && !stop && fabs(diff) > near) {
            p->have_prev = 1;
            if (!p->hinted) {
                p->hinted = 1;
                ui_toast("DECK %c: move the tempo fader to %+.2f%% to take over", 'A' + k, cur * 100);
                od2_log("mapping: tempo fader %c ignored (fader %+.3f%%, tempo %+.3f%%)", 'A' + k, want * 100, cur * 100);
            }
            return;
        }
        p->picked = 1;
        od2_log("mapping: tempo fader %c picked up at %+.3f%%%s", 'A' + k, want * 100, beyond ? " (from outside the range: it glides there)" : "");
    }
    if (beyond || g_tglide[k].on) {                    /* glide, no step (tempo_glide_poll) */
        if (!g_tglide[k].on) { g_tglide[k].on = 1; g_tglide[k].last = g_tap_clock(); g_tglide[k].at = d->tempo; }
        g_tglide[k].goal = want;
        p->set = d->tempo; p->range = d->range;
        return;
    }
    deck_tempo_nudge(d, want - d->tempo);
    p->set = d->tempo; p->range = d->range;
}

/* Mixer pickup (soft takeover) after the mouse. The crossfader, VOL, TRIM and EQ can be
 * moved with the mouse in the deck window; the controller's fader or knob for it then sits
 * somewhere else, and its next message would make the sound jump (a volume or trim jump on
 * air). So once the mouse moved one, its MIDI control is ignored until it comes within
 * 2 steps of the value on screen or passes it between two messages; then it takes over
 * again. One toast per mouse move. Main thread only. */
static struct { int need, prev, hinted; } g_mpick[NACT];
static int mouse_pickable(int a) {
    return a == ACT_XFADER || a == ACT_A_VOL || a == ACT_B_VOL || a == ACT_A_TRIM || a == ACT_B_TRIM
        || (a >= ACT_A_EQ_HI && a <= ACT_A_EQ_LOW) || (a >= ACT_B_EQ_HI && a <= ACT_B_EQ_LOW);
}
static float mixer_value(int a) {
    switch (a) {
    case ACT_XFADER: return g_eng.xfade;
    case ACT_A_VOL: case ACT_B_VOL: return g_eng.deck[a == ACT_B_VOL].volume;
    case ACT_A_TRIM: case ACT_B_TRIM: return g_eng.deck[a == ACT_B_TRIM].trim;
    }
    int k = a >= ACT_B_EQ_HI;
    return g_eng.deck[k].eq[a - (k ? ACT_B_EQ_HI : ACT_A_EQ_HI)];
}
void mapping_mouse_moved(int a) {
    if (a <= 0 || a >= NACT || !mouse_pickable(a) || !g_midi_map[a].type) return;   /* no MIDI control: nothing to pick up */
    if (!g_mpick[a].need) od2_log("mapping: %s moved by the mouse: its MIDI control waits for pickup", ACT[a].key);
    g_mpick[a].need = 1; g_mpick[a].prev = -1; g_mpick[a].hinted = 0;
}
int mapping_pickup_waiting(int a) { return a > 0 && a < NACT && g_mpick[a].need; }
int mapping_pickup_count(void) { int n = 0; for (int a = 1; a < NACT; a++) n += g_mpick[a].need != 0; return n; }
static int mouse_pickup_wait(int a, int v) {        /* 1: ignore this message */
    if (!g_mpick[a].need) return 0;
    float cur = mixer_value(a) * 127.f;
    int pv = g_mpick[a].prev;
    int crossed = pv >= 0 && ((pv < cur) != (v < cur));
    if (!crossed && fabsf(v - cur) > 2.f) {
        g_mpick[a].prev = v;
        if (!g_mpick[a].hinted) {
            g_mpick[a].hinted = 1;
            static const char *const BN[3] = { "HI", "MID", "LOW" };
            char nm[24];
            if (a == ACT_XFADER) snprintf(nm, sizeof nm, "CROSSFADER");
            else if (a == ACT_A_VOL || a == ACT_B_VOL) snprintf(nm, sizeof nm, "DECK %c VOL", a == ACT_B_VOL ? 'B' : 'A');
            else if (a == ACT_A_TRIM || a == ACT_B_TRIM) snprintf(nm, sizeof nm, "DECK %c TRIM", a == ACT_B_TRIM ? 'B' : 'A');
            else snprintf(nm, sizeof nm, "DECK %c %s", a >= ACT_B_EQ_HI ? 'B' : 'A', BN[a - (a >= ACT_B_EQ_HI ? ACT_B_EQ_HI : ACT_A_EQ_HI)]);
            ui_toast("%s: move the controller to the screen's position to take over", nm);
            od2_log("mapping: %s ignored until pickup (control %d, screen %.0f)", ACT[a].key, v, cur);
        }
        return 1;
    }
    g_mpick[a].need = 0;
    od2_log("mapping: %s picked up at %d", ACT[a].key, v);
    return 0;
}

/* faders and knobs: v 0..127 */
static void action_value(int a, int v) {
    float x = v / 127.f;
    if (a > 0 && a < NACT && mouse_pickable(a) && mouse_pickup_wait(a, v)) return;
    switch (a) {
    case ACT_XFADER: g_eng.xfade = x; break;
    case ACT_A_VOL: g_eng.deck[0].volume = x; break;
    case ACT_B_VOL: g_eng.deck[1].volume = x; break;
    case ACT_A_FX: case ACT_B_FX: {                  /* centre detent = off */
        float f = (v - 64) / 63.f; if (fabsf(f) < 0.03f) f = 0; if (f < -1) f = -1;
        g_midi_fx[a == ACT_B_FX] = f; break;
    }
    case ACT_A_TEMPO: case ACT_B_TEMPO: {
        int k = a == ACT_B_TEMPO;
        tempo_fader(&g_eng.deck[k], k, v); break;
    }
    case ACT_A_EQ_HI: case ACT_A_EQ_MID: case ACT_A_EQ_LOW:
    case ACT_B_EQ_HI: case ACT_B_EQ_MID: case ACT_B_EQ_LOW: {
        int k = a >= ACT_B_EQ_HI, band = (a - (k ? ACT_B_EQ_HI : ACT_A_EQ_HI));
        g_eng.deck[k].eq[band] = abs(v - 64) <= 1 ? 0.5f : x;      /* centre detent = 0 dB */
        break;
    }
    case ACT_CUE_MIX: g_eng.cue_mix = x; g_set.cue_mix = (int)lroundf(x * 100); break;
    case ACT_CUE_VOL: g_eng.cue_level = x; g_set.cue_level = (int)lroundf(x * 100); break;
    case ACT_SMP_GAIN: settings_smp_knob(x); break;               /* 0..2, centre = unity; also Settings > Sampler volume */
    case ACT_A_TRIM: case ACT_B_TRIM:                               /* centre detent = 0 dB */
        g_eng.deck[a == ACT_B_TRIM].trim = abs(v - 64) <= 1 ? 0.5f : x; break;
    case ACT_BFX_LEVEL: bfx_level(x); break;
    }
}

/* ---- pad --------------------------------------------------------------------- */
static int g_held_act[B_COUNT];

void mapping_act_down(int a) { if (a > 0 && a < NACT) action_down(a); }
void mapping_act_up(int a) { if (a > 0 && a < NACT) action_up(a); }

void mapping_pad_press(int btn, int select) {
    int a = g_pad_map[select ? 1 : 0][btn];
    g_held_act[btn] = a;
    if (a) action_down(a);
}
void mapping_pad_release(int btn) {
    int a = g_held_act[btn];
    g_held_act[btn] = 0;
    if (a) action_up(a);
}
int mapping_held_action(int btn) { return g_held_act[btn]; }

int mapping_pad_of(int act, int *layer, int *btn) {
    for (int l = 0; l < 2; l++)
        for (int b = 0; b < B_COUNT; b++)
            if (g_pad_map[l][b] == act) { *layer = l; *btn = b; return 1; }
    return 0;
}

static int pad_count(int act) {
    int n = 0;
    for (int l = 0; l < 2; l++) for (int b = 0; b < B_COUNT; b++) n += g_pad_map[l][b] == act;
    return n;
}

int mapping_assign_pad(int act, int layer, int btn, char *msg, size_t n) {
    msg[0] = 0;
    if (act <= 0 || act >= NACT) return 0;
    if (action_continuous(act)) { snprintf(msg, n, action_continuous(act) == 2 ? "This one is for a jog wheel" : "This one is for a MIDI fader or knob"); return 0; }
    if (btn == B_SELECT) { snprintf(msg, n, "SELECT is the layer key -- pick another button"); return 0; }
    if (layer == 1 && btn == B_START) { snprintf(msg, n, "SELECT + START always quits"); return 0; }
    int prev = g_pad_map[layer][btn];
    if (prev == ACT_BROWSER && act != ACT_BROWSER && pad_count(ACT_BROWSER) <= 1) {
        snprintf(msg, n, "That button opens BROWSE -- move BROWSE first"); return 0;
    }
    for (int l = 0; l < 2; l++) for (int b = 0; b < B_COUNT; b++) if (g_pad_map[l][b] == act) g_pad_map[l][b] = ACT_NONE;
    g_pad_map[layer][btn] = act;
    if (prev && prev != act) snprintf(msg, n, "%s%s taken from: %s", layer ? "SELECT + " : "", BNAME[btn], action_name(prev));
    else snprintf(msg, n, "%s%s -> %s", layer ? "SELECT + " : "", BNAME[btn], action_name(act));
    return 1;
}

void mapping_clear(int act, char *msg, size_t n) {
    msg[0] = 0;
    if (act <= 0 || act >= NACT) return;
    if (act == ACT_BROWSER) snprintf(msg, n, "BROWSE keeps its button (MIDI cleared)");
    else for (int l = 0; l < 2; l++) for (int b = 0; b < B_COUNT; b++) if (g_pad_map[l][b] == act) g_pad_map[l][b] = ACT_NONE;
    memset(&g_midi_map[act], 0, sizeof g_midi_map[act]);
}

void midi_bind_text(const MidiBind *m, char *b, size_t n) {
    if (m->type == 1) snprintf(b, n, "NOTE %d  ch %d", m->num, m->ch + 1);
    else if (m->type == 2) snprintf(b, n, "CC %d  ch %d", m->num, m->ch + 1);
    else snprintf(b, n, "--");
}

/* ---- save / load ------------------------------------------------------------- */
static int act_by_key(const char *k) {
    for (int a = 1; a < NACT; a++) if (!strcmp(ACT[a].key, k)) return a;
    return 0;
}
static int btn_by_name(const char *k) {
    for (int b = 0; b < B_COUNT; b++) if (!strcmp(BNAME[b], k)) return b;
    return -1;
}

void mapping_save(void) {
    if (!g_path[0]) return;
    char tmp[1200]; snprintf(tmp, sizeof tmp, "%s.tmp", g_path);
    FILE *f = fopen(tmp, "w");
    if (!f) { od2_log("mapping: cannot write %s", g_path); return; }
    fprintf(f, "# decks4all button & MIDI mapping. Edit in the app: BROWSE > R2 > Button & MIDI mapping.\n");
    fprintf(f, "# Delete this file to get the default layout back.\n");
    for (int l = 0; l < 2; l++)
        for (int b = 0; b < B_COUNT; b++)
            if (g_pad_map[l][b]) fprintf(f, "pad %s %s %s\n", l ? "select" : "plain", BNAME[b], ACT[g_pad_map[l][b]].key);
    for (int a = 1; a < NACT; a++) {
        MidiBind *m = &g_midi_map[a];
        if (m->type) fprintf(f, "midi %s %d %d %s\n", m->type == 1 ? "note" : "cc", m->ch + 1, m->num, ACT[a].key);
    }
    fprintf(f, "beatfx_defaults 1\n");                /* the Beat FX defaults were offered once (see bfx_defaults) */
    if (fclose(f) == 0) plat_replace_file(tmp, g_path); else remove(tmp);
    od2_log("mapping: saved");
}

void mapping_load(const char *data_dir) {
    snprintf(g_path, sizeof g_path, "%s/mapping.conf", data_dir);
    mapping_defaults();
    FILE *f = fopen(g_path, "r");
    if (!f) return;
    memset(g_pad_map, 0, sizeof g_pad_map);
    memset(g_midi_map, 0, sizeof g_midi_map);         /* the file's MIDI only (the defaults' Beat FX notes come below) */
    char line[256]; int bfx_seen = 0;
    while (fgets(line, sizeof line, f)) {
        char w1[16], w2[16], w3[16], w4[32]; int ch, num;
        if (!strncmp(line, "beatfx_defaults", 15)) bfx_seen = 1;
        else if (sscanf(line, "pad %15s %15s %31s", w2, w3, w4) == 3) {
            int b = btn_by_name(w3), a = act_by_key(w4), l = !strcmp(w2, "select");
            if (b >= 0 && b != B_SELECT && a && !action_continuous(a) && !(l && b == B_START)) g_pad_map[l][b] = a;
        } else if (sscanf(line, "midi %15s %d %d %31s", w1, &ch, &num, w4) == 4) {
            int a = act_by_key(w4);
            if (a && ch >= 1 && ch <= 16 && num >= 0 && num <= 127) {
                g_midi_map[a].type = !strcmp(w1, "note") ? 1 : 2;
                g_midi_map[a].ch = (uint8_t)(ch - 1); g_midi_map[a].num = (uint8_t)num;
            }
        }
    }
    fclose(f);
    if (!bfx_seen) bfx_defaults(1);                   /* a file from before Beat FX: offer its defaults once */
    if (!pad_count(ACT_BROWSER)) {                    /* never lock the user out */
        int b = g_pad_map[0][B_START] ? -1 : B_START;
        if (b < 0) for (int i = 0; i < B_COUNT && b < 0; i++) if (i != B_SELECT && !g_pad_map[0][i]) b = i;
        g_pad_map[0][b < 0 ? B_START : b] = ACT_BROWSER;
    }
    od2_log("mapping: loaded %s", g_path);
}

/* ---- MIDI input ---------------------------------------------------------------- */
static int    g_mfd = -1;
static char   g_mname[160];
static double g_mscan;
static int    g_learn = -1;
static uint8_t g_st, g_d[2]; static int g_need, g_have, g_sysex;
static uint8_t g_ccbtn[16][128];                      /* last CC value, for CC used as a button */
static uint8_t g_note_on[16][128];                    /* notes pressed and not yet let go */

static int    g_learn_row;                         /* learning a numbered row: carry on with the next one */
static struct { int type, ch, num; double until; } g_learned;   /* ignore the message just learned for a moment */

/* numbered rows that can be learned in one go: first action and length */
static int act_row(int a, int *first) {
    static const int ROWS[][2] = {
        { ACT_A_HOTCUE_1, 8 }, { ACT_A_HOTCUE_DEL_1, 8 }, { ACT_B_HOTCUE_1, 8 }, { ACT_B_HOTCUE_DEL_1, 8 }, { ACT_SMP_1, 16 },
    };
    for (size_t i = 0; i < sizeof ROWS / sizeof ROWS[0]; i++)
        if (a >= ROWS[i][0] && a < ROWS[i][0] + ROWS[i][1]) { *first = ROWS[i][0]; return ROWS[i][1]; }
    return 0;
}

const char *mapping_midi_device(void) { return g_mfd >= 0 ? g_mname : NULL; }
void mapping_midi_learn(int act) {
    int first;
    g_learn = act;
    g_learn_row = act > 0 && act_row(act, &first) && act == first;   /* started at #1: the whole row */
}
int  mapping_midi_learning(void) { return g_learn; }

/* the controller came or went: a touch or a CUE it was holding will never be let go */
static void midi_touch_clear(void) {
    for (int k = 0; k < 2; k++) {                     /* CUE only when this controller holds it (not the keyboard or a pad) */
        int a = k ? ACT_B_CUE : ACT_A_CUE; const MidiBind *m = &g_midi_map[a];
        if (m->type == 1 && g_note_on[m->ch][m->num]) action_up(a);
    }
    memset(g_note_on, 0, sizeof g_note_on);
    action_up(ACT_A_JOG_TOUCH); action_up(ACT_B_JOG_TOUCH);
}

/* The FLX4 sends another note for the platter's touch and for CUE while SHIFT is held, so
 * with SHIFT pressed (or let go) mid-hold the release comes as the other note of the pair,
 * mapped or not. Without this the touch would stay on and hold the deck still for good.
 * orphan: that note was never pressed itself, so it can only be the held one's release. A
 * button of its own (pressed first) counts for the touch only when nothing is mapped to it. */
static void midi_shift_release(int ch, int num, int orphan) {
    static const struct { int act, note, shift; } P[] = {
        { ACT_A_JOG_TOUCH, 0x36, 0x67 }, { ACT_B_JOG_TOUCH, 0x36, 0x67 }, { ACT_A_CUE, 0x0C, 0x48 }, { ACT_B_CUE, 0x0C, 0x48 },
    };
    for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) {
        const MidiBind *m = &g_midi_map[P[i].act];
        int other = num == P[i].note ? P[i].shift : num == P[i].shift ? P[i].note : -1;
        if (other < 0 || !g_note_on[ch][other]) continue;
        if (m->type != 1 || m->ch != ch || m->num != other) continue;
        int touch = i < 2, mapped = 0;
        for (int a = 1; a < NACT; a++) if (g_midi_map[a].type == 1 && g_midi_map[a].ch == ch && g_midi_map[a].num == num) mapped = 1;
        if (!orphan && (mapped || !touch)) continue;
        g_note_on[ch][other] = 0;
        static int lines;
        if (lines < 50) { lines++; od2_log("mapping: %s let go by its SHIFT note (%d instead of %d)", ACT[P[i].act].key, num, other); }
        action_up(P[i].act);
    }
    if (orphan)                                       /* pressed as the one note, let go as the other: neither is down now */
        for (size_t i = 0; i < sizeof P / sizeof P[0]; i++)
            if (num == P[i].note || num == P[i].shift) g_note_on[ch][num == P[i].note ? P[i].shift : P[i].note] = 0;
}

static void midi_open(void) {
    if (plat_midi_open(g_mname, sizeof g_mname)) {
        g_mfd = 1;
        g_st = 0; g_have = 0; g_sysex = 0;
        midi_touch_clear();
        od2_log("midi: opened %s", g_mname);
        ui_toast("MIDI: %s connected", g_mname);
        midiout_connect(g_mname, 1);                  /* its lights, when it has an output port (retried in midiout_frame) */
    }
}

static void midi_message(int type, int ch, int num, int val) {
    /* type 1 note on, 0 note off, 2 CC */
    int was_on = type != 2 && g_note_on[ch][num];
    if (type != 2) g_note_on[ch][num] = type == 1;
    int t0 = type == 2 ? 2 : 1;
    if (now_seconds() < g_learned.until && g_learned.type == t0 && g_learned.ch == ch && g_learned.num == num) {
        if (type == 2 || type == 1) g_learned.until = now_seconds() + 0.4;   /* a wheel still turning, a pad bouncing */
        return;
    }
    if (g_learn > 0 && action_continuous(g_learn) == 2 && type != 2) return;   /* a jog learns its CC, not the touch note */
    if (g_learn > 0 && (type == 1 || type == 2)) {
        int t = type == 1 ? 1 : 2;
        for (int a = 1; a < NACT; a++)
            if (g_midi_map[a].type == t && g_midi_map[a].ch == ch && g_midi_map[a].num == num) memset(&g_midi_map[a], 0, sizeof g_midi_map[a]);
        g_midi_map[g_learn].type = (uint8_t)t; g_midi_map[g_learn].ch = (uint8_t)ch; g_midi_map[g_learn].num = (uint8_t)num;
        char b[48]; midi_bind_text(&g_midi_map[g_learn], b, sizeof b);
        g_learned.type = t; g_learned.ch = ch; g_learned.num = num; g_learned.until = now_seconds() + 0.4;
        int first, len = act_row(g_learn, &first);
        if (g_learn_row && len && g_learn + 1 < first + len) {    /* "learn the rest of the row" */
            g_learn++;
            ui_toast("%s -> %s   \xC2\xB7   now press pad %d (any button stops)", b, action_name(g_learn - 1), g_learn - first + 1);
            return;
        }
        ui_toast("%s -> %s", b, action_name(g_learn));
        g_learn = -1;
        return;
    }
    int t = type == 2 ? 2 : 1;
    for (int a = 1; a < NACT; a++) {
        MidiBind *m = &g_midi_map[a];
        if (m->type != t || m->ch != ch || m->num != num) continue;
        if (action_continuous(a) == 2) { if (type == 2) action_rel(a, rel_delta(a, val)); }
        else if (action_continuous(a)) action_value(a, type == 0 ? 0 : val);
        else if (t == 1) { if (type == 1) action_down(a); else action_up(a); }
        else {                                        /* CC as a button: crossing 64 */
            int was = g_ccbtn[ch][num] >= 64, now = val >= 64;
            if (now && !was) action_down(a); else if (!now && was) action_up(a);
        }
    }
    if (type == 2) g_ccbtn[ch][num] = (uint8_t)val;
    if (type == 0) midi_shift_release(ch, num, !was_on);
}

static void midi_bytes(const uint8_t *buf, int r) {
    for (int i = 0; i < r; i++) {
        uint8_t b = buf[i];
        if (b >= 0xF8) continue;                      /* clock and other real-time bytes */
        if (b >= 0xF0) { g_st = 0; g_sysex = b == 0xF0; continue; }
        if (g_sysex) continue;
        if (b & 0x80) { g_st = b; g_have = 0; g_need = (b & 0xE0) == 0xC0 ? 1 : 2; continue; }
        if (!g_st) continue;
        g_d[g_have++] = b;
        if (g_have < g_need) continue;
        g_have = 0;                                   /* running status keeps g_st */
        int hi = g_st & 0xF0, ch = g_st & 0x0F;
        bfx_midi_log(g_st, g_d[0], g_d[1]);           /* the Beat FX section, raw (what does the switch send?) */
        if (hi == 0x90 || hi == 0x80) midiout_input_note(g_st, g_d[0]);   /* FLX4: echo pad-mode presses first */
        if (hi == 0x90) midi_message(g_d[1] ? 1 : 0, ch, g_d[0], g_d[1]);
        else if (hi == 0x80) midi_message(0, ch, g_d[0], 0);
        else if (hi == 0xB0) midi_message(2, ch, g_d[0], g_d[1]);
    }
}
void mapping_midi_inject(const uint8_t *b, int n) { midi_bytes(b, n); }

/* test scripts: learn=KEY starts MIDI learn for an action */
int mapping_learn_key(const char *key) { int a = act_by_key(key); if (a) mapping_midi_learn(a); return a; }

/* test scripts: act=KEY (press + release), act=KEY=1 / act=KEY=0 (hold / release a button),
 * act=KEY=0..127 for faders and knobs, act=KEY=64+-n for jog wheels, act=BROWSE_SCROLL=1 / =127 for the browse knob (CRATE_SCROLL alike) */
int mapping_run_action(const char *key, int value) {
    int a = act_by_key(key);
    if (!a) return 0;
    if (action_continuous(a) == 2) action_rel(a, rel_delta(a, value));
    else if (action_continuous(a)) action_value(a, value < 0 ? 0 : value > 127 ? 127 : value);
    else if (value < 0) { action_down(a); action_up(a); }
    else if (value > 0) action_down(a);
    else action_up(a);
    return 1;
}

/* returns the number of MIDI bytes handled (the main loop treats them as input) */
int mapping_midi_poll(void) {
    tempo_glide_poll();
    double now = now_seconds();
    if (g_mfd < 0) {
        if (now - g_mscan > 2.0) { g_mscan = now; midi_open(); }
        return 0;
    }
    uint8_t buf[512];
    int total = 0;
    for (int guard = 0; guard < 8; guard++) {
        int r = plat_midi_read(buf, sizeof buf);
        if (r < 0) {
            od2_log("midi: %s gone", g_mname);
            ui_toast("MIDI: %s disconnected", g_mname);
            midiout_disconnect(0);
            plat_midi_close(); g_mfd = -1; g_mscan = now;
            midi_touch_clear();
            return total;
        }
        midi_bytes(buf, r); total += r;
        if (r < (int)sizeof buf) break;
    }
    return total;
}
