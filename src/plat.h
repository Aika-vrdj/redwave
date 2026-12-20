/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* plat.h -- the small set of things that differ per operating system.
 * See plat.c for what each backend does. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

int  plat_desktop(void);                          /* 1 = desktop app, 0 = PortMaster handheld */
/* Redwave: one running copy per data folder (Windows; elsewhere always 1). 1 = start, 0 = the
 * user chose not to. title: the app's name in the message. *note: what
 * happened, for the log (NULL = nothing to say). Call it once, before any file in dir is opened. */
int  plat_single_instance(const char *dir, const char *title, const char **note);
int  plat_mkdir(const char *path);
int  plat_replace_file(const char *tmp, const char *dst);   /* atomic save: tmp -> dst */
int  plat_move_file(const char *from, const char *to);      /* rename, replacing to; from stays if it fails. 0 ok */
int  plat_sync_file(FILE *f);                       /* flush f to the disk (before a replace); 0 ok */
int  plat_is_link(const char *path);                /* a symlink, junction or other reparse point */
/* Redwave: read a whole file another program replaces atomically (tmp + replace): on Windows
 * the file is opened sharing read / write / delete, held open only for the read (a writer's replace
 * can fail in that moment on Windows: the writer should retry). NULL if missing, unreadable or over max bytes (*len = -2 then); malloc'd, 0-ended. */
char *plat_read_shared(const char *path, long max, long *len);
/* Redwave: a cheap "has it changed" stamp of a file (modification time to the 100 ns / ns and
 * size); 0 if it is not there */
uint64_t plat_file_stamp(const char *path);
long plat_handle_count(void);                      /* Redwave tests: the process's open handles (Windows), -1 elsewhere */
void plat_data_dir(char *out, size_t n);          /* per-user settings folder (desktop) */
void plat_music_dir(char *out, size_t n);         /* the user's Music folder (desktop) */
void plat_lower_thread(int niceness);             /* background worker threads */
int  plat_drives(char (*out)[8], int max);          /* Windows: "C:/", "D:/" ...; elsewhere 0 */

/* MIDI input. open: 1 if a device was opened (its name in name).
 * read: bytes copied (0 = nothing new), -1 = device gone: close and reopen later. */
int  plat_midi_open(char *name, size_t n);
int  plat_midi_read(uint8_t *buf, int max);
void plat_midi_close(void);

/* MIDI output (controller lights), main thread only. out_open: the output port
 * that belongs to the input device in_name (same OD2_MIDI_DEV filter; never in
 * test mode). send: one short message (1..3 bytes), 0 = sent, -1 = error.
 * send_sysex: F0 .. F7, 0 = sent, 1 = busy (skipped), -1 = error. */
int  plat_midi_out_open(const char *in_name, char *name, size_t n);
int  plat_midi_send(const uint8_t *b, int n);
int  plat_midi_send_sysex(const uint8_t *b, int n);
void plat_midi_out_close(void);
int  plat_midi_echo_ccs(void);                    /* CCs received <= 30 ms after a sysex, since the last call */
/* port filter (see plat.c): may this port be opened? filter = OD2_MIDI_DEV */
int  plat_midi_port_ok(const char *name, int output, const char *filter);
int  plat_midi_port_virtual(const char *name);
int  plat_midi_port_feed(const char *name);       /* a configured stream feed port: never an input, never a light output */
void plat_midi_set_ignore(const char *list);     /* midi_ignore setting: "name1;name2;..." (max 16), counted as virtual */
/* Stream feeds (Redwave, feeds.c): output-only ports opened by name from the
 * allow-list above; 1 opened (its name in name), 0 not there. Never in test mode. */
#define PLAT_FEEDS 4                             /* slots: 0 BPM, 1 samplers, 2 HUD, 3 lights */
#define PLAT_FEED_NAME_MAX 64                    /* incl. the 0: names up to 63 bytes */
extern const char *const PLAT_FEED_DEFAULT[PLAT_FEEDS];   /* "RedWave BPM", "RedWave Samplers", ... */
/* feed_port_* settings: the four port names (trimmed; NULL / "" = the default). Set once by
 * settings_load() before the first MIDI poll; main thread only. A change needs a restart. */
void plat_midi_set_feed_ports(const char *const names[PLAT_FEEDS]);
const char *plat_midi_feed_name(int slot);       /* the name in use for that slot */
int  plat_midi_feed_pick(int slot, const char *const *names, int n,
                         int (*try_open)(int i, void *ctx), void *ctx);   /* see plat.c; tests: try_open NULL */
int  plat_midi_feed_open(int slot, const char *want, char *name, size_t n);
int  plat_midi_feed_send(int slot, const uint8_t *b, int n);   /* 0 sent, -1 error */
void plat_midi_feed_close(int slot);
int  plat_midi_pick_input(const char *const *names, int n, const char *filter,
                          int (*try_open)(int i, void *ctx), void *ctx, int *busy);   /* see plat.c */
