# Red Wave: what changed and why

Red Wave is modified by Aika (2026), based on decks4all by Kim Schultz.

[decks4all](https://github.com/kimschultzdev/decks4all) is a lean two-deck
player; Red Wave bends it towards one job: DJing live on stream with a
controller (made with the Pioneer DJ DDJ-FLX4 in mind). It keeps the same
licence (GPL-3.0-or-later). Changed source files carry a line saying so under
Kim's copyright header; new files carry their own header. Each change below
has a short *what* and a *why*, written for DJs who stream live with a
controller.

For the details, see `docs/ARCHITECTURE.md` (how it works) and
`port/decks4all/CONTROLS.md` (how to use it).

## Names and files

- **What:** on Windows the program is `redwave.exe`, packaged as
  `redwave-<version>-Windows.zip`. The data folder is still
  `%APPDATA%\decks4all` (and `~/.local/share/decks4all`,
  `~/Library/Application Support/decks4all`), kept for compatibility. The
  `OD2_*` environment variables, the source file names and the Linux, macOS
  and PortMaster packages keep their decks4all names. Window titles
  ("Red Wave" and "Red Wave - library"), the settings header, the credits
  page, the Windows file info and the Windows icon say Red Wave.
- **Why:** a clear name for the modified app, while settings, mappings,
  crates, keys and the analysis cache from decks4all carry over.

## Now-playing feed

- **What:** the app writes `nowplaying.json` (both decks and which one is on
  air, refreshed at most about once a second when something changes, and at
  least every 30 s) and `history.jsonl` (one line per track that went on
  air: audible for 15 s; breaks under 4 s keep it on air).
- **Why:** stream overlays and chat bots can show what is playing, and the
  history makes a tracklist after the show.

## Sampler: 4 banks x 16 pads

- **What:** one-shot samples from `samples/bank1` .. `bank4` in the data
  folder, sorted by name into slots 1-16. Fire them from the controller
  (SMP_1 .. SMP_16) or from the library window's SAMPLES view; a pad lights
  while it plays.
- **Why:** drops, jingles and voice samples during a show, without another
  app.

## TRIM per deck

- **What:** a TRIM / gain knob per deck over MIDI (fully left silent,
  centre 0 dB, fully right +12 dB).
- **Why:** set each track's level with the TRIM knob and keep the channel
  faders for mixing.

## MIDI jog wheels

- **What:** the jog wheel side (pitch bend / nudge), the top platter, top
  touch (a MIDI note) and fast search (relative CC) as separate mappable
  actions.
- **Why:** nudging, scratching and quick searching on a controller's wheels.

## Hot cues

- **What:** 8 hot cues per deck, saved per track in the cache, with delete
  actions for the SHIFT pads.
- **Why:** jumping to prepared points in a track mid-set, and clearing a
  wrong one without leaving the controller.

## Grid snap + undo

- **What:** "beat on the playhead" puts the beat grid on the current play
  position, and an undo takes the last snap back (A_GRID_SNAP / A_GRID_UNDO,
  B the same; for example on SHIFT + LOAD). The edited grid is saved like
  the grid editor's.
- **Why:** fixing a beat grid live, from the controller.

## Library helper window

- **What:** a second, resizable window ("Red Wave - library") with the song
  list always in view, a sample pads view, type-to-search, A / B load
  buttons, a browse knob and LOAD buttons from the controller, and F3 /
  Ctrl+F (or WINDOW_SWITCH) to move between the windows.
- **Why:** picking the next track without covering the decks, straight from
  the controller.

## Vinyl brake on stop

- **What:** PLAY while playing slows the deck down like a turntable losing
  power (default 1 s, set in Settings > Vinyl brake on stop, OFF possible).
- **Why:** a turntable-style stop that sounds like a choice, not a cut.

## Controller lights (MIDI output)

- **What:** buttons learned on a MIDI note light up on the controller (PLAY,
  CUE, SYNC, loops, hot cues, sampler pads and bank, ...). FLX4 extras:
  level meters, loop lights, the keep-alive it needs and all lights off at
  quit. Pressing a pad-mode button is answered the way the FLX4 expects, so
  its pads switch modes. Virtual ports such as loopMIDI are never opened on
  their own and never get lights.
- **Why:** seeing the deck state on the controller during a show, without
  disturbing virtual MIDI ports that carry other parts of a stream setup.

## Your own virtual ports: `midi_ignore`

- **What:** a `settings.conf` line, `midi_ignore = name1;name2;...` (up to
  16 parts of port names, any case, empty by default). Matching ports are
  treated like the built-in virtual ports: never picked as the controller
  and never sent lights.
- **Why:** stream setups often have loopMIDI ports with their own names
  (lights, drum pads, control panels); this keeps the app on the real
  controller.

## Crates

- **What:** crates are plain `.m3u8` playlists in the data folder's
  `crates` folder. Drag songs (or files and folders from Explorer) onto a
  crate, sort by any column, and import Mixxx's crates and playlists once
  with `tools/import_mixxx_crates.py` (it only reads Mixxx's database).
- **Why:** crate prep done in Mixxx comes along instead of being redone.

## Musical keys

- **What:** a track's key comes from its tag, else from the one-time Mixxx
  key import (`tools/import_mixxx_keys.py`), else from Red Wave's own key
  detection. It is shown in Camelot, musical or Open Key notation. KEY + / -
  shift a deck up to 12 semitones without changing its tempo, KEY RESET
  puts it back, and KEY SYNC moves a deck into the other deck's key (or its
  relative major / minor) with the smallest shift; its light shows when the
  decks are in key.
- **Why:** harmonic mixing on stream, with keys already prepared in Mixxx.

## RESET SYNC and beat jump +-8

- **What:** RESET SYNC turns a deck's SYNC off and puts it back on the
  track's own BPM and key in one press (a toast shows both). Beat jump +8 /
  -8 joins the existing +-16.
- **Why:** getting a deck back to "as recorded" fast, and smaller jumps for
  phrasing. A mapped tempo fader no longer jumps after a reset (see *Tempo
  fader pickup*).

## Tempo +1 / -1 BPM

- **What:** A_BPM_UP / A_BPM_DOWN (B the same) move a deck's BPM as it
  plays now by exactly 1.00, within the pitch range (`DECK A: 127.00 BPM`).
  On a deck that follows the other with SYNC, SYNC goes off first (as when
  its tempo fader moves); on the deck being followed, the follower comes
  along.
- **Why:** quick, exact tempo moves during a set.

## Tempo fader pickup

- **What:** after SYNC, TEMPO 0, RESET SYNC, +-1 BPM or any other tempo
  change that did not come from the MIDI tempo fader, the fader does nothing
  until it reaches the deck's current tempo; then it takes over again. A
  toast says where to move it.
- **Why:** no tempo jumps after a reset or a button change.

## Esc never quits

- **What:** Esc only backs out (a MIDI learn, a Settings page, Settings, the
  grid editor, BROWSE; in the library window its menu, question or search).
  With nothing open it does nothing. Quit with the window's X, or SELECT +
  START on a gamepad.
- **Why:** a stray key must never end a live set.

## Deck window remembers its place

- **What:** the deck window opens where, and as big as, it was last time
  (like the library window). If that spot is off every screen, for example
  after a monitor was unplugged, it opens centred. Fullscreen and `--size`
  work as before.
- **Why:** the same layout every show, so the stream capture stays put.

## No hint bar under the decks

- **What:** the two lines of button hints under the mixer are gone; the
  waveforms got the space. BROWSE, Settings and the grid editor keep their
  hints.
- **Why:** more room for the waveforms, which matter most on a controller.

## Shorter mapping menu

- **What:** actions most setups don't need (KEY LOCK, HPF LOCK, tempo to 0,
  EQ flat, grid-snap undo, vinyl brake, key shift reset, the crossfader
  buttons, quantize, Open BROWSE, browse up / down) are left out of Button &
  MIDI mapping. They are not deleted: mapped ones keep working and stay in
  `mapping.conf`.
