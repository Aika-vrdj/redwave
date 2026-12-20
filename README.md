<p align="center">
  <img src="art/logo/redwave-wordmark-preview.svg" alt="Redwave" width="480">
</p>

<p align="center">
  <b>A two-deck DJ app built for live streaming.</b> 🌊<br>
  Mix on your controller, and let your whole stream ride the wave.
</p>

<p align="center">
  <img alt="License: GPL-3.0-or-later" src="https://img.shields.io/badge/license-GPL--3.0--or--later-red">
  <img alt="Platform: Windows" src="https://img.shields.io/badge/platform-Windows-lightgrey">
</p>

---

**Redwave** is a lean, fast two-deck DJ player for streamers who DJ live with a
controller. It plays your own music files, keeps the decks in sync and in key,
works hand in hand with a Pioneer-style controller, and sends what is happening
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

## New since 1.1.0 (in the code, not in a download yet)

- **Rubber Band** key lock and key shift: key changes stay steady, deep bass included
- **SYNC follows the playing deck**: loading or starting a song never changes the speed of the one on air
- **Limiter** (-1 dBFS) on the master and the headphones, last in the chain
- **TRIM** from -12 to +12 dB, with mute all the way left
- **GRID SNAP** makes the beat you snap beat 1 of the bar
- Cues stay at the very start of a song, and an early PLAY keeps the first kick
- Loops can't run off the start or end of a song
- On Windows: plays MP4, M4A, AAC, WMA, WebM, Opus and Ogg files

## What's new in 1.1.0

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
- 3-band isolator EQ, stick FX (filters, echo, roll, reverb, gate and more), five crossfader curves
- **Beat FX**: one tempo-synced effect unit (echo, reverb, roll, gate, crush, flanger, noise) on deck A, B or both, with echo and reverb tails
- TRIM per deck, vinyl brake on stop

### Controller
- Made for the **Pioneer DJ DDJ-FLX4**, and works with other MIDI controllers, gamepads and keyboard
- Jog wheels: side nudge, top platter with release coast, touch and fast search
- Performance pads, with hot cue hold-to-preview
- The **BEAT FX** section: FX SELECT, BEAT left / right, LEVEL / DEPTH, ON / OFF, RELEASE FX and the channel switch
- Button lights, level meters and loop lights sent back to the controller
- Tempo **+1 / -1 BPM** buttons and **soft takeover** on the tempo fader (no jumps after a reset)
- MIDI learn for almost everything

### Library
- Crates, with drag and drop, from the library window or straight from Explorer
- Sort by artist, title, BPM, key, time or rating
- A **separate, resizable library window**, so you can pick the next track without covering the decks; songs played this session show greyed
- **Clean song names** from `songs.tsv`, without touching your files
- **Rating stars** (0-5) from a ratings file another program writes, updated within seconds
- One-time import of your **Mixxx** crates, playlists, keys and song names

### Keys
- Key from the file's tag, or detected by Redwave itself
- Camelot, musical or Open Key notation
- **Key shift** of up to 12 semitones without changing the tempo
- **Key sync** to bring a deck into the other deck's key

### For streamers
- **Now-playing JSON and history**: `nowplaying.json` shows both decks and the one on air, and `history.jsonl` logs every track that went on air
- **loopMIDI feeds**: sends BPM, on-air deck, beat pulses, knob positions and sampler triggers over virtual MIDI ports (loopMIDI), so overlays, light shows and avatars can follow the music
- **Sampler** with 4 banks of 16 one-shot pads, fired from the controller or the library window, with its own volume
- Esc never quits, and the deck window remembers where it was, so every show starts the same

### Look
- **10 skins**, including the new dark **REDWAVE** (black and red, like the logo), **MIDNIGHT** and **GRAPHITE**

## Download

Get the latest **`redwave-<version>-Windows.zip`** from [Releases](../../releases),
unzip it and run **`redwave.exe`**. Windows 10 or 11, x64. No installer: it is a
single portable file.

Settings, mapping, crates and the analysis cache live in `%APPDATA%\decks4all`.
The decks4all name of that folder is kept for compatibility, so an existing
decks4all setup carries over.

## Quick start

1. Run `redwave.exe`.
2. Point it at your music folder (or drop a folder onto the window). New tracks are analysed in the background, a few seconds each, then cached.
3. Plug in your controller.
4. Open **Settings > Button & MIDI mapping** and use **MIDI learn** (press X, then move the control) to map your buttons, pads and knobs.
5. For stream feeds, create the loopMIDI ports (see below), then switch on **Settings > Send stream feeds (loopMIDI)**. It is off at every start, on purpose.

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

This makes `build/win/redwave.exe` and `dist/redwave-1.1.0-Windows.zip`.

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
- stb_truetype and stb_image_write by Sean Barrett (public domain / MIT)
- Barlow Condensed font by Jeremy Tribby (SIL Open Font License 1.1)

Modified by Aika, 2026. Changed source files say so at the top.

Redwave is free software under the **GNU General Public License, version 3 or
later** (GPL-3.0-or-later). See [`LICENSE`](LICENSE). It comes with no warranty.

Not affiliated with or endorsed by the original author.
DDJ-FLX4 is a trademark of its owner; Redwave is not affiliated with Pioneer DJ / AlphaTheta.

Issues: use the GitHub issue tracker.
