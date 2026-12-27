<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="art/logo/redwave-wordmark-preview.svg">
    <img src="art/logo/redwave-wordmark-panel.svg" alt="Redwave" width="480">
  </picture>
</p>

<p align="center">
  <b>A two-deck DJ app built for live streaming.</b> 🌊<br>
  Mix with your controller, keyboard or mouse, and let your whole stream ride the wave.
</p>

<p align="center">
  <img alt="License: GPL-3.0-or-later" src="https://img.shields.io/badge/license-GPL--3.0--or--later-red">
  <img alt="Platform: Windows" src="https://img.shields.io/badge/platform-Windows-lightgrey">
</p>

---

**Redwave** is a lean, fast two-deck DJ player for streamers who DJ live. It plays your own music files, keeps the decks in sync and in key,
works hand in hand with a Pioneer-style controller (or just your mouse and
keyboard), and sends what is happening
on the decks out to the rest of your stream setup, so overlays, lights and
avatars can follow the music.

### Built on decks4all by Kim Schultz

Redwave is a modified version of
[decks4all](https://github.com/kimschultzdev/decks4all) by **Kim Schultz**, a
lovely, lightweight two-deck player. All the hard parts (the decks, analysis,
sync, effects) are Kim's work. We bent it towards live streaming.

> **Redwave is a modified version of [decks4all](https://github.com/kimschultzdev/decks4all)
> by Kim Schultz**, released under the same licence, the GNU General Public
> License version 3 or later (GPL-3.0-or-later, see [`LICENSE`](LICENSE)).
> Modified by Aika, 2026. What changed, and why, is in
> [`CHANGES-REDWAVE.md`](CHANGES-REDWAVE.md); changed source files say so at the top.
>
> Not affiliated with or endorsed by the original author. Please report Redwave
> problems here (GitHub issues), not to Kim. Kim's original README is kept in
> [`docs/ORIGINAL-README.md`](docs/ORIGINAL-README.md).

## Screenshot

![Redwave decks](docs/screenshots/deck-redwave.png)

| Library window | Skins |
|---|---|
| ![Library window](docs/screenshots/library.png) | ![Skins](docs/screenshots/skins.png) |

## What's new in 1.3.1

1.3.1 is the first Redwave release published here as a download. This list
includes what came in 1.3.0; the download also holds everything from 1.2 and
1.1 (below).

- **TAP BPM** for a track whose BPM came out wrong: tap 8 beats while it plays (keys **G** and the key right of **L**, a click on the deck's BPM number, or a mapped button). Redwave finds the exact tempo in the track near your taps and puts the beats on the kicks; GRID UNDO takes it back. Sloppy taps on a good grid change nothing (tap again to force), and a deck you hear never changes speed because of it
- **KEY SYNC** shifts at most 2 semitones: the same or relative key if it is that close, else the nearest key one Camelot number away
- **F4** opens and closes Settings, also with keyboard hotkeys off
- **Mouse control**: each deck has a row of buttons (CUE, play, SYNC, headphones, beat jumps, loop, hot cues), and VOL, TRIM, EQ and the crossfader can be dragged; click the overview to jump, drag a waveform to scrub. Settings > Mouse control on the decks turns the deck buttons off for a show; a controller fader the mouse moved waits until you reach it, so nothing jumps
- **Set up by mouse**: a library icon and a gear (Settings) under the crossfader; Settings, BROWSE and the mapping page work by click and wheel
- **Load songs by mouse**: right-click a song in the library window > **Send to deck A / B**, or drag it onto a deck
- **Your own song ratings**: click the stars in the library window's RATING column (1 to 5, click again to clear); every change is kept with its date
- **Song logs and recaps**: `history.jsonl` now also records the key, the session and whether the stream feeds were on, and `history_ends.jsonl` when each song really ended; the **recap script** (`tools/redwave_recap.py`, in the zip and here) turns them into a recap file for a show, week, month or year, ready to give to an AI chat or to make recap cards (needs Python, see [`docs/RECAPS.md`](docs/RECAPS.md))
- **Button & MIDI mapping** shows your keyboard keys (KEYBOARD column) when no gamepad is connected
- Times never show 60 seconds (01:60.0 is now 02:00.0)
- The log has one line per key action and per TAP BPM

## Also in this download: 1.2

- **Play from the keyboard**: deck A on the left hand, deck B on the right, **F1** shows the keys; Settings > Keyboard hotkeys turns them off for typing in chat
- **Rubber Band** key lock and key shift: key changes stay steady, deep bass included
- **SYNC follows the playing deck**: loading or starting a song never changes the speed of the one on air
- **Limiter** (-1 dBFS) on the master and the headphones, last in the chain
- **TRIM** from -12 to +12 dB, with mute all the way left
- **GRID SNAP** makes the beat you snap beat 1 of the bar
- The stream feed's deck on air follows the trims and the crossfader, and the lights follow it
- Button & MIDI mapping lists the functions by what they are for
- Cues stay at the very start of a song, and an early PLAY keeps the first kick
- Loops can't run off the start or end of a song
- On Windows: plays MP4, M4A, AAC, WMA, WebM, Opus and Ogg files, and only one copy runs at a time
- A new logo and icon

## Also in this download: 1.1

- **Beat FX** for the DDJ-FLX4's BEAT FX section, and a Settings > Effects page
- **Quantized PLAY** starts at once, lined up with the playing deck (with or without SYNC)
- **Key lock** stays on the beat, and switches on / off without a click
- **Jog release coast**: flick the platter and let go, and the record spins on
- **Song names database** (`songs.tsv`, importable from Mixxx) for clean artist / title names
- **Rating stars** in the library from a ratings file (for example your chat's votes)
- Songs played this session show greyed; no more deck A / B column
- Sampler volume in Settings

All the details: [`CHANGES-REDWAVE.md`](CHANGES-REDWAVE.md).

## Features

### Mixing
- Two decks playing MP3, FLAC, WAV and AIFF (on Windows also MP4 / M4A / AAC, WMA, WebM, Opus and Ogg, music videos included: sound only), with BPM and beat grid analysed once and cached
- SYNC with phase lock, quantized cue, quantized PLAY, loops and beat jumps (including +-8 and +-16)
- Key lock (tempo without pitch change) that stays exactly on the beat
- RESET SYNC puts a deck back on the track's own BPM and key in one press
- Hot cues (8 per deck, saved per track) and a beat grid editor
- **TAP BPM**: tap 8 beats to fix a wrong BPM; the exact tempo comes from the track itself
- 3-band isolator EQ, stick FX (filters, echo, roll, reverb, gate and more), five crossfader curves
- **Beat FX**: one tempo-synced effect unit (echo, reverb, roll, gate, crush, flanger, noise) on deck A, B or both, with echo and reverb tails
- TRIM per deck, vinyl brake on stop

### Controller
- Made for the **Pioneer DJ DDJ-FLX4**, and works with other MIDI controllers, gamepads and keyboard
- No controller? Play from the **keyboard**: deck A on the left hand, deck B on the right; **F1** shows the keys, **F4** opens Settings (also with keyboard hotkeys off)
- Jog wheels: side nudge, top platter with release coast, touch and fast search
- Performance pads, with hot cue hold-to-preview
- The **BEAT FX** section: FX SELECT, BEAT left / right, LEVEL / DEPTH, ON / OFF, RELEASE FX and the channel switch
- Button lights, level meters and loop lights sent back to the controller
- Tempo **+1 / -1 BPM** buttons and **soft takeover** on the tempo fader (no jumps after a reset)
- MIDI learn for almost everything
- No controller at all? The **mouse** plays too: deck buttons, faders, knobs and the crossfader

### Library
- Crates, with drag and drop, from the library window or straight from Explorer
- Sort by artist, title, BPM, key, time or rating
- A **separate, resizable library window**, so you can pick the next track without covering the decks; songs played this session show greyed
- **Clean song names** from `songs.tsv`, without touching your files
- **Your own rating stars** (1-5), a click in the library window; or stars from a ratings file another program writes (for example your chat's votes), updated within seconds
- **Send to deck A / B** from the right-click menu, or drag a song onto a deck
- One-time import of your **Mixxx** crates, playlists, keys and song names

### Keys
- Key from the file's tag, or detected by Redwave itself
- Camelot, musical or Open Key notation
- **Key shift** of up to 12 semitones without changing the tempo
- **Key sync** to bring a deck into the other deck's key, its relative, or the nearest neighbour on the Camelot wheel, never more than 2 semitones away

### For streamers
- **Now-playing JSON and history**: `nowplaying.json` shows both decks and the one on air, and `history.jsonl` logs every track that went on air
- **Recaps**: `tools/redwave_recap.py` turns that history into recap files for a show, week, month or year (see [`docs/RECAPS.md`](docs/RECAPS.md))
- **loopMIDI feeds**: sends BPM, on-air deck, beat pulses, knob positions and sampler triggers over virtual MIDI ports (loopMIDI), so overlays, light shows and avatars can follow the music
- **Sampler** with 4 banks of 16 one-shot pads, fired from the controller or the library window, with its own volume
- Esc never quits, and the deck window remembers where it was, so every show starts the same

### Look
- **10 skins**, including the new dark **REDWAVE** (black and red, like the logo; the default), **MIDNIGHT** and **GRAPHITE**

## Download

Get **`redwave-1.3.1-Windows.zip`** (or the newest `redwave-<version>-Windows.zip`)
from [Releases](../../releases), unzip it anywhere and run **`redwave.exe`**.
Windows 10 or 11, x64. No installer: it is a single portable file. The zip
holds one folder, `redwave`, with `redwave.exe`, `README-Windows.txt`,
`CONTROLS.md`, `LICENSE` (GPL-3.0), `THIRD_PARTY.md`, the licence texts of
the parts built in (`LICENSE-SDL2.txt`, `LICENSE.font-barlow.txt`,
`LICENSE-MinGW-w64-runtime.txt`), and the recap script:
`tools/redwave_recap.py` with its guide `RECAPS.md` (the script needs
[Python](https://www.python.org) 3.8 or newer; Redwave itself does not). The
source of each release is the tag of the same name here (for 1.3.1: `v1.3.1`).

Settings, mapping, crates and the analysis cache live in `%APPDATA%\decks4all`.
The decks4all name of that folder is kept for compatibility, so an existing
decks4all setup carries over.

## Quick start

1. Run `redwave.exe`.
2. Music: it starts in your Windows **Music** folder. For another folder, drag it (or any track in it) onto the window, or go there in BROWSE (Left = folder up, Right = open); it is remembered. New tracks are analysed in the background, a few seconds each, then cached.
3. Sound: pick the output (and a headphone output for cueing, if you have one) in **Settings > Audio routing & headphone cue**. To open **Settings**: click the **gear** under the crossfader, or press **F4** on the keyboard; on a gamepad press **START** (BROWSE), then **R2**.
4. Load a song: **F2** (or the library icon under the crossfader) opens the library window; right-click a song > **Send to deck A / B**, or drag it onto a deck. Then play with the mouse (the buttons under each deck), from the keyboard (**F1** shows the keys; Enter in that map turns the keyboard hotkeys on or off), or plug in your controller.
5. Open **Settings > Button & MIDI mapping** and use **MIDI learn** (select a function, click **MIDI LEARN** or press **S** on the keyboard or **X** on a gamepad, then move the control) to map your buttons, pads and knobs. On the **DDJ-FLX4** only the **BEAT FX** section works out of the box; everything else (decks, pads, jog wheels, mixer, browse) is set once with MIDI learn and then saved.
6. For stream feeds, create the loopMIDI ports (see below), then switch on **Settings > Send stream feeds (loopMIDI)**. It is off at every start, on purpose.

How to play, every control and the MIDI message table:
[`port/decks4all/CONTROLS.md`](port/decks4all/CONTROLS.md).

## Stream feeds

With **Send stream feeds (loopMIDI)** on (Windows), Redwave sends the deck
state to four [loopMIDI](https://www.tobias-erichsen.de/software/loopmidi.html)
ports. Create them in loopMIDI with these names (a name that contains them
works too):

| Port | What it carries |
|---|---|
| `RedWave BPM` | BPM and track length of the deck on air, and which deck that is |
| `RedWave Samplers` | sampler pads starting and stopping |
| `RedWave HUD` | filter, EQ, trim and play state of both decks |
| `RedWave Lights` | beat pulses and new-song pulses of the deck on air |

Port names can be changed in settings.conf (feed_port_bpm, feed_port_samplers,
feed_port_hud, feed_port_lights), for example to match ports you already use:

```
feed_port_bpm = My BPM Port
feed_port_samplers = My Sampler Port
feed_port_hud = My HUD Port
feed_port_lights = My Light Port
```

Edit them while Redwave is closed; an empty value means the default name.

The messages are compatible with the Mixxx controller scripts that send the
same messages, so the same overlays and lights work with either app. Redwave
only ever sends to these ports; it never takes them as a controller and never
sends them controller lights, whatever they are called. The full message table is in
[CONTROLS.md](port/decks4all/CONTROLS.md#send-stream-feeds-loopmidi-settings-windows).

Have other loopMIDI ports of your own? List them in `settings.conf` (in the
data folder, while Redwave is closed) so they are never picked as the
controller and never get lights:

```
midi_ignore = My Lights;Drum Pads
```

## Build from source

Redwave is written in C11 on SDL2. On Windows, in an MSYS2 **UCRT64** shell:

```sh
pacman -S mingw-w64-ucrt-x86_64-gcc make zip
make fetch-sdl-windows        # once: the official SDL2 2.32.10 MinGW files
make windows CC_WIN=gcc WINDRES=windres STRIP_WIN=strip
```

This makes `build/win/redwave.exe` and `dist/redwave-1.3.1-Windows.zip`.

Other platforms and the full details are in [`docs/BUILDING.md`](docs/BUILDING.md).
How the code fits together is in [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md).

## What's different from decks4all

- Now-playing feed, loopMIDI feeds and a 4-bank sampler for streaming
- Full DDJ-FLX4 support: jog wheels, pads, lights, hot cue preview, +-1 BPM, tempo fader pickup, Beat FX
- Library window with crates, sorting and Mixxx import, plus musical keys with key shift and key sync
- Three new dark skins, and safety touches such as Esc never quitting

The whole list, with the reason behind each change, is in
[`CHANGES-REDWAVE.md`](CHANGES-REDWAVE.md).

## Credits and license

**Redwave is built on [decks4all](https://github.com/kimschultzdev/decks4all) by Kim Schultz.**
Copyright (C) 2026 Kim Schultz. Thank you, Kim.

Third-party parts keep their own licenses (all GPL-compatible), listed in
[`THIRD_PARTY.md`](THIRD_PARTY.md):

- [SDL2](https://libsdl.org) (zlib license)
- dr_libs (dr_mp3, dr_flac, dr_wav) by David Reid (public domain / MIT-0)
- Rubber Band Library 4.0.0 by Chris Cannam, Particular Programs Ltd (GPL-2.0-or-later, used under GPL-3.0)
- stb_truetype and stb_image_write by Sean Barrett (public domain / MIT)
- Barlow Condensed font by Jeremy Tribby (SIL Open Font License 1.1)
- On Windows, the MinGW-w64 runtime and winpthreads (BSD / MIT style, notices in `LICENSE-MinGW-w64-runtime.txt`) and the GCC runtime libraries (GPL-3.0 with the GCC Runtime Library Exception), linked into the exe

Modified by Aika, 2026. Changed source files say so at the top.

Redwave is free software under the **GNU General Public License, version 3 or
later** (GPL-3.0-or-later). See [`LICENSE`](LICENSE). It comes with no warranty.

Not affiliated with or endorsed by the original author.
DDJ-FLX4 is a trademark of its owner; Redwave is not affiliated with Pioneer DJ / AlphaTheta.

Issues: use the GitHub issue tracker.