- **Why:** a shorter list that is quicker to map a controller with.

## Hot cue hold-to-preview

- **What:** on a stopped deck, holding a hot cue pad plays from it and
  letting go stops back on it, like holding CUE; PLAY while holding keeps
  it playing. On a playing deck a pad still jumps, and an empty pad still
  sets the cue.
- **Why:** audition from a cue before playing it, like the CUE button.

## Stream feeds (loopMIDI)

- **What:** a setting, "Send stream feeds (loopMIDI)" (Windows; OFF at
  every start and never saved: turn it on each session, on purpose), that
  sends the deck state to four loopMIDI ports, by default `RedWave BPM`,
  `RedWave Samplers`, `RedWave HUD` and `RedWave Lights`: BPM and the deck
  on air, sampler starts and stops, knob and play positions, and beat and
  new-song pulses. The messages are compatible with the Mixxx controller
  scripts that send the same messages, so the same tools work with either
  app. New file `src/feeds.c`; the message table is in CONTROLS.md.
- **Port names:** port names can be changed in settings.conf
  (feed_port_bpm, feed_port_samplers, feed_port_hud, feed_port_lights),
  for example `feed_port_hud = My HUD Port`, so ports a stream setup
  already uses keep their names. Empty = the default; edit while the app is
  closed.
- **Why:** overlays, light shows and other stream tools can follow the
  music. It only sends when switched on, so it never fights another app
  that feeds the same ports.
- **Safety:** the four ports are opened output-only, by name, from an
  allow-list (the configured names); they are refused as inputs (even when
  `OD2_MIDI_DEV` names one), as light outputs and in the controller
  auto-pick, so nothing sent to them can come back in as a button press.

## Hot cue fixes

- Pressing SHIFT while holding a hot cue pad no longer leaves the preview
  stuck: the FLX4 sends that release as the delete pad's note, and it now
  ends the preview too.
- If the pad is deleted during its preview, letting go stops on the main
  cue (as releasing CUE does) instead of wherever the deck was.

## Three new dark skins

- **What:** Settings > Skin has three new choices:
  - **RED WAVE:** black and red like the logo, with a crimson deck A, a
    foam-white deck B and a red-to-foam waveform.
  - **MIDNIGHT:** deep ink blue.
  - **GRAPHITE:** soft neutral charcoal.
- **Why:** dark screens are easier on the eyes during long night sets and
  look calm on stream.

## How changes are made

Every feature is built, reviewed, and tested on a real controller before it
counts as done. New features get an entry on this page.
