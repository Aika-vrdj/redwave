# How Redwave is built

Redwave is a modified version of decks4all by Kim Schultz (GPL-3.0-or-later);
what it adds, and why, is in `CHANGES-REDWAVE.md`.

A guide for people who want to change, extend or port the code. Read it
together with the comments at the top of each source file.

## Ground rules

These keep the app what it is. Please keep them when you contribute.

1. **720x720 is the reference screen.** On a 720x720 display every screen
   must look exactly as it does now, pixel for pixel. Other sizes adapt
   (see *Screen layout*). Check with the screenshot test below.
2. **The default pad mapping is fixed.** New functions get *no* default
   button; users map them in Settings > Button & MIDI mapping.
   `mapping_defaults()` must keep reproducing the original layout.
3. **The audio thread never waits.** No locks, no allocation, no file or
   log I/O, no system calls in `engine_render()` and what it calls. The UI
   talks to it through atomics, the display seqlock and small command
   fields.
4. **Cheap on a Cortex-A35.** The target is a 1.3 GHz quad A35 with a
   Mali-G31. Measure before and after (see *Performance*).
5. **Plain C11 + SDL2.** No other runtime dependencies. Anything
   operating-system specific goes in `src/plat.c`.

## Names
The app, its window, packages, launcher and folders are all called
**decks4all**. Redwave changes only the name people see (window titles,
settings header, credits, Windows version info: `APP_NAME` in `od2.h`); the
exe, packages, data folder and launcher keep the decks4all name on purpose,
so existing shortcuts, settings, mapping, crates, keys and caches carry over.
Inside the code the short prefix `od2` / `OD2_` is kept
(`od2.h`, `od2_log`, the `OD2_*` environment variables, `.od2` cache
files), so existing setups, `pad.conf` files and analysis caches keep
working. Please use it for new internal names too.

## Source map

| File | What lives there |
|--|--|
| `src/od2.h` | shared types: `Track`, `Deck`, `Engine`, `UiState`, `Settings`, action ids, settings rows |
| `src/main.c` | `main()`, command line, pad/keyboard/gamepad input, button repeat, the frame loop and idle logic, `screen_pick()`, the offline test mode (`run_test`, `run_cmd`) |
| `src/plat.c`, `src/plat.h` | everything per operating system: folders, safe file replace, thread priority, desktop/handheld mode, MIDI backends |
| `src/engine.c` | the audio engine: SDL audio callback, decks, sync PLL, quantized play, key lock and key shift (the key engine's state machine; CLASSIC = WSOLA, NEON on ARM), 3-band EQ, filters, crossfader, headphone cue, output routing |
| `src/keyrb.c`, `src/keyrb.h` | Redwave: key engine RUBBER BAND: feeds a deck's pitch shifter and keeps its timeline |
| `src/rbshift.cpp`, `src/rbshift.h` | Redwave: the only C++ file: compiles the Rubber Band Library (`third_party/rubberband/`) and puts a small C interface on it |
| `src/fx.c` | the stick FX (filters, echo, roll, reverb, gate, crush, flanger, noise), and the Beat FX unit with its controls |
| `src/track.c` | decoding (dr_mp3 / dr_flac / dr_wav, and on Windows `mfdec.c`) on a loader thread, chunked PCM storage, analysis cache files, grid override files |
| `src/mfdec.c` | Redwave, Windows only: Media Foundation decoding (Source Reader) for MP4 / M4A / AAC / WMA / WebM / Opus / Ogg and as the fallback when a dr_* decoder fails; empty on other systems |
| `src/analysis.c` | BPM, beat grid, first beat, waveform bands, musical key (`KeyDet`) |
| `src/keys.c` | musical keys: the canonical key number, notations (Camelot / musical / Open Key), parsing tags, the Mixxx key import (`keys_imported.tsv`), deck key shift / reset / KEY SYNC |
| `src/library.c` | the browser's source: a folder (parent / sub-folders / tracks, `library_open`, `library_parent`) or a list of paths (a crate, `library_open_list`); tags, background analysis of its tracks; path helpers (`path_norm`, `path_same`) and the search fold (`fold_cmp`) |
| `src/songs.c` | Redwave: the songs database `songs.tsv` (clean artist / title per file path), loaded once at start |
| `src/ratings.c` | Redwave: song ratings (stars) read from the `ratings_file` JSON, main thread |
| `src/crates.c` | crates: one `.m3u8` per crate in `<data>/crates/`, read / write / create / rename / delete / add / remove, kept in memory (UI thread only) |
| `src/ui.c` | all drawing: deck screen, browser, settings and its sub-pages (mapping, audio routing, credits), grid editor screen, skins, text batching |
| `src/editor.c` | grid editor logic (its own preview player) |
| `src/mapping.c` | actions, pad layers, MIDI parsing and learn, `mapping.conf` |
| `src/sampler.c` | 4 x 16 one-shot sample slots: loader thread, lock-free triggers, voices mixed into the master |
| `src/nowplaying.c` | now-playing feed for stream overlays: `nowplaying.json`, `history.jsonl`, `history_ends.jsonl` (UI thread) |
| `src/midiout.c` | controller lights: MIDI output from the learned mapping, plus per-controller extras (DDJ-FLX4) |
| `src/feeds.c` | Redwave: stream feeds over loopMIDI (default ports RedWave BPM, RedWave Samplers, RedWave HUD, RedWave Lights; `feed_port_*` settings), main thread, off by default |
| `src/limiter.c` | Redwave: the limiter, master and headphone cue (audio thread) |
| `src/helper.c` | the desktop helper window: crate sidebar, song list (column sorting, multi-select, drag to crates, Explorer drops) / sampler pads beside the deck window, its own renderer, event routing by window ID |
| `src/settings.c` | settings rows, `settings.conf`, audio routing page logic |
| `src/fonts.c` | the two Barlow Condensed fonts, embedded (`tools/embed.py`) |
| `src/third.c` | the single-header libraries' implementations |
| `port/` | PortMaster launcher, `port.json`, `CONTROLS.md`, gptokeyb kill-switch file |
| `platform/` | Windows resources, macOS app bundle + build script, Linux launcher, icons |
| `test/` | small stand-alone analysis tools |

## Threads

| Thread | Job | Priority |
|--|--|--|
| main (UI) | input, `continuous()`, MIDI polling, drawing, frame pacing | normal |
| SDL audio callback | `engine_render()`: decks -> EQ -> FX -> filter -> cue tap -> faders -> crossfader -> samples -> limiter (OFF: soft clip) -> routing | SDL audio (high) |
| second audio device (TWO DEVICES mode) | plays the headphone cue from a lock-free ring | SDL audio |
| `od2-loader` (one per load) | decodes a track into chunks, publishes `frames_ready`, analyses if not cached | low (+ nice 8 on Linux) |
| `od2-library` | analyses library tracks that have no cache yet (a folder's or a crate's); pauses while a deck loads | low (+ nice 15 on Linux) |
| `od2-sampler` | loads the sample slots (decodes them whole) | normal |

The loader, library and sampler threads are the only ones that decode (so the
only ones that use Media Foundation on Windows); never the audio callback.

Playback starts as soon as the first chunk is decoded; the rest streams in.

## Data flow of one audio block

```
engine_render (64-frame sub-blocks)
  for each deck:
    deck_render      read PCM at the deck's rate (key lock / shift: the key engine), loops, jumps
    eq_run           3-band isolator; switched out (bit-exact bypass) while flat
    fx_process       stick FX up / down
    hpf_run          HPF lock / filter knob
    PFL tap          headphone cue
    channel fader, crossfader curve, master headroom
    fx_beat_process  Beat FX, when routed to this deck or still ringing (else the old path, untouched)
  editor_preview     the grid editor's track and metronome
  sampler_render     the sample pads
  limiter_run        on the master and on the cue bus, the same delay (OFF: soft clip, no delay)
  headphone mix      cue bus and master, both limited (OFF: with its own soft clip)
  engine_arrange     stereo / split cue / 4 channels / two devices
```

The UI reads deck positions through a seqlock (`ui_seq`) so the waveforms
never tear, and sends commands by writing deck fields that the audio
thread picks up at the next sub-block.

**Limiter** (`limiter.c`; `g_eng.limiter`, setting `limiter`, missing =
1). A stereo-linked peak limiter: ceiling -1 dBFS (`LIM_CEILING`, sample peaks;
peaks between samples can reach about 1 dB more), 1.8 ms lookahead.
- *Gain:* the smallest gain needed in the last lookahead + 12 ms (a sliding
  minimum), then the release, then two box averages that together span the
  lookahead. Each average only holds gains at or below what the peak needs, so
  the output cannot pass the ceiling; the clamp after it is a safety
  (`limlog` shows whether it ever acted).
- *Hold:* 12 ms, longer than half a period of 42 Hz, so the gain stands still
  through a steady bass note.
- *Release:* a fast stage (80 ms) and a slow one that learns a loud passage in
  80 ms and forgets it in 800 ms; the lower gain of the two counts, so it
  doesn't pump between kicks.
- *Untouched below the ceiling:* the gain is exactly 1 there and the samples
  are bit-identical, only late. NaN, Inf and absurd values become silence at
  its input.
- *Headphones:* a second instance limits the cue bus, and the headphone mix
  blends the two limited signals. Their shares add up to 1 and the level is at
  most 1, so the blend stays under the ceiling by itself. One limiter after the
  blend would hold the master down in the headphones for about a second after a
  loud cue is released; this way, with no cue on, the headphones are the master,
  sample for sample. It doesn't run in STEREO mode.
- *Delay:* both instances delay by the same, so every output mode (split, 4
  channels, two devices, mono) stays aligned. The display clock, sync and the feeds don't count the 1.8 ms
  (a tenth of a frame at 60 fps); the beats of both decks shift together.
- *ON / OFF* crossfades over 20 ms. OFF and settled, `limiter_run()` does
  nothing and the soft clips (master, headphone mix) play as before, sample for
  sample. `limiter_init()` clears both when the output is opened again (device
  or output mode); a new rate does so by itself.
- `g_eng.lim_red` is published like `master_vu`; `limit_meter()` in `main.c`
  turns it into `g_ui.lim_db` for the LIMIT light.
- Everything before it is float and linear, with no limit of its own (EQ, FX,
  filters, Beat FX, key lock), so a deck far above full scale is only turned down.

## Screen layout (any resolution)

- `screen_pick(w, h)` in `main.c` turns the physical screen (or desktop
  window) into the logical layout size `SCREEN_W` x `SCREEN_H`:
  - 720x720 stays 720x720, drawn 1:1.
  - Shorter than 600 lines: drawn at 600 lines and scaled down
    (640x480 -> 800x600).
  - Taller than 900 lines: drawn at 720 lines and scaled up
    (1920x1080 -> 1280x720).
  - The width always follows the screen's shape (at least 640, at most 1920).
- `SCREEN_W` / `SCREEN_H` are variables (`g_sw`, `g_sh`). Every position
  in `ui.c` is either from the left/top edge, or written as
  `SCREEN_W - n` / `SCREEN_H - n`, where `n` is chosen so the result is the
  original number at 720.
- The deck screen is a stack of rows. The waveforms get the spare height:
  `WAVE_H = (SCREEN_H - 420) / 2` (150 at 720). The grid editor's
  waveform gets `270 + (SCREEN_H - 720)`.
- Overview strips are `OVW = SCREEN_W - 16` wide. Waveform ring textures
  grow to 4096 columns when the screen is wider than about 1020.

**Adding something to the screen:** anchor it to the nearest edge, use
`SCREEN_W` / `SCREEN_H` / `WAVE_H` instead of fixed numbers, then run the
screenshot test at 720x720 (must be identical) and at 640x480 and
1280x720 (must look right).

## The platform layer (`src/plat.c`)

| Function | Linux | Windows | macOS |
|--|--|--|--|
| `plat_desktop()` | 0 under the PortMaster launcher (it sets `OD2_DATA`), else 1 | 1 | 1 |
| `plat_data_dir()` | `~/.local/share/decks4all` | `%APPDATA%\decks4all` | `~/Library/Application Support/decks4all` |
| `plat_music_dir()` | `~/Music` | the Music known folder (`SHGetKnownFolderPath(FOLDERID_Music)`, UTF-8), else `%USERPROFILE%\Music` | `~/Music` |
| `plat_replace_file()` | `rename()` | `MoveFileEx(REPLACE_EXISTING)` | `rename()` |
| `plat_lower_thread()` | SDL low priority + `setpriority` | SDL low priority | SDL low priority |
| MIDI | ALSA raw MIDI files `/dev/snd/midiC*D*` | WinMM `midiIn*`, callback -> byte queue | CoreMIDI, all sources -> one input port -> byte queue |

The MIDI backends only deliver raw bytes (`plat_midi_read`). Parsing
(running status, sysex, real-time bytes), MIDI learn and actions are in
`mapping.c`. Build with `-DOD2_NO_MIDI` to leave MIDI out entirely.

**Porting to a new system:** implement the folder helpers and the four
`plat_midi_*` functions (or use the no-MIDI stubs), add a build target to
the Makefile, and check `now_seconds()` in `main.c` (it uses
`clock_gettime`, or the SDL performance counter on Windows).

Desktop mode (`g_desktop` in `main.c`) adds a resizable window (F11
fullscreen), the mouse cursor, standard gamepads by position through
`SDL_GameController`, a music folder from the command line or dropped
on the window (`music_dir.txt` in the data folder), and the log in the
data folder. Handheld mode is unchanged by all of this.

## How to add things

**A new pad / MIDI function (action)**
1. Add an `ACT_...` id in `od2.h`: per-deck actions after their deck's
   group, continuous (knob/fader) ones in the continuous block.
2. Add its row to the `ACT[]` table in `mapping.c` (key for
   `mapping.conf`, display name, deck, continuous flag, and optionally
   `hide` = 1 to leave it out of the mapping menu).
   Then put it in `MENU_ORDER` (mapping.c) where it belongs in the menu (its
   group, A before B); the list holds every action once, hidden ones too (a
   hidden one sits after the shown row it lands on). A `_Static_assert` checks
   the count and `menu_build()` checks for doubles and gaps: a missing action is
   still shown, at the end, with a line in the log. The enum order is never the
   menu order, so ids (and old `mapping.conf` files, saved by name) never change.
   The menu walks rows, not action ids: `mapping_menu_rows()`,
   `mapping_menu_act(row)` and `mapping_menu_row(act)` skip hidden actions;
   `g_ui.sub_sel` stays an action id and `g_ui.sub_scroll` is a row. Hidden
   actions keep working from `mapping.conf` and the pad defaults, and
   `mapping_save()` writes them like any other. Redwave hides KEYLOCK, HPF,
   TEMPO0, EQ_RESET, GRID_UNDO, BRAKE, KEY_RESET (A and B), XF_LEFT /
   XF_RIGHT / XF_A / XF_B / XF_CENTRE, QUANTIZE, BROWSER, BROWSE_UP /
   BROWSE_DOWN. Why: a shorter list, without actions most setups don't need.
3. Handle it in `action_down()` / `action_up()` or `action_value()`.
4. Do **not** give it a default button.
5. Give it a short hint name in `HINT_DECK` (deck functions) or `HINT_GLOB`
   (others) in `ui.c` (decks4all's deck hint bar; Redwave does not draw
   it, but the table is kept so it can come back).

**The hint bar** (`draw_hints()` in `ui.c`): Redwave draws it on BROWSE,
Settings, its pages and the grid editor only. The deck screen has none: its
44 px (plus the gap) went to the two waveforms, `WAVE_H = (SCREEN_H - 374) /
2` (173 at 720; decks4all: `(SCREEN_H - 420) / 2`). Why: screen space. The
deck screen's lines would be built
from `g_pad_map` by `deck_hints()`; the other screens use templates in which
`@Y`, `@L1`, `@SEL`, `@START`, `@DPAD`, ... become gamepad button names or
keyboard keys (`KB_KEY[]` via `btn_label()` / `ui_btn()`; with the keyboard hotkeys OFF only
ENTER and the arrows keep keyboard names, the rest show the pad buttons; keep it in step with the menu keys in `main.c`
`key_event()`), `[ ... ]` is shown on a gamepad only and `{ ... }` on the
keyboard only. `g_ui.kb_hints` follows the last input device.

**The deck window's keyboard** (`main.c`, `key_event()`): on the deck screen
(no Settings, editor or BROWSE) keys go by scancode through `KEY_LAYOUT[]`
(also read by ui.c's F1 map, `draw_keymap()`, which names each key with
`SDL_GetKeyFromScancode()`) straight to `mapping_act_down()` / `_up()`, not
through `g_pad_map`; plain arrows and Enter still press D-pad / START, so
they follow the pad map. Shift + Left / Right = `ACT_LOAD_A` / `_B` on the
deck screen and in BROWSE (the helper does the same in its `key_down()`,
after its text boxes). Ctrl / Alt / GUI: no deck keys. Menus, Settings, the
editor and BROWSE keep the old keys-as-buttons (`press(b)`, by keycode).
Every press is remembered per scancode (`g_key_act[]` / `g_key_btn[]`), and
the KEYUP lets go of exactly that, whatever changed meanwhile;
`keys_release_all()` runs when the deck window loses focus. `g_ui.keymap`
(F1) takes every key but F1, Esc, F2, F3, F11 and Ctrl+F until closed (Esc
closes it first). Tests: `kd=NAME` / `ku=NAME` (SDL key names; `shift+`,
`ctrl+`, `alt+` prefixes; `Comma` for the comma), `kfocus` (focus lost),
`keylog` (both decks and what is open), `hotkeys=0/1` (as the Settings row),
`mclick=XxY` (a click in the deck window).

`g_set.kb_hotkeys` (Settings > Keyboard hotkeys, `SET_KBHOT`, settings.conf
`kb_hotkeys`, missing = 1): with 0, `key_event()` passes only F1, F2, F3,
F11, Ctrl+F and Esc on the deck screen, and in BROWSE / Settings / the editor
only plain arrows and Enter (as D-pad / START); letters, digits, punctuation
and Shift do nothing, so LShift is never SELECT and Shift+Enter never quits.
The helper's Shift+Left / Right checks it too. The F1 map shows the state and
flips it with Enter or a click on its switch (`deck_click()`, the only mouse
input of the deck window, `g_ui.keymap_btn[]` drawn by ui.c);
`hotkeys_watch()` lets go of held keys when it goes off. Keys are the only
input it touches.

**A new setting**
1. Bump `NSETTINGS` in `od2.h` (sub-page rows `SET_EFFECTS`, `SET_MAPPING`,
   `SET_AUDIO`, `SET_CREDITS` stay last, or move them along). Effects rows
   live in their own page (`NEFFECTS`, `effects_row_*()` in `settings.c`,
   `draw_effects()` in `ui.c`, `g_ui.sub` 4).
2. Add the name to `NAMES[]`, its value text to `settings_value()`, the
   change to `settings_change()` and load/save keys in `settings.c`.
3. The settings list scrolls, so any number of rows fits any screen.

**A new skin:** add a `Skin` (17 colours) to `SKINS[]` and its name to
`SKIN_NAMES[]` in `ui.c`, and bump `NSKINS` in `od2.h`. Only colours: layout
stays shared.

**Stick gestures** (`select_gestures()` in `main.c`) run when SELECT goes down
on the deck screen; the backspin itself is in `deck_render()` (`spin_req` /
`spin`), using the reverse-capable resampling path.

**A new stick FX:** add it to `fx.c` (keep it allocation-free and cheap),
and to the FX name list used by the settings rows. To offer it as a Beat FX
too, add it to `BFX_TYPES[]` (and `NBFX`); a tempo effect should take its
division from `s->div_fix` when that is set.

**Beat FX** (`fx.c`, the end of the file). One unit: `g_eng.bfx_type`,
`bfx_beat` (index into `BFX_BEATS`), `bfx_on`, `bfx_route` (bit 0 deck A,
bit 1 deck B), `bfx_tails`, `bfx_level` are plain fields the main thread
writes (as the stick FX amounts); RELEASE FX bumps the atomic `bfx_cut`
after clearing `bfx_on`. Each deck has its own slot `Deck.bfx`
(`fx_init_beat()`: 5 s echo and roll buffers, so 4 beats fit at slow tempos;
allocated at open). `fx_beat_process()` runs in the audio thread after the
channel fader: it copies the block, runs the effect at a fixed strength with
`div_fix` = the beat (echo, roll, gate, flanger and reverb read it; with
`div_fix` 0 the stick FX code is unchanged), and mixes wet / dry by the
smoothed depth times a 12 ms on / off gain; NOISE's own sound is also scaled
by the deck's level (fader x crossfader, 0 on an empty deck), passed in as
`lv0`..`lv1`. States: idle (costs nothing; an old echo buffer is cleared 128 KB
per block, also while another effect runs; ECHO waits for that sweep to finish,
~20 ms at most, rather than clearing it all in one callback), run, tail (echo / reverb: no new
input, ends after 0.3 s below -80 dB or 30 s), fade (then idle; also used to
switch effects). The channel switch arrives as two note flags
(`bfx_channel()`), or a third 1&2 note; a moment with neither keeps the route,
and `bfx_tick()` toasts the route once the switch has settled (80 ms).
`bfx_midi_log()` writes raw Beat FX section messages to `log.txt`. The mapping's
Beat FX defaults (`BFX_DEF[]` in `mapping.c`) are part of
`mapping_defaults()` and are offered to a `mapping.conf` without the
`beatfx_defaults 1` line, only where the note / CC is free; members of a
group (`grp`) are added all together or not at all. Channel 7 (0x96) gets only
BFX_CH3 (0x14): on the FLX4 that status is the browse section (0x47 = LOAD B).

**A credit:** add lines to `CREDITS[]` in `ui.c` and the library to
`THIRD_PARTY.md`.

## The helper window (`src/helper.c`, desktop only)
A second SDL window ("Redwave - library") made in `main()` after the deck
window when `g_desktop` is set. It shows the song list of `g_lib`
(sharing the selection `g_ui.sel` with the BROWSE overlay) or, in sampler
view, the 16 pads of the current bank.
- **Rendering:** its own `SDL_Renderer`, created **without**
  `PRESENTVSYNC` (two vsynced windows on one thread would halve the deck
  window's frame rate). `helper_frame()` runs after the deck window's
  present and redraws only when a signature of what it shows changes (at
  most 30 fps, ~10 fps while the library is analysed or samples load). It
  draws at the real pixel size, no logical size, so a resize reflows.
- **Fonts / colours:** the glyph atlas is packed once in `ui.c`
  (`font_bitmap()`); `ui_atlas_create(r)` makes a texture of it for any
  renderer. `ui_target_push(r, atlas)` / `ui_target_pop()` point the text
  batch and fill helpers at another renderer, and `ui_text()`,
  `ui_fill()`, `ui_color(UC_*)` ... expose them with the current skin.
- **Events:** the main loop hands every event to `helper_event()` first;
  key, text, mouse and window events carrying the helper's window ID stop
  there, so keys typed into it never reach the deck shortcuts. Closing the
  helper hides it. With two windows SDL only sends `SDL_QUIT` when the last
  one closes, so the main loop quits on `SDL_WINDOWEVENT_CLOSE` of the deck
  window. MIDI is polled and works whichever window has the focus.
- **Esc never quits.** The deck window's Esc (`esc_press()`, main.c, after
  the 1 s focus guard) backs out one level: a waiting button assignment or
  MIDI learn, a Settings page, Settings (saves), the grid editor, BROWSE;
  with nothing open it is ignored (one toast per session). The helper's Esc
  answers its question with no, ends a rename, closes its menu, or clears the
  search. Quitting is only the deck window's close button (or `SDL_QUIT`)
  and SELECT + START. Why: a stray key must never end a live set.
- **Sampler pads** light from `sampler_playing_mask()`, a 64-bit atomic the
  audio thread stores once per block (no locks).
- **Song list columns** (1.1.0): artist, title, BPM, key, length and, with a
  `ratings_file`, RATING; there is no deck A / B column and no A / B load
  buttons any more (tracks load with LOAD_A / LOAD_B, or Y / B in BROWSE), so
  the names start at the left edge. `nowplaying_was_played()` (a track on air
  for 15 s this session) draws the row's names and BPM in the faint colour,
  in the helper and in BROWSE; the selected row stays bright.
- **Deck window place and size** (main.c, desktop): `win_x`, `win_y`,
  `win_w`, `win_h` in `settings.conf` (`win_w = 0` or missing: never saved),
  stored on every move / resize of the plain window (`win_store()`: not
  while fullscreen, maximized or minimized) and written at quit and with any
  other settings save. At start (not fullscreen, no `--size` / `OD2_RES`)
  `win_restore()` puts the saved rect through `window_clamp()` (helper.c,
  the same rule as the helper window: the display holding the title bar's
  middle or left end, size trimmed, title bar on screen); when no display
  holds it, it is centred on the first display at its saved size, trimmed.
  The layout (`screen_pick()`) still comes from the default size, so the
  decks look exactly as they did. Why: the same layout every show. Test
  commands: `winclamp` (the rule on made-up displays), `wingeom=X;Y;W;H`
  (`;`, since `,` splits a script), `winlog` (the saved rect and what a start
  would do with it on this machine's displays).
- **Settings:** `helper`, `helper_x`, `helper_y`, `helper_w`, `helper_h`,
  `helper_top`, `helper_source` (`folders` or `crate:NAME`, opened again at
  start), `helper_sort` (`none` / `artist` / `title` / `bpm` / `key` /
  `length` / `rating`), `helper_sort_desc`, `helper_sidebar` (0 = collapsed),
  `helper_sidebar_w` in `settings.conf` (written once the window has been
  placed; `helper_w = 0` means first run: open it right of the deck
  window). A saved place is only used if its top edge is on a display that
  exists now. Changes are saved when the app quits.
- **Actions:** `BROWSE_SCROLL` (relative, two's complement: 1..63 forward,
  65..127 back; the jog wheels keep 64 +- n, see `rel_delta()`),
  `BROWSE_UP` / `BROWSE_DOWN` / `BROWSE_ENTER` / `BROWSE_BACK`, `LOAD_A` /
  `LOAD_B`, `VIEW_SONGS` / `VIEW_SAMPLES`, `HELPER_TOGGLE`,
  `WINDOW_SWITCH`, `CRATE_SCROLL` (relative like `BROWSE_SCROLL`; opens
  each source it reaches, stops at the ends), `CRATE_NEXT` / `CRATE_PREV`
  (wrap around). They work with
  the helper hidden (`helper_step()` then shows a toast).
- **Sources and crates:** the sidebar lists FOLDERS, the crates A-Z with
  their counts and "+ New crate" (inline name; right-click a crate for
  Rename / Delete, Delete asks in the window and removes only the `.m3u8`).
  It can be resized (grip) and collapsed (« / »); below 420 px it becomes a
  dropdown on the source line. Opening a crate calls
  `library_open_list()`: `g_lib` then holds the crate's tracks (no folder or
  UP rows, `g_lib.src == LIBSRC_LIST`), sorted by artist / title, and the
  same worker analyses them with the same cache. Tracks not on disk are
  `missing` (dimmed, "missing", refused by `load_to()`). `BROWSE_BACK`, and
  Backspace with an empty search, go back to FOLDERS (the folder and its
  selection come back). `source_step()` in `main.c` steps FOLDERS + crates
  for `CRATE_SCROLL` / `CRATE_NEXT` / `CRATE_PREV`: the name shows at once
  (a toast, and the sidebar row), and `source_poll()` opens the source once
  the knob has rested 0.4 s, so turning through ten crates opens one.
  `source_follow()` scrolls the sidebar / dropdown to the highlighted source
  when it moves to another one (compared by name, so crates added or deleted
  above it don't count), and keeps a visible one in view when the window or
  the list changes; otherwise the scroll is the mouse wheel's.
- **Opening is cheap:** opening a folder or a crate touches no track file
  on the UI thread (a 5000-track crate lists in ~30 ms). Names come from the
  crate's `#EXTINF` (kept; Mixxx's metadata) or the file name; the worker
  then reads, per track, whether the file is there, its tags (`read_tags()`
  reads only the TIT2 / TPE1 / TKEY frames and seeks past cover art) and its
  cache header, queues that under `g_lib.mu`, and `library_poll()` (UI
  thread, every frame) copies the queue into `g_lib.e` (bumping
  `g_lib.infos`). Only then does it analyse what has no cache. A track not
  checked yet is checked with one `stat()` when it is loaded.
- **Library threads:** only the UI thread changes `g_lib.e` / `g_lib.n`, and
  only with the worker stopped (`library_open*` join it; `library_list_add`
  / `library_list_remove` swap or compact under `g_lib.mu`). A new list is
  built privately and swapped in under the mutex; the mutex is made once and
  never destroyed. The worker and the loaders write BPM / duration through
  `library_note()` under the mutex and bump `g_lib.notes`; the audio thread
  never touches `g_lib`.
- **Sorting:** a click on ARTIST / TITLE / BPM / KEY / TIME cycles A-Z ->
  Z-A -> default, with an arrow on the sorted column. The sort is a view
  order (`g_rows`, indexes into `g_lib.e`; `g_lib.e` is never reordered), so
  `g_ui.sel` stays on its track. Folders and UP stay on top; comparisons use
  the search fold; ties go by artist, then title; tracks without a value
  (pending, failed, missing) go last both ways. KEY sorts on the Camelot
  wheel (1A 1B 2A ... 12B) by the key number (tag, Mixxx import or
  detection, see *Musical keys*) whatever notation is shown, a tag that is no
  key A-Z after it, no key last. New BPMs
  re-sort a BPM / TIME sort at most once a second (`helper_poll()`) without
  moving the scroll or the selection. While the helper is visible,
  `BROWSE_SCROLL`, Up / Down and LOAD follow the visible order
  (`helper_step()`). The BROWSE overlay on the deck screen keeps `g_lib.e`
  order.
- **Adding to crates:** drag one track or the marked ones (Ctrl-click
  toggles, Shift-click marks a range) past 6 px onto a crate in the sidebar
  or the open dropdown; a ghost label follows the mouse and the crate under
  it lights up. Right-click a track: "Add to crate >" and, in a crate,
  "Remove from crate". Delete in a crate removes the selected / marked
  tracks; Ctrl+Z puts them back (one level). Explorer drops
  (`SDL_DROPBEGIN` / `SDL_DROPFILE` / `SDL_DROPCOMPLETE` with the helper's
  window ID) onto a crate, or onto the list while a crate is open, add the
  files (folders recursively, at most 5000 files per drop); anything else
  dropped on the helper browses to it like a drop on the deck window.
- **Focus:** F3 / `WINDOW_SWITCH` -> `helper_focus_switch()`, Ctrl+F ->
  `helper_focus_search()` (songs view). Both use `SDL_RaiseWindow` +
  `SDL_SetWindowInputFocus`; a refusal is logged (`helper: focus to the
  ... window refused`), since some window managers block focus stealing.

## Vinyl brake (`engine.c`)
PLAY on a playing deck (with `brake_ms` > 0 in `settings.conf`, default
1000, 0 = instant stop) or `A_BRAKE` / `B_BRAKE` (1000 ms when the setting is
0) call `brake_start()` under `engine_lock()`, like every other deck
command; the audio thread never locks. `deck_render()` then runs the brake
branch: speed = v0 * (1 - t/len)^1.3, ramped per sample through the
resampler (keylock is bypassed so the pitch falls), with the gain faded
over the last 15 % so the very slow end does not rumble. At the end it
sets `playing = 0` itself. The deck travels len / 2.3 seconds of track
(0.217 s for 500 ms). PLAY during the brake cancels it and keeps playing;
jog touch, spin, CUE, load and any other stop clear `brake`. The sync PLL
leaves braking decks alone. `playing` stays 1 during the brake, so
now-playing and the UI count the deck as playing until it stops.

## Quantized PLAY (`engine.c`, `play_align_apply()`)
Settings > Play button quantization (`play_quant`, `g_eng.play_quant`).
`deck_play()` sets `Deck.play_align` when PLAY starts a deck (not a coast or
a preview end); the audio thread handles it in the first sub-block of
`engine_render()`, after `sync_update()`: the deck's `pos` moves by the
smallest shift (at most half a beat, compared on the finer grid for half /
double tempo) so its beat phase
equals the playing deck's. A place before the track start: `pos` stays 0 and
`Deck.pre` holds the frames still to go (at most half a fine beat, scaled so a
deck at another tempo starts on the other deck's beat too). `deck_render()`
counts it down at the deck's speed, silent, and plays the rest of the sub-block
in which it runs out from exactly frame 0; without the 2 ms de-click if the
track starts quiet (`PRE_QUIET`). Meanwhile the deck is `playing`, `cur_speed` is 0
and `deck_beat_phase()` counts `pre`, so SYNC stays locked. Every jump, load,
PLAY, BRAKE, backspin or platter touch clears it (a beat jump forward keeps the
phase, one back does nothing). No move when the other deck is stopped, braking,
spinning, scratched or coasting, when either has no grid, when the tempos
are more than 8 % apart (`PQ_MAX_TEMPO_DIFF`), in a loop, or when both decks
start in the same block. A moved deck re-runs `sync_update()`, restarts
WSOLA there and counts as a jump (de-click). It replaced 1.0's `play_wait`
(silent until the next beat, SYNC only). Test builds log each move from the
main loop (`pq_log_poll()`): `play quant: deck B shift +12.3 ms (phase lead
0.433 / deck 0.000) sync 1`.

## Quantized cues and loops (`engine.c`, `snap_beat()` / `beat_floor()`)
With `g_eng.quantize`, CUE and new hot cues go to the beat nearest the
playhead (`snap_beat()`), a loop starts on the beat at or just before it
(`beat_floor()`). The grid runs on before 0:00, so near the start that beat may
lie outside the file: a cue then stays at the playhead, a loop starts at 0
(its length stays whole beats, so it wraps in time). A beat less than 1 ms
(`GRID_START_EPS`) before 0:00 counts as at 0:00, as `.grid` files are rounded.
A loop stays inside the file: `deck_beat_jump()` moves a loop and the playhead
by fewer whole beats, or not at all, and `loop_fit_end()` moves a new or longer
loop back by whole beats when it would end after the last frame.

## SYNC: the playing deck leads (`engine.c`, `sync_roles()`)
`Deck.sync` marks the follower; at most one deck has it. `on_air()` ranks a
deck: 2 playing, 1 braking or backspinning, 0 stopped or a CUE preview. When the
follower ranks higher than the leader, they swap roles:
the playing deck gets sync 0, pll 1 and keeps its `tempo`, the other one gets
sync 1. It never swaps back by itself. This runs every sub-block before
`sync_update()`, and under `engine_lock` in the UI functions that move a tempo.
Equal ranks never swap, so a cancelled brake changes nothing and two braking
decks stay as they are; a scratched or coasting deck counts as playing. SYNC
pressed on the higher-ranked deck (`deck_sync_toggle()`) toggles the
other deck's SYNC, so it never moves the playing deck. `sync_update()`
skips a track without a grid, so a loaded deck takes the tempo over once its
track is analysed. At the range limit pll stays 1 (no common beat to lock to);
`deck_sync_poll()` (UI thread) shows the out-of-range message once per load.
A follower that ranks below its leader is held (`deck_sync_held()`): tempo
fader, TEMPO 0, +-1 BPM and keyboard / gamepad nudges leave its tempo and SYNC
alone (toast `DECK A follows deck B`; the fader's once per load), RESET SYNC
only resets the key shift. Not held when either track has no BPM.

## MIDI jog platter: release coast (`engine.c`)
The top platter (`JOG_TOP`, touch) drives the playhead in platter mode
(`mj_follow`). Releasing it on a playing deck at `JOG_COAST_MIN` (4x) or more,
measured over the last 70 ms in 5 ms buckets and capped at 8x, starts a coast
(`mj_coast`): speed = play + (v0 - play) x exp(-t / 0.7 s); it ends within
0.15x of play speed or after 3 s (or on PLAY, CUE, a hot cue, a jump, a load,
a re-touch, BRAKE (which starts from the coast's speed) or the track's
start / end), then the 15 ms release glide hands back to normal play. A
paused deck flicked the same way spins down (tau 0.55 s, ends below 0.05x)
and stays paused. Untouched wheel ticks during a coast and for 0.3 s after a
release (`JOG_GRACE_SEC`) are the platter spinning on and are ignored. In a
loop the platter target wraps with the playhead. Platter mode with no touch
and no ticks ends after 5 s (`JOG_IDLE_CAP_SEC`). A leader in platter mode
does not drive the follower's PLL.

With SHIFT held the FLX4 sends note 0x67 for the touch instead of 0x36 (and
0x48 for CUE instead of 0x0C), so SHIFT pressed or let go mid-hold makes the
release arrive as the other note. `midi_shift_release()` in `mapping.c` ends the
hold then: for a note off whose own press was never seen, and for the touch also
when nothing is mapped to that note. A press of the SHIFT note does nothing by
itself, so SHIFT + jog stays a search. `midi_touch_clear()` ends both touches,
and a CUE the controller holds, when it comes or goes. There is no timeout on a touch: a platter may
be held still for as long as the DJ likes, and that sends nothing. If a release
were lost in some other way, touching the platter again and letting go ends it.

Every build logs touches (at most 20 lines per deck and second) and the deck's
state when a load is refused because it plays. Test builds also log every
release and coast end to `log.txt` (`jogdiag_poll()`: the audio thread hands plain
structs through a small lock-free ring); `joglog=1` logs every block.

## Songs database (`src/songs.c`)
`<data>/songs.tsv` (`path<TAB>artist<TAB>title`, `#` comments, an empty field
= no override) is read once by `songs_load()` before the library opens, into
an open-addressing hash keyed like the library's paths (separators and, on
Windows, case folded); afterwards it is only read, so any thread may look up.
`songs_apply()` runs wherever a track gets its name (`library.c` for list and
folder entries and the worker's tags, `track_load_named()` for the decks), so
the precedence is songs.tsv, then a crate's `#EXTINF`, then tags, then the
file name, and `nowplaying.json` / `history.jsonl` carry the same names.
`tools/import_mixxx_songs.py --out FILE` writes it from Mixxx's library
(opened read-only, `--dry-run`, `--compare N`).

## Musical keys (`src/keys.c`, `analysis.c`, `engine.c`)
- **One number:** a key is Mixxx's ChromaticKey everywhere (`Track.key_id`,
  `LibEntry.key_id`, the cache, the import): 1-12 = C Db D Eb E F F# G Ab A
  Bb B major, 13-24 = Cm C#m Dm D#m Em Fm F#m Gm G#m Am Bbm Bm, 0 = unknown.
  `key_parse()` reads any notation (musical "F#m" / "Gb minor" / "Ebm" / the
  flat and sharp signs, Camelot "8A", Open Key "1m" / "1d"); `key_text()`
  writes it in **Settings > Key notation** (`key_notation = camelot |
  musical | openkey` in `settings.conf`, default Camelot). `key_rank()` is the
  Camelot wheel order (1A 1B 2A ... 12B), used by the helper's KEY sort
  whatever is shown. `Track.key` / `LibEntry.key` keep the tag's own text
  (shown only when it is no key and nothing else knows one).
- **Where a key comes from** (`key_resolve()`): the file's TKEY tag when it
  parses as a key, else `<data>/keys_imported.tsv` (loaded once at start by
  `keys_import_load()`, before the library opens; a hash of path -> key with
  the crates' path rules: separators ignored, case-insensitive on Windows;
  read-only afterwards, so loaders and the worker look up without a lock),
  else the app's own detection from the analysis cache. `key_src` says which
  (`KEYSRC_TAG / MIXXX / DETECTED`).
- **Detection** (`KeyDet` in `analysis.c`, plain C, no new libraries): mono,
  4th-order low-pass and decimation to ~5.5 kHz, 8192-point Hann frames (hop
  4096), magnitudes 50-1800 Hz; frames under -55 dBFS skipped; each frame
  whitened (minus the mean of +-1/6 octave around each bin) and normalised,
  then summed per bin. At the end: 120 pitch-class bins of 10 cents, tuning =
  circular mean inside the semitone, a 12-bin chroma around that tuning, and
  Pearson correlation of the squared chroma with 24 rotations of Temperley's
  revised profiles (Essentia's "temperley"; they beat Essentia's EDM-made
  "edma" set on a 300-track test library), minor scores x1.02. No key when the best
  correlation is under 0.35, or under 0.45 with a flat chroma (drums). On
  600 test tracks with a Mixxx key: 58-59% the same key, +9-10%
  relative, 13% a fifth away, 6-7% parallel, ~12% other; ~49 ms per track
  (10 ms per minute of audio) on top of a ~390 ms decode. `analyzer_want_key()` runs it inside the normal analysis
  stream (same decode); the library worker asks for it only when a track
  has neither a tag key nor a Mixxx key. Caches written before keys existed
  have no key trailer: the worker's third pass decodes such tracks once more
  for the key alone (`cache_set_key()` adds the trailer and keeps the rest),
  and a deck loading one feeds the key detector from its own decode.
  `keytest=LIST[|DUMP]` in a test script runs the detector over a list of
  files (timed; DUMP holds the summed spectra for offline tuning).
- **Key shift** (`Deck.key_shift`, -12..12 semitones, written by the UI under
  `engine_lock()` like the other deck commands, 0 on load): the WSOLA key
  lock reads each grain resampled by `pitch = 2^(shift/12)` (cubic for the
  grain, linear for the correlation search) while the grains still advance by
  the deck's speed, so the pitch moves and the tempo does not. Grain changes
  overlap-add over 512 samples, so a shift never clicks. With **key lock
  off** a shift still goes through WSOLA, with `pitch = speed * 2^(shift/12)`:
  the pitch keeps following the tempo as on vinyl and the shift adds to it (as
  Mixxx does); KEY LOCK stays off. Once a deck has gone through WSOLA this
  way it stays there (`Deck.ks_path`) until it stops, even after KEY RESET,
  because jumping back to plain resampling mid-play clicks; pitch == 1
  takes the old code path bit for bit. Jog platter, scrub, brake and
  backspin bypass WSOLA as before (the shift pauses for them); leaving WSOLA
  for them carries the step over as the fading offset (`mj_dc`), as the
  platter does. Key lock off and a deck standing still (tempo -100 %) is
  silent (`Deck.ks_still`) and fades back in when it moves; the effective
  key then leaves the tempo out (no log2(0)).
- **WSOLA position** (`ws_heard()`): output sample k of a step is the
  Hann-weighted blend of this step's grain (`prev_start + k*pitch`) and the
  previous one (`pp_start + (512+k)*pp_pitch`); that is what is heard. The
  correlation search moves a grain up to +-384 frames; on a tie (silence,
  click tracks) it now keeps the nominal place (it used to take -384, 8.7 ms
  late, and kept it). `Deck.pos` is the nominal position plus the heard
  offset smoothed over ~0.5 s (`Wsola.off_s`), so SYNC and the beat phase
  follow the mean and not the per-grain sawtooth (a few ms with the tempo or
  key moved; the hop times (pitch - speed)). Leaving or restarting WSOLA
  (key lock off, pause, brake, jog, standstill) continues from the heard
  position (`ws_settle()`), unless a jump moved `pos` meanwhile; a held
  platter's target moves with it, so it keeps its place. Quantized PLAY
  restarts WSOLA from the aligned position. Test builds: the
  `wslog` script command logs pos, heard and the smoothed offset per deck.
- **Key engine** (`Settings.key_classic`, `key_plan()` in `engine.c`,
  `keyrb.c`): RUBBER BAND or CLASSIC. CLASSIC is the WSOLA described above,
  bit for bit. RUBBER BAND only leaves the *pitch* to the library:
  - **Feed.** The track is read at the deck's own speed by a 32-tap sinc
    (`read_rs()`), so tempo, SYNC corrections, jog bends and loop wraps are in
    the feed, exact to the sample. The shifter (`RubberBandLiveShifter`, the
    R3 engine, medium window) then corrects the pitch by `shift / speed` (key
    lock on) or `shift` (off): one frame out per frame in, 512 at a time. So
    the pitch cannot follow the PLL.
  - **Position.** The place in the track of every fed frame is kept
    (`ring_w`); what is heard is `delay` frames behind the feed. `delay_at()`
    models the shifter's delay by pitch, measured on clicks and drum attacks
    (at pitch 1 `rbs_new()` measures it at start). `Deck.pos`
    is the heard position. After a tempo or key move the feed is steered by at
    most 1 % until it is back in place, the pitch following.
  - **Starts.** The shifter reads about 60 ms ahead and needs about 30 ms to
    warm up, so a start, a jump or a loop edited under what was already read
    plays on CLASSIC (or on the plain track, if that was playing) and
    crossfades over 512 frames (`KR_WARM`, `KR_FADE`, `KR_RUN`). `key_pump()`
    spreads the warm-up: one block per 128 frames for both decks together, so
    two decks jumping at once do not spike a callback. Leaving the shifter, at
    any moment of this, keeps 512 frames of what would have played on (cover
    and fade included) to fade out under what takes over (`key_tail()`,
    `key_tail_plain()`; `key_tail_ws()` when CLASSIC gives way to the plain
    track). A tail never turns back at a loop's end, and a tail still playing
    goes on inside the next one. A loop changed ahead of the feed is simply followed
    (`kr_loop_ok()`); behind it, the shifter starts again. A short
    loop pressed late in the beat can end several of its lengths behind the
    playhead: `loop_back()` goes back by whole lengths, so it stays on the beat.
  - **Pitch 1** (`KR_DRY`): the track itself, no shifter, no CPU. Outside
    0.6 - 1.7 times in speed or pitch, and for the platter, brake and
    backspin: as CLASSIC. The shifter is never run at such a speed, so one at
    or near 0 cannot reach it.
  - **Audio thread:** all memory is allocated per deck in `fx_setup()`. The
    library's resamplers grow their buffers when the pitch goes further than
    ever before, so `rbs_new()` visits both limits (`RBS_PMIN`, `RBS_PMAX`)
    first and `kr_block()` never goes past them. The
    library's `reset()` allocates, so it is never called: the history is played
    out. Pitches are rounded to 4096/n (0.4 cent), because its resampler
    rebuilds a table as long as the ratio's denominator at each change. After
    some pitch changes a block comes out a sample or so short; `rbs_run()` mends it.
    If a shifter cannot be allocated, its deck plays on CLASSIC and Settings says so.
  - **CPU** (i7-10700F, both decks shifted, 512-frame callback = 11.6 ms): 10 -
    12 % on average; worst callback 35 - 45 % in a mix, 58 % seen with both decks
    jumping every 250 ms, 66 % with other programs busy too. With callbacks of
    64 frames a single block can take the whole budget: use CLASSIC there.
  - Test builds: `keyengine=0|1` (1 = CLASSIC); `wslog` also logs the
    shifter's state, pitch, warm-ups and mended blocks.
  - Updating the library: replace the files in `third_party/rubberband/` (same
    subset, unmodified), then measure `delay_at()` again.
- **Effective key** (`deck_key_effective()`): the track key + the shift + (key
  lock off) `12 log2(1 + tempo)`, rounded to a semitone. The deck header
  shows it, with a small `+N` in the deck colour while shifted; the helper's
  KEY column shows it in the deck colour on a row loaded on a deck when it
  differs from the track key. now-playing and history are unchanged.
- **Actions** (no default buttons): `A_KEY_UP` / `A_KEY_DOWN` (+-1, range
  +-12), `A_KEY_RESET`, `A_KEY_SYNC`, and the same for B. KEY SYNC
  (`key_sync_choose()`, 1.3.1) only looks at shifts within +-2 semitones
  (`KEY_SYNC_MAX`; a shift of n moves 7n Camelot steps). Classes
  (`key_sync_class()`): 0 same key, 1 relative (same number), 2 next number,
  same letter, 3 next number, other letter. Best class tier first (0 and 1
  together, then 2, then 3), then the smallest shift, then same before
  relative, then down before up. With two known keys some shift always fits
  (the offsets {0, +-2, +-5} and their neighbours cover all 12 numbers). An
  unknown key on either deck: a toast, nothing changes, return -99. The
  KEY SYNC light and `deck_key_matched()` are on while `key_sync_class()` of
  the two effective keys is >= 0, shifted or not; up / down / reset have no
  light. `key_compatible()` (same number) is kept but no longer used. Every
  key action logs one `key:` line (`key_action_log()`): deck, action, own
  and effective key, the other deck's effective key, shift before and after,
  key lock, playing or not. The test command `keysyncall` checks all 24 x 24
  pairs with key lock on and off.
- **RESET SYNC** (`deck_sync_reset()`, keys.c; `A_SYNC_RESET` / `B_SYNC_RESET`,
  one-shot, no light): sync 0, pll 1, tempo 0 and key shift 0 in one
  `engine_lock` (the SYNC off / TEMPO 0 and KEY RESET writes; de-click and the
  `ks_path` latch stay the audio thread's), toast `DECK A: RESET -- 128.00 BPM,
  8A` (BPM and / or key left out when unknown). A deck synced to the reset
  deck is unsynced in the same lock and keeps its current tempo (it may be on
  air), unless it is held (`deck_sync_held()`): then it stays synced and takes
  the reset tempo. A mapped MIDI tempo fader does not jump afterwards (pickup, below).
  Beat jump +-8 (`A_JUMP_FWD_8` / `A_JUMP_BACK_8`, B the same) is
  `deck_beat_jump(d, +-8)`. Test command `deckpos` logs both decks' position in
  frames, beat length, BPM, sync, tempo and shift.
- **Hot cue hold-to-preview** (`deck_hotcue()` / `deck_hotcue_up()`,
  engine.c; `action_up()` calls the latter for A/B_HOTCUE_1..8, so MIDI note
  off, note on with velocity 0 and pad releases all end it). An empty pad
  sets the cue; on a playing deck a set pad jumps (as before). On a stopped
  deck it jumps and starts the CUE button's preview: `cue_preview = 1`, plus
  `hc_preview = i + 1` (main thread) saying which pad owns it. Release does
  what `deck_cue_up()` does -- `playing = 0`, `cue_preview = 0`, `jump_to()`
  the hot cue (de-click by `jump_to`, no vinyl brake) -- only if that pad
  still owns the preview. PLAY clears `cue_preview` (and `hc_preview`), so
  the deck plays on (CUE does the same); CUE's release leaves a pad's preview
  alone; another set pad during a preview takes it over. The CUE light is
  dark during a pad's preview (`deck_cue_led`). `action_up()` for
  A/B_HOTCUE_DEL_n also calls `deck_hotcue_up(n)`: with SHIFT pressed
  mid-hold the FLX4 sends the pad's note off as the delete note. A pad
  deleted mid-preview stops on the main cue at release. PLAY that ends a
  preview is never moved by quantized PLAY (`play_align_apply()` skips a deck
  with `cue_preview`). `hc_preview` can be stale after the audio
  thread ends a preview (end of track, brake); readers check `cue_preview`
  too. Why: audition from a cue before playing it, like the CUE button.
- **Tempo +-1 BPM** (`deck_bpm_step()`, engine.c; `A_BPM_UP` / `A_BPM_DOWN`,
  B the same, one-shot, no light): tempo = (track BPM x (1 + tempo) +- 1.0) /
  track BPM - 1, clamped to +-`range`, written in one `engine_lock`; toast
  (`msg`) `DECK A: 127.00 BPM` (`(range limit)` when clamped). No grid / no
  track: `DECK A: no BPM yet`, nothing changes. A synced follower's tempo is
  rewritten by `sync_update()` every block, so a step there would be lost:
  its SYNC goes off in the same lock and the step starts from the tempo it
  was following (` -- SYNC off` in the toast), as `deck_tempo_nudge()` does
  for a tempo fader move on a follower. On the leader it just moves the
  leader; the follower follows. Why: quick, exact tempo moves during a set.
- **Tempo fader pickup** (`tempo_fader()`, mapping.c, main thread): the MIDI
  `A_TEMPO` / `B_TEMPO` fader is absolute. Per deck it remembers the tempo
  (and range) it last set; when the deck's tempo or range differs at its next
  message, something else moved it (SYNC, TEMPO 0, RESET SYNC, +-1 BPM,
  keyboard / gamepad nudges, Settings) and the fader is not picked up: its
  values are ignored until one lands within 1 % of the travel (0.02 x range)
  of the current tempo, or the sign of fader - tempo flips between two
  messages (it crossed; both positions are compared with the current tempo).
  A message that repeats the fader's position is ignored, and so is every move
  on a stopped deck that follows the playing one (`deck_sync_held()`); pickup
  applies afterwards. One toast per un-pick (`DECK A: move the tempo
  fader to +0.00% to take over`), and log lines `mapping: tempo fader ...`.
  At start (position unknown) the first message takes over on a stopped or
  empty deck; on a playing or synced one it only records the position. Loading keeps the
  tempo, so the state stays. Keyboard / gamepad tempo is relative and has no
  pickup. Why: no tempo jumps after a reset or a button change.
- Test commands: `A.keyup` / `A.keydown` / `A.keyreset` / `A.keysync` /
  `A.keyshift=N`, `keys` (both decks: track key, source, shift, effective key
  in all notations, matched), `keylib` (the song list's keys and sources),
  `keyparse` (all notations of all 24 keys round trip), `keynote=0/1/2`,
  `keytest=LIST[|DUMP]`.

## Media Foundation decoding (`src/mfdec.c`, Windows)

`decoder_open()` (track.c) sends `.mp4 .m4a .aac .webm .opus .ogg .wma` to
`mfdec_open()`, and an `.mp3 / .flac / .wav` whose dr_* decoder fails too.
`is_audio_file()` lists the same extensions, so the folder scan, crates, the
helper's Explorer drops and the sampler see them; on other systems the list
and `decoder_open()` are as before (`mfdec.c` compiles to nothing).

- **Threads:** each open calls `CoInitializeEx(COINIT_MULTITHREADED)` on its
  own thread (a thread already in STA keeps it: `RPC_E_CHANGED_MODE` is fine
  for the Source Reader) and the close balances it; `MFStartup(MFSTARTUP_LITE)`
  runs once per process (`InitOnceExecuteOnce`: a second thread waits until
  the first one's MFStartup has returned). No `MFShutdown`: loader threads
  may still be decoding at exit, and Windows frees it with the process.
  Callers: `od2-loader`, `od2-library`, `od2-sampler`, and the test mode's
  `keytest`.
- **Sniffing first:** `media_magic()` reads the first 16 bytes: MP4 / MOV
  boxes (`ftyp moov mdat free skip wide pnot styp` at offset 4), EBML (WebM),
  `OggS`, the ASF GUID (WMA), `RIFF`, `fLaC`, `ADIF`, ADTS and MPEG audio
  frame sync, `ID3`, `FORM`. Anything else is "not an audio or video file"
  and never reaches MF. The match also picks the demuxer: the resolver gets a
  name with that container's extension (`a.mp4`, `a.webm`, ...; ID3 / FORM
  keep the file's own), so an AAC file called `.mp3` opens as AAC and MF
  never tries every demuxer in turn.
- **Opening without leaks:** the pieces are made one by one: `MFCreateFile`
  (byte stream), `IMFSourceResolver_CreateObjectFromByteStream` (media
  source), `MFCreateSourceReaderFromMediaSource`; the close (or a failed
  open) releases the reader, calls `IMFMediaSource_Shutdown` and closes the
  byte stream. `MFCreateSourceReaderFromURL` leaked about 4 handles on every
  failed open (damaged MP4s); now 0 (100 failed opens: same handle count).
  The WebM demuxer itself (Web Media Extensions) keeps 2 handles per file it
  opens, good or bad; nothing on our side frees them. The library worker
  remembers files it could not decode (path + `plat_file_stamp()`, a 4096
  ring, this session), so opening the folder again does not try them again;
  a changed file is tried.
- **Streams:** all streams deselected, then
  `MF_SOURCE_READER_FIRST_AUDIO_STREAM` selected: a video track is never
  decoded. Output type: float32 (else PCM16) at the stream's own rate and
  channels (NaN becomes 0); `read_stereo()` folds it to stereo and
  `decoder_read()` resamples as for the other formats.
- **Format changes:** the open decodes the first sample before it reports
  channels and rate, so a stream that settles its format then (HE-AAC / SBR
  can) is read right. `MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED` later is
  re-read; the same format goes on, a different one (an ADTS stream that
  turns mono, or changes rate) stops the track there with
  `mfdec: FILE: the audio format changed mid-track (...): stopped there`
  (the deck's rate and channels are fixed).
- **More than two channels** (5.1 concert videos, and multichannel WAV /
  FLAC too): `downmix_init()` in track.c sets a standard downmix for the
  WAV / FLAC / MF channel orders (3 = L R C, 4 = L R Ls Rs, 5 = L R C Ls Rs,
  6 = L R C LFE Ls Rs, 7 = + Cs, 8 = L R C LFE Lb Rb Ls Rs): centre and
  surrounds at -3 dB into their side, LFE left out, everything divided by
  the sum of one side's weights so nothing clips. Mono and stereo take the
  old code path (byte-identical).
- **Sample order, not timestamps:** decoded samples are handed out back to
  back. WebM timestamps are whole milliseconds, and following them put
  360-frame gaps in Opus; MF already applies Opus pre-skip.
- **AAC priming:** the MP4 source ignores the edit list, so the 2048 priming
  samples of ffmpeg-made M4As stay in (46 ms late). `mp4_priming()` reads
  `moov/trak(soun)/mdia/mdhd` (time scale) and `edts/elst` (first non-empty
  edit's media time) of the first sound track and that many frames are
  dropped at the start (not over 2 s: that is an edited clip, not priming).
  Checked against ffmpeg by cross-correlating the first 10 s: 0 frames apart
  for M4A, MP4 videos (no edit list), HE-AAC MP4, mono AAC, WebM and Opus. The end padding is not
  trimmed (a few ms of silence at the end).
- **Speed:** a 4-minute MP4 video decodes in about 0.6 to 0.8 s (an MP3 of
  the same length about 0.22 s); WebM / Opus at 48 kHz about 1.2 s with the
  resampling. Playback starts on the first chunk, as for MP3.
- **Failure:** `decoder_error()` (per thread) says why: the HRESULT text, or
  for a `.webm / .opus / .ogg` that starts like WebM or Ogg but has no
  source or decoder, "Windows has no decoder for .webm: install Web Media
  Extensions" (a broken file gets the plain reason). The loader logs
  `load: cannot decode FILE (why)`, the library worker `library: cannot
  decode REL (why)` (once per file and session); the deck stays empty. A
  truncated MP4 plays what is there. Test command `handles` logs the
  process's open handles (Windows) for leak checks.
- Links `mfplat`, `mfreadwrite`, `mfuuid` (and the `ole32` already there).

## Song ratings (`src/ratings.c`, main thread)

Settings.conf `ratings_file` (CONTROLS.md has the format): a JSON object of
songs read whole (`plat_read_shared()`: shared read / write / delete on
Windows, held open only for the read; a writer's tmp + replace should retry if it fails in that moment) by `ratings_poll()` on
the main thread when `plat_file_stamp()` (mtime + size) changed, at most
every 5 s; a small strict parser (depth 64, strings cut at 512 bytes, 4 MB
cap) builds a new table with two folded hashes (artist + title, and the
key), then one pointer swap replaces the old one. Lookups (BROWSE, the
helper's RATING column and its sort, which looks up once per sort into an
array) are on the same thread; the library worker and the audio thread
never see it. Bad input keeps the last good table. `ratings_gen()` makes the
helper redraw / re-sort.
Tests: `ratings` (log the counts), `rlist=N` (the stars of the first N
library tracks), `ratingscheck=TSV` (how many songs.tsv names would show
stars), `realwait=MS` (real time passes, so another program can replace the
file mid-run).

## Controller lights (`src/midiout.c`, main thread)
- **Port filter** (`plat_midi_port_ok()`, input and output, every backend):
  ports named like loopMIDI / Mixxx / MIDI Through / Virtual / Wavetable /
  VirMIDI and anything with "Mixxx", the four configured feed ports, plus the user's own loopMIDI
  ports named in the `midi_ignore` setting (`plat_midi_set_ignore()`, "a;b;c",
  up to 16, case-insensitive parts of names) are never picked on their own (a light sent to a loop-back port comes back as a
  button press); OD2_MIDI_DEV can name one, and then it opens as an input
  only -- except the four stream feed ports (their configured names), which are never an input
  (`plat_midi_port_feed()`). An output opens only when OD2_MIDI_DEV is set or the name matches an
  `EXTRAS` controller. Empty names never match. Skipped ports are logged once.
  "VirMIDI" (Linux snd-virmidi) counts as virtual too.
- **Input pick** (`plat_midi_pick_input()`): with OD2_MIDI_DEV unset, a known
  controller (FLX4) first, any other non-virtual port only when none is
  plugged in (loopMIDI ports can be named anything). A known controller that
  will not open (Mixxx holding it) is never passed over: "is busy" is logged
  once and the 2 s rescan in `mapping_midi_poll()` picks it up when free.
- **Output port:** `plat_midi_out_open()` opens the output that belongs to
  the input device `mapping.c` chose (Windows: same name, else a name that
  contains it; same `OD2_MIDI_DEV` filter; Linux: the raw-MIDI file opened
  read / write). It is opened after the input and closed with it when the
  device goes away. Never in test mode. Sysex goes out with
  `midiOutLongMsg` and one prepared header; a keep-alive that finds the last
  one still in flight is skipped, so the main thread never waits (closing
  waits at most 20 ms). A failed send leaves the cache alone (tried again next
  frame); 50 failures in a row drop the output, and `midiout_frame()` opens it
  again every ~2 s while the input is open.
- **Generic feedback:** every button action learned on a note sends its
  state (`led_value()`: 0x7F / 0x00, blinking computed from the frame time)
  back to that note, only when it changes (cache per channel / note). The
  cache is cleared on connect (full refresh); every 5 s a sweep re-sends the
  cached lights (learned and extras), 6 per frame. Momentary actions (beat jump, browse, ...)
  send nothing.
- **Extras** (`EXTRAS[]`, matched on the device name): `connect`, `claim`
  (notes the extras drive this frame; the generic part skips them), `frame`,
  `off`, and `never`: notes no message may ever go to, checked in `note()`,
  the one place every light goes through (refresh, sweep, retries, quit). On
  the FLX4 these are the pad-mode buttons (0x90 / 0x91 notes 0x1B 0x69 0x1E
  0x6B 0x20 0x6D 0x22 0x6F): a host message there switches the pad mode. A
  learned action on one of them is logged once per connect ("no light for").
  `echo`: notes whose presses are echoed back. The FLX4 only switches pad
  mode once the host echoes the mode button (0x7F on the same status / note,
  as the Mixxx DDJ-FLX4 script's padModeKeyPressed does), so `midiout_input_note()`,
  called by the input parser on every note-on / note-off, sends that echo at
  once, whatever is learned there (the learned action still runs). It is the
  only message allowed to those notes and bypasses `note()`, the cache, the
  sweep and the quit list. It goes out whenever the output port is open, also
  with the lights OFF (keep-alive stopped) and during MIDI learn; nothing is
  sent to a mode note at connect. DDJ-FLX4 (from the Mixxx DDJ-FLX4 mapping): keep-alive sysex every 200 ms,
  level meters CC 0x02 on 0xB0 / 0xB1 (the deck screen's meter scale, <= 30 Hz,
  on change), track-loaded animation 0x9F, the sampler bank on 0x96 / 0x97
  notes 0x30-0x33 (claimed for 1.5 s after a bank change when they are
  learned pads, else always), loop IN / OUT / RELOOP and SHIFT + PLAY / CUE
  when no action is learned there, and the script's shutdown list at quit
  (each note sent once). The keep-alive pauses during MIDI learn. Diagnostic:
  every 10 s `midiout: keepalive echo N CCs` logs how many CCs arrived within
  30 ms of a keep-alive (Windows: timed in the MIDI callback), to find out
  whether the FLX4 answers it with its knob positions.
- **Setting:** `midi_leds` (default 1). OFF sends everything dark once and
  then nothing at all (not even the keep-alive).

## Stream feeds (`src/feeds.c`, main thread)

Compatible, message for message, with the Mixxx controller scripts that send the
same messages (the table is in `port/decks4all/CONTROLS.md`). Setting `g_set.feeds` (`SET_FEEDS`), per
session only: it always starts at 0 and is never written to (or read from)
`settings.conf`, so Redwave and Mixxx never both feed by accident.
`settings.c apply()` calls `feeds_enable()`. Its row (and Controller lights)
toggles once per press: no auto-repeat while LEFT / RIGHT is held.

- **Names:** settings.conf `feed_port_bpm`, `feed_port_samplers`, `feed_port_hud`,
  `feed_port_lights` (defaults `RedWave BPM`, `RedWave Samplers`, `RedWave HUD`,
  `RedWave Lights`). Port names can be changed in settings.conf (feed_port_bpm,
  feed_port_samplers, feed_port_hud, feed_port_lights). `settings_load()` trims them
  (empty = default, at most 63 bytes) and hands them to `plat_midi_set_feed_ports()`
  before the first MIDI poll; `plat_midi_feed_name(slot)` returns the name in use. Set
  once and read only on the main thread (no UI row; a change needs a restart).
  Guards: a name under 4 bytes or one `midiout_known_controller()` knows falls back to
  the default (logged); `plat_midi_port_feed()` is never true for a known controller.
  `plat_midi_feed_pick()` (pure, the tests call it from `portcheck`) chooses the port:
  exact name, else the first containing it, skipping known controllers in every pass
  and, in the substring pass, a port named exactly as another slot.
  `settings_save()` writes the names in use back.
- **Ports:** `plat_midi_feed_open(slot, name)` opens a WinMM output by exact
  name, else the first one containing it, and only names that
  `plat_midi_port_feed()` lists (the allow-list). The same function makes
  `plat_midi_port_ok()` refuse those names for everything else: inputs (even
  named by `OD2_MIDI_DEV`), light outputs and the auto-pick. Virtual-port
  blocking is otherwise unchanged. Never opened in test mode; other systems
  have stubs (loopMIDI is Windows-only). A missing port: one toast, then a
  quiet retry every 5 s. A failed send closes the port (retried the same way).
  When the lights port (re)opens while a deck is on air, CC21 is sent again.
- **When:** `feeds_frame(now)` runs every frame after `midiout_frame()` (app
  loop and test loop). Per frame: beats, sampler starts / stops (edges of
  `sampler_playing_mask()`, an atomic), HUD values (sent on change, all of
  them on enable, on a port (re)open and on a track load via `load_seq`).
  Every 100 ms (after a stall: one tick, then on from now, like a Mixxx
  timer): the BPM port (each pair on change or
  every 10 ticks) and the light state machine for on air (a new deck on air
  must hold for 1.5 s).
- **On air (BPM port):** `air_deck()` uses `deck_air_level(k)` (nowplaying.c,
  shared with `nowplaying.json`): fader^2 x crossfader gain x `trim_gain()`, the
  amplitude gain the engine applies (engine.c multiplies the same three), or -1
  when the deck is not audible (stopped, fader < `NP_MIN_VOLUME` 0.1, crossfader
  gain <= `NP_MIN_XFADE` 0.05, trim gain < `NP_MIN_TRIM` 0.05). The deck on air
  keeps it while audible, until the other one is above it x `AIR_SWITCH_RATIO`
  (1.41 = 3 dB, the ratio nowplaying.c also uses) for `AIR_SWITCH_TICKS` (10 =
  1 s) in a row. Grace: when the deck on air stops (not playing) it is held for
  `AIR_GRACE_TICKS` (40 = 4 s, `NP_GRACE_SECONDS`); the other deck is compared
  with its last audible level, and a new `load_seq` on it ends the hold. A deck
  playing on but turned down gets no grace. With none on air the louder audible
  deck takes it at once (ties: A); nothing audible = 0. CC22/54 is that deck's length; CC20/52 that
  deck's BPM, or with none on air the playing deck with the highest level above
  0. Each change is logged (`feeds: on air B (level A 0.405, B 0.573)`).
  nowplaying.c keeps its own timing (3 s switch, 15 s on air, 4 s grace).
  `lights_tick()` runs after `bpm_tick()` and takes `g_air_cur` as its
  candidate (1.5 s hold), so beats (note 36) come from that deck and note 37
  marks a real change. With feeds on and a sample sounding the loop does not
  idle, so sampler ends are seen promptly; otherwise the idle loop still wakes
  at least every 250 ms and the ticks catch up.
- **Beats:** Mixxx's `beat_active` rises when the play position passes a grid
  beat; here the floor of `deck_beat_phase()` goes up by 1-2 between frames
  of a playing deck. Jitter: one frame (~16 ms at 60 fps; 11.6 ms per test
  block). Jumps / loops / backward movement just resync.
- **Mapping:** filter = 0.5 + 0.5 x (stick UP amount - stick DOWN amount)
  (UP = HPF by default = Mixxx's knob right); EQ `eq[2]/eq[1]/eq[0]` = low /
  mid / high and `trim` are already 0..1 with 0.5 = unity, like Mixxx's
  normalized parameters (the knob position, not the gain: `trim_gain()`, engine.c,
  is 24 dB x (trim - 0.5), -12..+12 dB, times a linear fade from 1 at 0.06 to 0
  at 0.02, silent below); round(x x 127) as JavaScript `Math.round`. Duration =
  `deck_length()` rounded, the same as `nowplaying.json`.
- **Off / quit:** "nothing on air" (CC20/52 0, CC22/54 0, CC21 0, HUD CC6 0 on
  both channels, lights CC21 0 if a deck was on air), then the ports close.
- **Tests:** `feedfake=1` (every port a fake that logs
  `feedout: t T  PORT  B0 14 09`), `feedmiss=PORT` (that fake port is missing;
  `feedmiss=none`), `feeds=0/1`, `feedstats`.

## Files the app writes

In the data folder (`OD2_DATA`, the port's `data/` on handhelds, the
per-user folder on desktops):

| File | Content |
|--|--|
| `settings.conf` | `key=value` settings |
| `mapping.conf` | `pad plain|select BUTTON ACTION` and `midi note|cc CHANNEL NUMBER ACTION` lines |
| `cache/*.od2` | analysis per track (BPM, grid, waveform bands, then an optional key trailer `OD2K` + int32 key 0-24 once key detection ran), keyed by path + size + mtime |
| `cache/*.grid` | hand-edited beat grids (editor, or the A_GRID_SNAP / B_GRID_SNAP deck actions; snapping while playing aims GRID_SNAP_LATENCY_BLOCKS = 2 output blocks behind the rendered position, see `deck_grid_snap()` in `editor.c`; the snapped beat becomes beat 1, so `first_beat` can move by whole beats: the lights feed renumbers its beat count, and a roll waiting for its line starts over) |
| `cache/*.cues` | hot cues 1-8 and the main CUE point per track, in seconds |
| `music_dir.txt` | the folder browsed last (all versions) |
| `keys_imported.tsv` | read only: keys Mixxx detected, `path<TAB>key 1-24` (header line `# decks4all keys_imported v1`), written by `tools/import_mixxx_keys.py` |
| `crates/*.m3u8` | one crate per file, UTF-8 extended M3U: `#EXTM3U`, `#PLAYLIST:display name`, then `#EXTINF:secs,Artist - Title` and the absolute path per track (native separators; a path once, compared case-insensitively on Windows). The file name is the crate name made safe (`<>:"/\|?*` -> `_`, reserved names prefixed); the real name is in `#PLAYLIST:`. `tools/import_mixxx_crates.py` writes the same format from Mixxx (read-only on its database) |
| `nowplaying.json` | both decks and the deck on air, rewritten (at most ~1/s) when something changes, and at least every 30 s |
| `history.jsonl` | one line per track that went on air (audible 15 s; breaks under 4 s keep it on air), written at that moment: `time, deck, artist, title, duration, bpm` (stream bots read these live), then `key` / `key_played` (Camelot), `session` (one id per app start), `play` (1, 2, .. in the session), `feeds` (Send stream feeds on). New fields only ever go at the end |
| `history_ends.jsonl` | one line when a song from `history.jsonl` leaves its deck (a new load, an eject) or the app quits: `session, play, time` (to join it), `deck, artist, title, ended` (last audible), `audible_s` (audible seconds of the whole load), `feeds` (on at any audible moment), `closed` (quit while audible). A separate file so that no reader of `history.jsonl` takes it for a song; a crash writes none |
| `my_ratings.json` | the user's own stars (library window), written by Redwave: `{"_format": "..", "Artist - Title": {"artist", "title", "stars": 1-5, "time"}}`. A damaged file is moved to `my_ratings.json.bad`; an unreadable one is never replaced in that run; a failed save keeps the ratings in memory and retries |
| `ratings_history.jsonl` | one line per own rating change: `time, artist, title, stars` (0 = cleared), for recaps ("rated this month") |
| `samples/bank1..4/` | read only: sampler files, sorted by name into slots 1..16 (`OD2_SAMPLES` overrides) |
| `log.txt`, `log-1.txt` .. `log-5.txt` | desktop log of this run and of the last five, newest first; renamed at start by `log_rotate()`. If `log.txt` can't be renamed (open elsewhere), the new run is added to it (handheld: the launcher writes `log.txt` in the port folder) |

All saves write a temporary file and then replace the old one, so a crash
or power loss never leaves a half-written file.

**One copy per data folder (Windows).** `plat_single_instance()` runs first in
`main()` (not in test mode), before `log.txt` or any setting is opened. It owns
a named mutex made from the folder's real path until the process ends, so
Windows frees it after a crash too, and a test build with its own folder is not
blocked by a normal one. The owner's process id is in a small shared memory
block next to it: a new copy also waits for that process to be gone, because
the lock goes before its files and ports. If the older copy stays, a message box
asks (Try Again is the default); the older window is not raised, as that could
put it over the message. If the guard itself fails, the app starts.

## Testing

### Offline test mode
No audio or video hardware needed; runs faster than real time.

    OD2_TEST=1 SDL_VIDEODRIVER=dummy OD2_MUSIC=~/Music OD2_DATA=/tmp/od2 \
    OD2_LOAD_A=a.mp3 OD2_LOAD_B=b.mp3 OD2_SECONDS=20 \
    OD2_SCRIPT="0:A.play,0:B.play,1:B.sync,5:A.eqlow=0,10:shot=/tmp/s.png" \
    OD2_WAV=/tmp/out.wav ./build/decks4all.host

`OD2_SCRIPT` is `time:command,...`. Deck commands start with `A.` or `B.`
(`play`, `cue`, `sync`, `seek=`, `tempo=`, `vol=`, `trim=` (knob 0..1), `filter=`, `loop`,
`loopx=`, `jump=`, `keylock`, `range=`, `zoom=`, `eqhi=` / `eqmid=` /
`eqlow=`, `killhi` / `killmid` / `killlow`, `jog=`). Others: `xfade=`,
`xcurve=`, `skin=`, `shot=FILE.png`, `browser=1`, `settings=1`,
`setsel=N`, `subsel=N`, `press=BUTTON`, `release=BUTTON`, `midi=B0_14_7F`,
`outmode=`, `pflA=1`, `pflB=1`, `hpauto=0/1`, `kbhints=0/1`, `select=1` (hold SELECT), `bpmrange=K` (0 AUTO, K = 50+10K .. 2x), `waitlib` (wait for analysis), `stickAx=` / `stickAy=` / `stickBx=` / `stickBy=` (fake stick positions, -1..1), `fxstate`, `bfxstate` (the Beat FX unit and each deck's slot: busy, energy of its effect signal), `bfxbusy`, `limiter=0/1` (as the Settings row), `limlog` (the limiter's delay, reduction, and what its safety clamp caught), `setlog` / `setlog=4` (the settings rows / the effects page as shown), `setpress=N` (pad button N on the settings pages), `map=LBBAA` (layer L, button BB, action AA, e.g. `map=312`), `cuemix=`, `cuelvl=`, `mono`, `pq`,
`fxAu` / `fxAd` / `fxBu` / `fxBd`, `hpfA` / `hpfB`, `editor=N`, `edseek=`,
`edshift=`, `edbpm=`, `edbeat`, `edzoom=`, `edlog`, `edclose`, `state`,
`vols`, `bench=FRAMES`, `act=KEY` (press + release) / `act=KEY=1` / `act=KEY=0` (hold / release) / `act=KEY=0..127` (knobs; `64+-n` for jog wheels), any `mapping.conf` action, e.g. `act=SMP_1`, `learn=KEY` (MIDI learn), `mapsave`, `esc` (Esc in the deck window), `maplist` (the mapping menu as shown), `mapstep=N` (move its selection N rows), `sub=N` (Settings page: 1 mapping, 2 audio routing, 3 credits, 4 effects), `uistate` (log what is open), `cues` (log cue points), `grid` (log both decks' grids and `.grid` files), `load=0/1` (reload a deck's track), `smp` (sampler stats), `np` (log `nowplaying.json`). Helper window: `helper=0/1` (creates it in test mode too; the dummy video driver allows the window, else it draws offscreen), `hview=0/1` (songs / samples), `hsearch=TEXT`, `hsize=WxH`, `hshot=FILE.bmp`, `hlog` (view, size, filter, selection, visible rows, deck paths), and synthetic input sent to it: `hkey=NAME` (SDL key name, e.g. `Down`, `Escape`, `Tab`; `hkey=shift+Left`), `htext=TEXT`, `hclick=XxY`, `hdbl=XxY`, `hwheel=N` / `hwheel=N@XxY` (with the mouse there), `focus` (= F3), `findkey` (= Ctrl+F). Mouse on the helper: `hdown=XxY` / `hup=XxY` / `hmove=XxY` (press, release, move: drags), `hrclick=XxY` (right-click), `hmods=ctrl|shift|ctrl+shift|none` (modifiers for the next clicks and keys). Crates: `crate=NAME` (create), `crename=OLD|NEW`, `cdel=NAME`, `cadd=NAME|PATH|PATH...`, `csel=NAME` / `csel=folders` (open a source), `csort=artist|title|bpm|key|length|rating|none` (a trailing `-` sorts descending), `cdrop=XxY|PATH|PATH...` (an Explorer drop on the helper at XxY), `clog` (source, counts, the crate list), `ccat=NAME` (the `.m3u8` as on disk, then as read back), `cfname=NAME` (its safe file name), `setsave` (write `settings.conf` now), `libwait=MS` (up to MS ms of real time for the library worker, applying what it read; `waitlib` waits until it is done); `csel` logs how long the UI thread took. `OD2_SCRIPT=@FILE` reads the script from a file (one command per line, `#` comments). Brake: `brakems=N` (set
`brake_ms`), `A.brake` (= A_BRAKE), `spdlog=1` (log speed, playing and
position every block while a deck brakes, and the reason for any silent
block). Lights: `ledfake=NAME` (a fake output that logs every message as
`ledout: t T  90 0B 7F`, ` re` marking a forced re-send; "FLX4" in NAME adds
the FLX4 extras), `leds=0/1`, `ledstats`, `ledquit` (lights off as at quit;
the test also does this at its end), `ledfail=N` (the next N fake sends fail),
`portcheck` (the port filter over a list of names; `portcheck=a;b;c` renames the three
user-port slots, to try `midi_ignore`), `feedfake=1`,
`feedmiss=PORT`, `feeds=0/1`, `feedstats` (stream feeds), `toast` (log the toast text), `learn=off`, `A.spin`
(backspin). See `run_cmd()` in `main.c`.

`OD2_RES=WxH` picks the screen size in test mode (default 720x720).
The log ends with `test: N playing blocks, 0 silent (dropouts)`.

### Screenshot regression (do this before every release)
Take the same screenshots with the previous release and your build at
720x720 and compare the pixels (RGB, not alpha); every screen must be
identical unless you meant to change it. Then look at 640x480 and
1280x720.

### Performance
- `bench=300` in a test script draws 300 frames and logs ms per frame.
- On the device, `log.txt` prints a status line every 15 s with the audio
  callback load (`dsp`), frame rate and CPU ms per frame.
- `valgrind --tool=callgrind` on the host build is a good guide to where
  instructions go; MP3 decoding (Media Foundation for MP4 / M4A) dominates loading, `engine_render`
  playback.

## Other useful environment variables

| Variable | Effect |
|--|--|
| `OD2_MUSIC`, `OD2_DATA` | music and data folders (handheld: set by the launcher) |
| `OD2_SAMPLES` | sampler folder (holds `bank1` .. `bank4`) instead of `<data>/samples` |
| `OD2_DESKTOP=0/1` | force handheld or desktop behaviour |
| `OD2_RES=WxH` | screen / window size |
| `OD2_FULLSCREEN=0/1` | fullscreen (handheld default 1, desktop 0) |
| `OD2_FPS` | frame rate cap (normally from Settings) |
| `OD2_RATE`, `OD2_BLOCK` | audio sample rate and block size |
| `RW_TEST_BUILD` (compile-time define) | test builds: window titles "Redwave TEST", their own data folder (`redwave-test` instead of `decks4all`), jog diagnostics and `play quant:` lines in `log.txt` |
| `OD2_MIDI_DEV` | MIDI device: a path on Linux, part of the name on Windows/macOS |
| `OD2_BTN_*`, `OD2_AXIS_*`, `OD2_INVERT_*`, `OD2_DEADZONE` | raw joystick layout (set by the PortMaster launcher) |
| `OD2_PAD_DEBUG=1` | shows raw button numbers on screen |
| `OD2_LOG_STDERR=1` | desktop: log to the terminal instead of `log.txt` |
| `OD2_DEBUG_TEMPO=1` | prints the tempo decisions (octave check) for each analysed track |
| `OD2_DUMP_ONSET=FILE` | writes the onset curves of the analysed track (research tool) |

## TAP BPM (`editor.c`, `analysis.c`)
`deck_tap_bpm(k)` (k 0 / 1 deck, 2 grid editor; UI thread) takes the tap
time (`g_tap_clock`, the test clock in test mode) and the deck position
(latency-corrected as GRID SNAP). It needs the deck playing (not cue
preview, brake or spin); a pause over 2 s, another track or a tempo move
starts over. `tap_fit()`: a tap under half a beat after the last kept one is
a double and is dropped, a gap rounds to whole beats (a missed tap), and a
line fit gives the period. At 8 kept taps a worker thread (`SDL_CreateThread`,
the track retained) feeds a fresh `Analyzer` with the decoded PCM and calls
`analyzer_tempo_near(hint, 3 %)`: the fold score over the whole track, swept
in steps of a quarter of the fold's peak width, refined, then rounded: the
nearest whole BPM wins when the drift to it over the track is under 0.04
beats (as `analyzer_finish()`) or, inside the taps' window, its fold is
>= 0.99 x the best (`TEMPO_ROUND`: a short or kick-less file folds about as
well over a few tenths of a BPM); otherwise the fraction stays, snapped to
a .5 only when the drift to it is under 0.04 beats. (Fractional songs fold
2-77 % worse at the whole BPM in the tests; one at 136.013, 2 %, was the closest.) The result counts as clear when
the fold is >= 1.5, >= 1.25 x the median of the sweep, and not at the edge
of the window; otherwise the tapped value is used, rounded to a whole BPM. The phase (with a clear
tempo): `analyzer_attack_peaks()` over the 32 beats either side of the taps,
which does not see the taps. The worker's analyzer keeps a second 1 ms
envelope for it (`analyzer_want_attacks()`, the > 3 kHz band; the load-time
analysis does not keep it). Per band (full and > 3 kHz): the 1 ms energy
averaged over 16 ms, the rise of its log over 8 ms, the two summed and folded
on the period at 1 ms over the whole beat; peaks at least half the highest
and 20 ms apart are the candidates, each refined with a 4 ms average within
+-10 ms (+6 ms and +1 ms for how early the two windows read an onset,
measured on a synthetic kick), scored as the fold peak over its mean (a
clear kick: about 4 to 15). The taps' circular mean then picks one: score
>= 2 (`TAP_KICK`) and >= 0.75 x the strongest (`TAP_REL`; near the taps
only), within 0.15 beat
(`TAP_NEAR`), the highest score x a Gaussian of the distance (sigma 0.12
beat, `TAP_SIGMA`), so the nearest clear attack wins unless a
slightly farther one is much stronger. The taps only choose the beat number
(nearest the middle tap). None near the taps (a breakdown, or taps well
off): the same over the whole track, within a quarter beat (`TAP_NEAR_T`),
where an attack within 0.3 beat (`TAP_AROUND`) of one 1/`TAP_REL` x
stronger does not count (a 16th: taps 60-80 ms late on a 150 BPM track
landed on one 100 ms late; an off-beat half a beat away still counts, as on
tracks whose off-beat bass is the stronger); none there: the whole track's nearest
clear one at any distance. A runner-up at >= 0.7 of the winner
(`TAP_UNSURE`), a winner past `TAP_FAR` (0.2 beat), or past `TAP_NEAR`
with a rival >= 0.85 x the winner (`TAP_RIVAL`, counted as above) on the
taps' other side within 0.4 beat of them (`TAP_RIVAL_D`; late taps between
0.15 and 0.2 beat with no such rival are common and were right in the
tests, while a miss at +94 ms on a 170 BPM track had the kick on the other side), an attack >= 1.3 x the winner
within `TAP_AROUND` (`TAP_STRONG`; a winner near the taps is also checked
against the whole track's attacks, the same one within 0.06 beat,
`TAP_SAME`), or a far one makes the toast say `check the beat`. No clear
attack at all (no clear tempo, a drone, silence): as before, `analyzer_beat_pull()` onto
the attacks near the taps, else `beat_offset()`'s stack, else the fold's own
phase, and the toast says `no clear kick: beats near the taps`. (The older
pull alone followed the taps: the bare 1 ms energy of a loud bass ripples
with its waveform, so the steepest rise within +-40 ms was nearly anywhere
and the median sat near the window's centre.) Beat 1 is the new beat
nearest the old beat 1.
The worker runs at `plat_lower_thread(8)`, as the loader. Refusal: when
the taps are more than 3 % off the old BPM and not an octave of it, the
fold at the old BPM is measured too; if the best fold near the taps is
under 0.6 x that (`TAP_OLD_WINS`), `refuse` is set and `tap_poll()` changes
and saves nothing (`g_tref[k]` remembers the taps by path and the deck's
`load_seq` -- the editor's `g_ed_seq` -- never by Track pointer, since a freed
track's address comes back); the next refused set on the same load within
1 % (`TAP_FORCE`) and 30 s (`TAP_FORCE_S`) is applied as tapped. A load,
GRID SNAP, GRID UNDO and the editor's revert / open / close forget it. The
running tap sequence is tied to the same `seq`. Taps are
refused outright while the deck's loop is on.
`tap_poll()` (every frame, UI thread) applies it: `bpm_change_protect()`
first unsyncs a playing deck that follows the tapped one, and the tapped
deck itself when it is SYNC's playing follower and `deck_air_level() > 0`
(heard in the main mix: fader >= 10 %, crossfader gain >= 5 %, TRIM >= -26
dB); both keep their speed exactly (the PLL's share goes into the tempo, so
the tempo fader needs pickup as after any SYNC). That tempo can be past the
range (up to about +-19.5 % at +-16 %): `tempo_fader()` then counts the end
stop on that side as picking up, and `tempo_glide_poll()` (from
`mapping_midi_poll()`, every frame) moves the tempo to the fader's value at
1 %/s; fader moves change its goal, SYNC or another tempo change stops it.
Then `grid_set()` + `grid_override_save()` and the undo slot, or the
editor's `apply()`. The undo slot keeps the grid from before the first of
several tap sets (`tap`); `none` marks a track with no grid before: undo
removes the `.grid` and goes back to the cached analysis, or to no grid.
Speed = 1 + tempo does not depend on the track BPM, so the tapped deck
changes speed only as an unheard follower.

## Tempo detection, in short
`analyzer_finish()` in `analysis.c`: onset curves at 100 Hz (kick band +
high band) -> autocorrelation peaks between 60 and 260 BPM, plus their
doubles and halves -> each refined to the tempo whose beats fold sharpest
over the whole track -> candidates an octave apart form a family, and the
sharpest family wins (this rejects the 2/3 and 4/3 tempos that off-beat hats
create) -> start in 88-176 BPM and double while the off-beat holds the same
kick (kick-band onsets on the half beat >= 70 % of the beat and >= 1.2x
sharper kick fold at the double). It was tuned on house, tech house, techno,
psytrance, hardstyle, hardcore and frenchcore up to 245, drum & bass, dubstep
and hip-hop. With **Settings > BPM range** set
(`g_bpm_lo` > 0), step 3 instead puts the tempo into `lo .. 2*lo`. The cache
file's version word carries that `lo`, so results for another range count as
not analysed. A change here must keep house results identical; bump
`CACHE_VER` in `track.c` so caches are rebuilt.
