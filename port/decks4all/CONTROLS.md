# Redwave — 1.3.1 (a modified decks4all)

Two decks on one 720x720 screen, XDJ-style. Runs on PortMaster handhelds
and on Windows, macOS and Linux computers (see *On a computer*).

By Kim Schultz · @kimschultz.jpg · kimschultz.com.br
Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md). On Windows the
program is `redwave.exe`; the data folder keeps the name decks4all for
compatibility, so settings carry over.

## Screens
Made for 720x720 (R36 Ultra, RGB30 and alike) -- there it looks exactly as
designed. Other screens get the same layout fitted to them: every row
stretches to the screen's width and the waveforms take the spare height.
Short screens (640x480, 854x480...) are drawn at 600 lines and scaled down a
little; big ones (1080p and up) at 720 lines and scaled up. The size used is
in `log.txt` (`screen:` line).

## Getting started
Opens on BROWSE, in the folder you browsed last (at first: the music
folder). D-pad picks a track, **Y** loads it to deck A, **B** to deck B.
**START** closes / reopens the browser. A song that was on air for 15 s
this session shows greyed; a rated song shows its stars left of the BPM
(see *Song ratings*).

**Folders:** the browser shows the folder you are in: **UP A FOLDER** first,
then its folders, then its tracks. **D-pad RIGHT** (or Y / B on a folder)
opens a folder, **D-pad LEFT** goes up one. You can go anywhere on the
storage: another SD card, a USB stick, other folders (on Windows, up to
the list of drives).

**Analysis:** new tracks in the folder you are in are analysed (BPM, beat
grid) in the background once — ~10 s each — then cached. Tempos
from 60 to 260 BPM are found (house and techno through hardstyle, hardcore
and frenchcore). If you know the tempos you play, set **Settings > BPM range**
(e.g. 90 - 180 or 130 - 260): every track then lands inside that range. When
you change it, the folder you are browsing is re-analysed as soon as you leave
Settings, and other folders follow when you open them. A single track at the
wrong octave is fixed in the grid editor with SELECT + L2 / R2 (÷2 / ×2).

## Pad
| | Deck A | Deck B |
|---|---|---|
| CUE | **Y** | **B** |
| PLAY / PAUSE | **X** | **A** |
| JOG (stick left/right) | left stick | right stick |
| STICK FX (up / down, springs back) | left stick | right stick |
| SYNC | L1 | R1 |
| LOOP on/off | L2 | R2 |
| BEAT JUMP +16 | L3 (click) | R3 |

Jog: while playing it bends the pitch to nudge; while paused it scrubs, and
pushed fully it fast-searches through the track.

Stick FX: pushing a stick up plays that deck's UP effect, down its DOWN
effect; the push depth is the amount. Defaults: up = HIGH-PASS, down =
LOW-PASS, and both filters go all the way to silence at full push. The stick's
real reach is learned, so a full push is always full effect.

Waveforms are drawn at each deck's tempo: with two synced decks the beat
lines match across the whole screen, not only under the playhead.

D-pad: ◀ ▶ crossfader (hold to slide) · ▲ ▼ waveform zoom.

Redwave has no hint bar under the decks (decks4all showed the current
mapping in two lines there): the waveforms use that space. BROWSE, Settings,
the mapping page and the grid editor still show their button hints at the
bottom. On a computer those show keyboard keys after you press a key, and
gamepad buttons after you press a button. The deck screen's keyboard keys are
on the F1 map (see Keyboard below).

## Hold SELECT
| | Deck A | Deck B |
|---|---|---|
| KEY LOCK | Y | B |
| HPF LOCK (600 Hz, on/off) | X | A |
| TEMPO (stick left/right) | left stick | right stick |
| VOLUME (stick up/down) | left stick | right stick |
| LOOP x2 / ÷2 | L1 / L2 | R1 / R2 |
| TEMPO to 0 | L3 | R3 |

SELECT + D-pad: ◀ ▶ crossfader hard A / B · ▼ centre · ▲ quantize.
**SELECT + START quits.**

## Stick + SELECT tricks
Push a deck's stick first, then press SELECT:

- **FX lock** -- stick up or down (an FX playing) + SELECT: that FX stays at
  that amount after you let go of the stick (the deck shows **UP LOCK** or
  **DN LOCK**). The two directions are independent: with the down FX locked
  the stick still plays the up FX, and the other way round -- you can lock
  both. To unlock one, push the stick that way again and press SELECT.
- **Backspin** -- stick at least 75 % left or right + SELECT: the deck spins
  backwards like a flicked record, slows down and stops (about 1.4 s); press
  PLAY to start it again.

After a trick that stick does nothing until it is back in the centre, so the
SELECT layer's tempo / volume don't move by accident.

## Settings (from BROWSE, press R2)
A scrolling list: skin (CLASSIC / NEON / DAYLIGHT / CANDY / RETRO / BOOTH / SAKURA / REDWAVE / MIDNIGHT / GRAPHITE), frame rate (60 / 30),
HPF lock frequency (300–1500 Hz, default 600), master headroom (0 / -3 / -6 /
-9 dB), key lock on new decks, pitch range (±6 / ±10 / ±16 / WIDE ±100 %),
quantize, DSP/FPS readout, default waveform zoom, crossfader curve,
**Play button quantization** (OFF / ON (lines up with the playing deck), see
below), **Key engine** (RUBBER BAND / CLASSIC: what key lock and key shift run on; CLASSIC is
the older, lighter one, and you can switch while playing),
**BPM range** (AUTO, or one octave from
60 - 120 up to 130 - 260 BPM: track analysis puts every BPM inside it),
**Vinyl brake on stop** (OFF / 250 / 500 / 1000 / 2000 ms, see CDJ behaviour),
**Controller lights** (ON / OFF: the MIDI controller's button lights, see below),
**Keyboard hotkeys** (ON / OFF, default ON: the deck window's keyboard layout,
see Keyboard below; OFF when you type in chat during a show),
**Mouse control on the decks** (ON / OFF, default ON, computers only: the deck
buttons and the mouse mixer, see *On a computer*; OFF draws no deck buttons,
gives the waveforms their full height and leaves only the Library and
Settings icons to the mouse; saved as `mouse_decks`),
**Send stream feeds (loopMIDI)** (OFF at every start, see below),
**Sampler volume** (OFF, 5 - 150 % in 5 % steps, default 100 %: the level of
the sampler pads, changes live; saved as `smp_volume`; a mapped SMP_GAIN knob
sets the same value, up to 200 %),
**Limiter** (ON by default / OFF (soft clip), see below; saved as
`limiter`),
**Key notation** (CAMELOT "8A" (default) / MUSICAL "Am" / OPEN KEY "1m": how
keys are shown on the deck screen, in BROWSE and in the library window; the
KEY column always sorts around the Camelot wheel),
three submenus: **Effects** (see below), **Button & MIDI mapping** and
**Audio routing & headphone cue**, and **Credits** (author and libraries). D-pad
up/down chooses, left/right changes (live), B or R2 goes back and saves to
`data/settings.conf`.

### Limiter (Settings > Limiter)
The last step before the output, on the master and on the headphones. It turns the master down just before a peak
would pass -1 dBFS, so turning the trims up too far makes the music denser, not
distorted. On the deck screen, **LIMIT** under the BEAT FX line is dim while it
has nothing to do and lights up with the reduction in dB (yellow, red from
6 dB). If it stays red, turn the trims down: the mix keeps more punch. The
sound is 1.8 ms later with the limiter on, in the headphones too. OFF is the
old soft clip, which distorts loud peaks. The channel meters show each deck
before the master, so they can be red while the output is fine. The headphone
cue has its own limiter, so a cued deck with a high trim stays clean there too;
LIMIT shows the master only.

### Effects (Settings > Effects)
- **Deck A stick UP / DOWN, Deck B stick UP / DOWN** -- the two effects of each
  deck's stick (list below). On a computer these rows are called **Deck A filter
  knob RIGHT / LEFT, Deck B filter knob RIGHT / LEFT**: a MIDI filter knob (A_FX /
  B_FX) turned right plays the UP effect, left the DOWN effect, centre = off.
  Default HIGH-PASS up / right, LOW-PASS down / left. Saved as `fx_au`, `fx_ad`,
  `fx_bu`, `fx_bd`, as before.
- **Beat FX start effect** (ECHO, REVERB, ROLL, GATE, CRUSH, FLANGER, NOISE; default
  ECHO) and **Beat FX start beat** (1/4, 1/2, 3/4, 1, 2, 4 beats; default 1/2): what
  the Beat FX unit is set to when the app starts. Changing one here sets the unit
  right away too. Saved as `bfx_effect`, `bfx_beat`.
- **Echo/reverb tails** (default ON): after Beat FX OFF, echo and reverb stop taking
  new sound but ring out. OFF: they stop at once, like the other effects. Saved as
  `bfx_tails`.

### Beat FX (one effect unit, made for the DDJ-FLX4's BEAT FX section)
One effect for deck A, deck B or both, each deck with its own BPM and beat grid.
It sits after the channel fader and crossfader, so an echo keeps ringing when you
pull the fader down (echo out); the headphone cue hears the deck without it.
- **FX SELECT** next effect, **SHIFT + FX SELECT** previous one (ECHO, REVERB, ROLL,
  GATE, CRUSH, FLANGER, NOISE; wraps around). A toast shows it.
- **BEAT LEFT / RIGHT** the beat: 1/4, 1/2, 3/4, 1, 2, 4 (wraps around). ECHO repeats
  at that beat, ROLL loops that many beats, GATE chops at it, FLANGER sweeps over 8 x
  that, REVERB gets longer with it; CRUSH and NOISE ignore it. NOISE follows the deck's
  channel fader and crossfader, and an empty deck gets none. SHIFT + BEAT LEFT /
  RIGHT (AUTO / TAP on the FLX4) do nothing.
- **LEVEL / DEPTH** wet / dry: 0 = only the dry deck, full = the whole effect
  (smoothed, no zipper noise).
- **ON / OFF**: the effect fades in / out over 12 ms (no click). With *Echo/reverb
  tails* ON, echo and reverb ring out after OFF until they are silent.
  **SHIFT + ON / OFF = RELEASE FX**: off at once, no tail. The ON / OFF light is lit
  while the effect is on (the *Controller lights* setting applies).
- **Channel switch 1 / 2 / 1&2** picks the deck(s). The FLX4 sends it as two
  flags (deck 1 on note 0x10 of MIDI channel 5, deck 2 on note 0x11 of channel 6;
  on / off), and only when the switch moves: Redwave starts at **A+B** and follows the
  switch from its first move. (Redwave asks the FLX4 for its control positions at
  connect, as the Mixxx script does; if the FLX4 answers with the switch, that is
  used at once.) A controller that sends the 1&2 position as a note of its own
  (MIDI channel 7, note 0x14, as on the DDJ-400) works too; ON / OFF and RELEASE FX
  for such a channel can be learned (`BFX_ON_3`, `BFX_RELEASE_3`, hidden, set them in
  `mapping.conf`). `log.txt` lists the raw Beat FX section messages
  (`bfx midi: 94 10 7f`, at most 40 a minute), to see what a controller really sends.
  One toast shows where the switch ended up.
- The deck screen shows one line under the crossfader: a light (filled = on,
  outlined = a tail still ringing), the effect, the beat and the deck(s).

DDJ-FLX4 notes (part of the default mapping; a `mapping.conf` from before Beat FX
gets them when it is loaded, wherever that note is still free, see `beatfx_defaults`
below): `midi note 5 16 BFX_CH1`, `midi note 6 17 BFX_CH2`, `midi note 5 99 BFX_NEXT`,
`midi note 5 100 BFX_PREV`, `midi note 5 74 BFX_BEAT_DOWN`, `midi note 5 75 BFX_BEAT_UP`,
`midi cc 5 2 BFX_LEVEL`, `midi note 5 71 BFX_ON`, `midi note 5 67 BFX_RELEASE`, and
`midi note 6 71 BFX_ON_2` / `midi note 6 67 BFX_RELEASE_2` (the FLX4 sends ON / OFF on
channel 6 while its switch is on 2), and, in case the switch uses a third channel,
`midi note 7 20 BFX_CH3` (these extra notes are hidden in the menu; channel 7 has
no ON / OFF default, since on the FLX4 its 71 is LOAD B). Other
controllers: learn the Beat FX actions in Settings > Button & MIDI mapping (the
last rows, with a yellow tab); BFX_DECK_A / BFX_DECK_B / BFX_DECK_BOTH pick the
deck(s) from any button.

### Stick FX (all light on the CPU)
- **LOW-PASS / HIGH-PASS** 24 dB/oct sweep; the last part of the push fades to silence.
- **ECHO** ping-pong repeats at 1/2, 1/4, 1/8 or 1/16 of a beat (deeper push =
  shorter), locked to that deck's BPM; repeats ring out after you let go, keeping
  the division you chose.
- **REVERB** small room-to-hall wash; also rings out after you let go.
- **ROLL** loops a beat slice from the next grid line (1/2, 1/4, 1/8, 1/16 beat
  as you push deeper); the track keeps running underneath and comes back in time.
- **GATE** tempo-synced chop, same divisions as ROLL, deeper push = harder chop.
- **CRUSH** bit depth and sample-rate reduction.
- **FLANGER** slow sweep over 8 beats.
- **NOISE** a white-noise riser laid over the track.
- **OFF** that direction does nothing.

### Crossfader curves
- **SMOOTH** equal power: constant loudness all the way across (default).
- **BLEND** straight linear fade, a gentle dip in the middle.
- **FULL** dipless: both decks stay at full until the centre, for long blends.
- **SLOPE** both full over the outer thirds, the whole change in the middle third.
- **CUT** scratch: the other deck opens in the last 4 % of travel.

Every curve is rounded at its corners and the fader is smoothed (~12 ms) and
ramped per sample, so even an instant D-pad slam never clicks. The tempo
stick moves through the same share of the fader at every pitch range, so
±6 % is finer, like a CDJ.

## Button & MIDI mapping (Settings > Button & MIDI mapping)
Every deck-screen function is listed with its pad button and MIDI control.
The default is exactly the layout above. The list goes deck A, then deck B,
each in the same order: CUE, PLAY, headphone cue; SYNC, RESET SYNC, tempo
+1 / -1 BPM, tempo fader; beat jump -16, -8, +8, +16; loop on / off, ÷2, x2;
hot cues 1-8, then delete 1-8; key -1, +1, KEY SYNC; volume, trim, EQ HI / MID
/ LOW, EQ kills, FX knob; jog wheel, beat grid. Then the sampler, browsing and
the library, Beat FX, and the rest (crossfader, headphone mix and level, zoom,
window switch).

| | |
|--|--|
| UP / DOWN, L1 / R1 | choose / page |
| **A** | assign a pad button: press the button you want (hold SELECT while pressing it for the SELECT layer) |
| **X** | MIDI learn: press a key / pad or move a fader / knob on your controller |
| **Y** | clear that function |
| first row, A twice | **restore the default mapping** |
| B | back (saved to `data/mapping.conf`) |

On a computer with no gamepad connected, the second column is **KEYBOARD**
instead of PAD BUTTON: the deck screen's key for each function, named as
your keyboard layout prints it (as the F1 map does), or `--`. The plain
arrows and Enter show what their pad buttons do there, so they follow the
mapping (by default LEFT / RIGHT crossfader, UP / DOWN zoom, Enter BROWSE;
some of these functions are hidden rows, see below). The column is for
reading only: the keyboard keys are fixed. With Keyboard hotkeys OFF the
keys are dimmed, because then no key works on the deck screen. The keys on
this page: UP / DOWN choose, Q / O page, **S** MIDI learn, **A** twice
clears the MIDI control (A is also deck A's CUE key, so the first press only
asks; another key, another row, a click, leaving the page or 3 s cancels;
only the MIDI part goes: the pad button stays in `mapping.conf`, unseen),
K, Enter or Esc back; L on a function row only says the keys are
fixed, and L twice on the first row restores the default mapping. Plug a
gamepad in and PAD BUTTON comes back at once, with its button learning; a
wait for a pad button ends if the gamepad is unplugged. A MIDI controller
is not a gamepad. **Restore the default mapping** always resets the pad
buttons (both layers, the layout above) and clears every MIDI control
except the Beat FX defaults; without a gamepad that also puts the plain
arrows and Enter back to crossfader, zoom and BROWSE.

Extra functions with no button by default: beat jump -16, headphone cue per
deck, EQ HI / MID / LOW kill and EQ reset per deck, A_BRAKE / B_BRAKE
(vinyl brake: stop slowly, even with the brake setting OFF), the key
controls A_KEY_UP / A_KEY_DOWN / A_KEY_RESET / A_KEY_SYNC and the same for B
(see *Musical keys*), beat jump +8 / -8 per deck (A_JUMP_FWD_8 /
A_JUMP_BACK_8, B_...), RESET SYNC per deck (A_SYNC_RESET / B_SYNC_RESET: one
press turns that deck's SYNC off and puts it back on the track's own BPM and
key, tempo 0 and key shift 0; toast `DECK A: RESET -- 128.00 BPM, 8A`;
if the other deck is playing too and synced to this one, it is unsynced first
and keeps its current tempo, a stopped one just follows; a mapped MIDI tempo fader does not jump afterwards, see
*Tempo fader pickup*), tempo +1 / -1 BPM per deck (A_BPM_UP / A_BPM_DOWN,
B_...: the deck's BPM as it plays now moves by exactly 1.00, within the pitch
range; toast `DECK A: 127.00 BPM`; on a deck that follows the other with SYNC,
SYNC goes off first, as when you move its tempo fader, and the step starts
from the BPM it was following; on the deck the other one follows, the
follower moves along; no BPM yet: toast, nothing changes; on a stopped deck
that follows the playing one, tempo 0 and +-1 BPM do nothing and RESET SYNC
resets only the key, so SYNC stays on) and
WINDOW_SWITCH (keyboard focus to the other window, like F3). MIDI-only: crossfader,
channel volumes, 3-band EQ knobs, stick-FX amount (centre = off), tempo
faders, headphone mix and level, and TRIM per deck (A_TRIM / B_TRIM: 0 dB at 12
o'clock, 12 dB either way, fully left is mute). Pads and keys send notes, knobs and
faders send CCs; a CC can also work as a button (pressed above half).
**GRID SNAP (A_GRID_SNAP / B_GRID_SNAP).** Press it on beat 1 of a bar: the
nearest beat moves to the playhead and becomes beat 1, with the red line; the
BPM stays. The toast says `DECK A: BEAT 1 HERE`. A_GRID_UNDO / B_GRID_UNDO
takes the last snap back, bars included. The GATE and ROLL effects at 3/4, 2 or 4 beats
follow the new beat 1.
**TAP BPM (A_TAP_BPM / B_TAP_BPM; keys G and the key right of L -- `;` on a
US keyboard, `Ñ` on a Spanish one; a click on the deck's BPM number).** For a track whose BPM came out wrong: while the deck plays, tap 8
beats on the kick. The header shows `TAP n` and the BPM so far; a pause of
2 s starts over, and one missed or doubled tap is let through. After the 8th
tap Redwave looks for the exact tempo in the track itself, within 3 % of the
taps (a fraction of a second, in the background), and puts the beats on the
kicks near the taps, keeping beat 1 where it was as far as it can. The toast
says `DECK A: 150.00 BPM (tapped 149.2, exact from the audio)`, or `... as
tapped -- no clear beat in the audio` when the track gives no clear answer
(then the tapped value, rounded to a whole BPM, is used). The tempo is a
whole number unless the song clearly has a fractional one. The beats go on
the kicks found in the audio: your taps only pick which beat, so taps up to
about 0.15 beat late or early (60 ms at 150 BPM) give the same grid as taps
on the beat. `no clear kick: beats near the taps` means there was no clear
attack to put them on. `check the beat` means look before you trust it:
your taps were more than 0.2 beat off the kick (80 ms at 150 BPM; the
toast says by how much), more than 0.15 beat off with another attack nearly
as strong on their other side, between two attacks, or a clearly stronger
attack lies just beside the beat; use GRID SNAP on a kick if it is the wrong
one. Taps a quarter of a beat or more off can land on the off-beat. If the track's own BPM is a much clearer
beat than anything near your taps, nothing changes and nothing is saved:
`TAPS NOT NEAR 126.00 -- nothing changed, tap again to force`; tap the same
tempo again (within 1 %) on the same song within about 30 s, without
reloading it, and it is applied as tapped (a load, GRID SNAP or GRID UNDO in
between starts over). A forced value gets new beats and a new beat 1 too, the
same way as any tap set. Tap at half or double
speed and you get half or double. Not while a loop is on (turn it off
first). It is saved like a grid you set in the editor, and GRID UNDO takes
it back (BPM and grid) to before the first tap set, also after two sets in a
row; on a track that had no grid it removes the saved grid. Taps go by what
you hear, so a moved tempo fader is allowed for. A deck you hear never
changes speed: if the other deck plays and follows this one with SYNC, it
lets go of SYNC first and keeps its speed; a stopped deck with SYNC on
follows the new BPM. Tapping the deck that follows: heard in the main mix
(channel fader up, crossfader not away from it), it lets go of SYNC and
keeps its speed (the toast says to press SYNC to line up again); not heard
(fader down or barely open, under 10 %; crossfader away; headphones only),
it follows with the right BPM at once. If its tempo is then past the tempo
fader's range, the fader's end stop on that side picks it up and the tempo
glides to the fader at 1 % a second. GRID SNAP afterwards still sets beat 1. In the grid editor:
SELECT + L1, or T (keyboard hotkeys on); the editor's revert takes it back.
**Hot cues (MIDI or pad actions A_HOTCUE_1..8, B_...).** On an empty pad,
a press sets the hot cue there. On a set pad: while the deck plays, a press
jumps there and it plays on. While the deck is stopped, the deck plays from
the hot cue only as long as you hold the pad; let go and it stops back on
the hot cue (hold-to-preview, the same as holding CUE). Press PLAY while
holding the pad and it keeps playing after you let go, as on a CDJ. The
delete actions (A_HOTCUE_DEL_1..8, on SHIFT + pad on the FLX4) are
unchanged; pressing SHIFT while you hold a pad still ends the preview when
you let go. If the pad is deleted during its preview, letting go stops on
the main cue. During a pad's preview the CUE light stays dark and PLAY is lit.
SHIFT pressed while you hold CUE or the top of the jog wheel is fine too: letting
go ends the hold.

**Hidden in the mapping menu.** To keep the list short, actions most setups
don't need are not listed in Settings > Button & MIDI mapping: KEY LOCK,
HPF LOCK, tempo to 0, EQ reset (flat), beat grid undo the last snap, vinyl
brake and key shift back to 0 (each for A and B), crossfader towards A / B
(hold), crossfader hard A / hard B / centre, quantize on / off, Open BROWSE,
and Browse selection up / down, and the Beat FX second notes (BFX_ON_2,
BFX_RELEASE_2, BFX_CH3, BFX_ON_3, BFX_RELEASE_3). They still work: on the default pad buttons,
and from any line in `mapping.conf` (which keeps them when the app saves it).

**Beat FX defaults in an older `mapping.conf`.** The default mapping has the
DDJ-FLX4's Beat FX notes (see *Beat FX*). A `mapping.conf` without the line
`beatfx_defaults 1` (saved before Beat FX existed) gets them when it is
loaded, each one only if no other action uses that note or CC (`log.txt` says
which were added and which were left out); nothing is written then. Some go
together or not at all: the two channel switch notes; ON / OFF and RELEASE FX
with their second notes. Every save
of the mapping writes `beatfx_defaults 1`, so a Beat FX binding you clear stays
cleared.

**Tempo fader pickup.** A MIDI tempo fader sets the tempo to where it is.
When something else has moved that deck's tempo since (SYNC, TEMPO 0, RESET
SYNC, +-1 BPM, keyboard or pad tempo, a new pitch range), the fader does
nothing until it reaches the tempo shown: move it to that point or through
it, and from there it works as before (on a synced deck that turns SYNC off,
as a fader move always did). A toast says where to move it, once each time.
At start the app cannot know where the fader is: on a stopped deck the first
move simply takes over, on a playing deck pickup applies. On a stopped deck
that follows the playing one with SYNC, the fader, like every other tempo
control, does nothing and SYNC stays on. Loading a track
keeps the tempo, so the fader stays picked up. Keyboard and gamepad tempo
controls move the tempo from where it is, so they need no pickup.

Fixed so you can never lock yourself out: SELECT is the layer key, SELECT +
START quits, and BROWSE always keeps a pad button. Deleting `mapping.conf`
also brings the default back. USB MIDI controllers on the OTG port are found
on their own (and when plugged in later).

## 3-band EQ (for DJ controllers)
Each deck has a HI / MID / LOW isolator EQ, like a club mixer channel. On the
deck screen each side of the mixer shows, from the screen edge inwards:
**VOL** (channel fader), the level meter, then **HI MID LOW** (same order on
both sides).

- The white line is 0 dB. A bar going up is a boost (up to +6 dB), going down
  is a cut. A killed band shows an empty bar with a red cap and red label.
- Bands split at 250 Hz and 2.5 kHz. A full cut or kill takes the band out
  completely (about -30 to -40 dB), and the three bands add back up flat.
- MIDI knob: fully left = kill, centre = 0 dB (snaps to centre), fully right
  = +6 dB. Changes glide over a few ms, so fast twists and kill taps don't click.
- **Not on the gamepad by default** -- the playing buttons stay as they are.
  Map them in Settings > Button & MIDI mapping: per deck *EQ HI / MID / LOW
  kill* and *EQ reset (flat)* (buttons or MIDI pads), and *EQ HI / MID / LOW
  (MIDI knob)*.
- While all three bands sit at 0 dB the EQ is switched out and costs no CPU;
  the sound is exactly the same as without it.

## Audio routing & headphone cue (Settings > Audio routing & headphone cue)
- **Output mode**
  - **STEREO MASTER** -- one output, as before.
  - **SPLIT CUE** -- one jack + a stereo-to-two-mono splitter: left = master
    (speakers), right = headphones.
  - **4-CHANNEL INTERFACE** -- a USB DJ interface on the OTG port: outputs
    1-2 master, 3-4 headphones.
  - **TWO DEVICES** -- master on one output, headphones on another (e.g. the
    jack and a USB DAC).
- **Master output / Headphone cue output** -- system default, or any output
  the system sees: built-in, USB DAC or DJ interface on the OTG port, ...
  Changes apply at once. If the chosen device is unplugged, sound falls back
  to what is there; plug it back and it is picked up again.
- **Deck A / Deck B headphone cue** -- which decks you hear in the headphones
  (after the stick FX, before the channel fader and Beat FX). Also mappable to buttons.
- **Headphone cue / master mix** -- what you hear while a deck cue is on
  (cue only ... master only), **Headphone level**, **Master channel**
  (stereo / mono).
- **Master in headphones when no cue** (default **ON**, for the three
  two-output modes) -- with no deck cue pressed the headphones play the
  master; press either deck's cue and they switch to cue listening (one or
  both decks); release both and the master comes back. The switch glides over
  20 ms, so it never clicks. **OFF**: the headphones stay silent until you cue.

A deck in the headphones shows **HP CUE**. The bottom of the page shows the
device that is actually in use and what the headphones are hearing right now
(and `log.txt` has it too).

## Grid editor (from BROWSE, press L2)
Fixes the beat grid of **one track** (the selected one) — the automatic
analysis is good, but like on any DJ software some tracks come out with the
beat missed or the bar count off. The track plays on its own with a click on
every grid beat (high click = bar start).

| | |
|--|--|
| START | play / pause |
| Left stick / right stick | scrub (fast / fine) |
| L1 / R1 | back / forward 1 bar · L2 / R2: 16 bars |
| **Y** | **beat on the playhead**: the nearest grid line moves exactly onto the playhead (BPM and bar count stay) |
| **A** | **beat 1 here**: the grid line nearest the playhead becomes the start of a bar |
| D-pad LEFT / RIGHT | move the whole grid 1 ms earlier / later (hold: faster) |
| D-pad UP / DOWN | BPM +/- 0.01. Hold: fine-tunes in 0.01 steps (~0.25 BPM a second) for 3 s, then runs through whole BPM numbers (~10 a second, landing on round values). The beat marked PIVOT stays put |
| X | metronome on / off |
| B | back to the browser |
| SELECT + Y | snap the grid onto the kicks (finds them over 32 beats; says so if it can't) |
| SELECT + A | round the BPM (127.98 -> 128) |
| SELECT + L2 / R2 | BPM ÷2 / ×2 |
| SELECT + UP / DOWN | zoom |
| SELECT + B | undo every change since you opened the track |
| SELECT + X | back to the automatic grid |

Typical fix: zoom in, put the playhead on a kick, **Y**; put it on a bar
start, **A**; then check the three DRIFT CHECK windows (early, middle and late
in the track) and nudge **UP / DOWN** until the lines sit on the kicks in all
three. Edits are saved by themselves for that track only (a small `.grid`
file beside the analysis cache), work at once on a deck holding the track,
and survive re-analysis. Edited tracks show **GRID** in the browser.

### Play button quantization
- **OFF** (default): PLAY starts the deck exactly where it is; SYNC then
  pulls it into phase.
- **ON (lines up with the playing deck)**: PLAY still starts at once, but
  the deck is moved by the smallest amount (at most half a beat) so its beats
  land on the other deck's beats, whenever you press it. With SYNC it stays
  locked; without SYNC it lines up at the start and then runs at its own
  tempo (half / double tempo lines up on the faster deck's beats). When that
  place would be before the start of the song, the deck waits in silence (at most
  half a beat) and then plays from 0:00; PLAY pressed again stops it. Nothing
  moves when the other deck is stopped, braking, spinning or scratched, when
  either deck has no beat grid, when the tempos are more than 8 % apart, when
  both decks start together, or when PLAY ends a CUE / hot cue preview or a
  platter spin.

## CDJ behaviour
- PLAY while playing: with **Vinyl brake on stop** set (default 1000 ms) the
  deck slows down like a turntable losing power, pitch dropping, and
  pauses where it ends up. PLAY again during the brake resumes at once;
  touching the jog wheel takes over from the brake; CUE, loading or OFF
  stop at once as before. Now-playing counts the deck as playing until it
  has really stopped.
- CUE while playing: back to the cue point and stop.
- CUE while stopped somewhere new: sets the cue there (with QUANTIZE on, snapped
  to the nearest beat; if that beat would be before the start of the file, the
  cue stays where the playhead is). Setting a hot cue works the same way.
- Hold CUE: plays from the cue until you let go. Press PLAY while holding to keep going.
- SYNC matches tempo and locks the beat phase; moving that deck's tempo while it plays turns it off.
  With only one deck playing, SYNC on either deck switches it for the stopped one.
- MIDI jog wheel (top platter): flick it and let go at 4x play speed or more
  and the record keeps spinning, easing back to play speed (on a paused deck
  it spins down and stays paused; PLAY during that spin plays on from
  there). Touch it, PLAY, CUE, a hot cue, a jump or BRAKE ends the spin. The
  wheel's own free spinning after you let go is ignored, so it never jumps
  the track.
- A deck that is playing will not accept a new track (pause it first).
- HPF LOCK is a fixed high-pass latched on top of the stick FX; it fades
  in and out over 15 ms, so you can punch it on the beat without clicks.

## Song names (`songs.tsv`)
Artist and title come from `songs.tsv` in the data folder when it lists the
track (one line per song: path, artist, title, separated by tabs; an empty
field keeps the usual name), else from a crate's `#EXTINF` line, else from the
file's tags, else from the file name. Used everywhere a name shows: BROWSE,
the library window (search and sort too), the deck, `nowplaying.json` and
`history.jsonl`. `tools/import_mixxx_songs.py --out <data folder>/songs.tsv`
makes the file once from the names in Mixxx's library (it opens Mixxx's
database read-only; `--dry-run` writes nothing, `--compare N` shows N files'
tags next to Mixxx's names, `--overwrite` replaces an existing file). Restart
Redwave to load it. The music files are never changed; the app only reads
the file.

## Song ratings
Stars next to each rated song: in BROWSE left of the BPM (from 600 px wide),
and as a RATING column in the library window (sortable).

### Your own stars
- In the library window, click a star in the RATING column: 1 to 5 stars.
  Click the same star again to clear it. The click only rates: it doesn't
  select, load or drag the song.
- Faint empty stars show on the selected song and under the mouse; the stars
  under the mouse show what a click would give.
- **Right-click > Rate** rates the song, or all the marked songs (Ctrl / Shift
  -click), with 5 to 1 stars or **Clear rating**.
- Saved in `my_ratings.json` in the data folder a moment after the last click
  (clicks in a row are one save), and each change is added to
  `ratings_history.jsonl` once that save worked (with the date, for recaps;
  see `docs/RECAPS.md`). Songs match by artist and title, as below. A clear is
  kept in the file as 0 stars with its date.
- Two Redwaves on one data folder (TEST and SHOW): before saving, Redwave
  reads the file again if the other one changed it, and keeps the newer change
  of each song (clears too).
- If `my_ratings.json` is damaged, it is kept as
  `my_ratings.json.<date-time>.bad` and your stars start over. If a save fails
  (a read-only file, a full disk), the old file stays as it was and your stars
  are kept until the next change or quit tries again; **ratings that never
  got saved are lost at quit** (the log says so).
- `ratings_file` can't be `my_ratings.json` (Redwave refuses it and shows no
  chat ratings).

### A ratings file (`ratings_file`)
Another program writes these ratings, for example a stream bot where viewers
rate the song on air; Redwave only reads them, and never writes to that file.
While a ratings file is set, the RATING column shows its stars and votes
(clicking them does nothing new), and your own stars are given with
**Right-click > Rate**, which also shows yours ("yours"); the message then says
"Your rating: 4 stars". Set the file in
`settings.conf` (there is no Settings row; empty = off, the default):

    ratings_file = C:/path/to/ratings.json

The file is UTF-8 JSON, one object with one object per song:

    {
      "Artist - Title": { "artist": "Artist", "title": "Title",
                          "avg": 4.67, "votes": 3, "certified": true }
    }

- `avg` 0-5, shown rounded to the nearest half star; `votes` the number of
  votes (0 = no stars); `certified` (optional) draws a thin gold line under
  the stars. Other fields are ignored.
- A song matches a track by `artist` and `title` (any case; accents like é
  count as e), else by its key against "artist - title" of the track (a track
  without an artist: its title). Use the names the deck shows (`songs.tsv`
  first), as `nowplaying.json` has them.
- Checked every 5 seconds: a new vote shows within seconds. Write the file
  whole and replace it (write a temporary file, then rename it over the old
  one); Redwave never locks it. A file that is not valid JSON (or over
  4 MB) is skipped and the last good ratings stay; a missing file shows no
  stars.

## Musical keys
- **Where the key comes from:** the track's own key tag (TKEY, any notation:
  "Am", "A minor", "8A", "1m"); if it has none (or it is not a key), the key
  Mixxx found (`keys_imported.tsv` in the data folder, made once by
  `tools/import_mixxx_keys.py` from Mixxx's library, read-only); otherwise
  decks4all works it out itself while it analyses the track (BPM and key from
  the same pass). Tracks analysed by an older version get their key in the
  background the next time their folder or crate is open, or when loaded.
- **Shown** in the deck header (as it sounds now, see below), in BROWSE and
  in the library window's KEY column, in the notation from Settings.
- **KEY + / KEY -** (A_KEY_UP / A_KEY_DOWN, B_...): moves the deck's key one
  semitone up / down, up to 12 either way, without changing its tempo. The
  header shows the new key with a small "+1" next to it. With KEY LOCK on,
  only the key shift changes the pitch. With KEY LOCK off the pitch still
  follows the tempo fader like vinyl and the shift is added on top (as in
  Mixxx); the header's key then includes what the tempo does to the pitch.
- **KEY RESET** puts the shift back to 0. Loading a track also starts at 0.
- **KEY SYNC** shifts this deck by at most 2 semitones, so the sound never
  bends far. First choice: the other deck's key or its relative major /
  minor (same Camelot number), the smallest shift, the same key before the
  relative. If neither is within 2 semitones: the smallest shift that lands
  one Camelot number away (8A next to 7A or 9A), the same letter before the
  other letter. With both keys known one of these always fits. The toast
  names the result, e.g. `DECK B  KEY SYNC -1  next to (deck A's 8A)`. If a
  deck has no key, the toast says so and nothing changes. On a controller its
  light is on whenever the two decks are within one Camelot number (same key,
  relative, or a neighbour), shifted or not.
- Changing the key fades over about 12 ms, so it never clicks.

## On a computer (Windows, macOS, Linux)
- **Window:** it opens as a 720x720 window. Resize it as you like, and
  press **F11** for fullscreen. `--size 1280x720` picks the layout shape.
  The deck window opens where and as big as it was when you last moved or
  resized it (not fullscreen or maximized; saved in `settings.conf`), so
  every show starts with the same layout. If that place is no longer on a
  screen (a monitor was unplugged), it opens centred. `--size` and
  fullscreen start as before.
- **Mouse, setting up:** under the crossfader, the **library** icon shows /
  hides the library window (as F2) and the **gear** opens Settings. In
  Settings and its pages, click a row to select it, then click its **<** or
  **>** to change it (a first click only ever selects, so a click never
  changes a row you did not pick); click a selected page row (Effects,
  Mapping, Audio routing, Credits) to open it. The wheel moves the
  selection. **BACK** / **CLOSE** at the top right, or a right-click
  anywhere, goes back one step.
  In BROWSE, click selects and a double-click opens a folder (or the up
  row). On the mapping page the selected row has three buttons: the pad
  button (click, then press the button), **MIDI LEARN** (click, then move
  the control) and **x** to clear it; a click cancels the wait. With no
  gamepad connected the key is plain text and only **MIDI LEARN** and **x**
  are buttons (**x** then clears the MIDI control only, at once). The click
  that brings the window to the front presses nothing.
- **Mouse, playing:** each deck has a row of buttons (deck A under its
  header, deck B above its header): **CUE** (hold to listen from the cue),
  play / pause, **SYNC**, headphones, **-8** / **+8** beats (right-click:
  16), **÷2**, the loop (**∞** and its length, on / off), **×2**, and hot
  cues **1-4** (click: set, or jump to it; hold: listen from it, as the
  pads; right-click: delete). A lit button is filled with the deck colour.
  The mixer: drag **VOL**, **TRIM**, **HI**, **MID**, **LOW** up and down and
  the crossfader sideways; they move by how far the mouse moves (a click
  alone changes nothing), and a double-click puts them back (VOL 100 %, the
  others to the middle; the crossfader to the centre). VOL and TRIM ignore
  the double-click while their deck is playing, so a song on air never
  jumps. (The crossfader curve is not named on the deck screen: Settings >
  **Crossfader curve** shows its name and shape.) **QUANT** toggles
  quantize (red: on). A click on a deck's BPM number is a TAP BPM tap
  (tap 8 beats while it plays). Click the overview strip to jump there (outside a loop
  it ends the loop). Drag a waveform sideways to move through the song (the
  platter: from 4 px of movement, so a click alone does nothing; it never
  flings on into a spin). Drag a song out of the library window onto a deck
  to load it (as LOAD_A / LOAD_B: a playing deck refuses).
  Letting go anywhere lets go of CUE, a hot cue or a fader; so do leaving
  the window, switching to another window or opening a page. **Mouse and
  controller:** after the mouse moved VOL, TRIM, an EQ or the crossfader,
  the controller's fader or knob for it does nothing until it reaches the
  value on screen (or passes it), then it takes over: nothing jumps. A
  message says so the first time, and a small amber mark above the fader or
  knob (beside the CH line for TRIM when the deck buttons are off; on the
  crossfader its knob's line turns amber) stays until the controller has
  taken over.
  Settings > **Mouse control on the decks** turns all of this off: no deck
  buttons (the waveforms get their height back), and on the deck screen only
  the library and gear icons react (F4 opens Settings as well). The mixer, overview and waveforms ignore
  the mouse, a song dragged from the library window loads nowhere, and in
  BROWSE the wheel, clicks and right-click do nothing (the wheel would
  change the song the controller's LOAD takes). Settings and its pages still
  work by mouse as above (rows, **<** **>**, wheel, BACK / CLOSE,
  right-click), so the switch can always be turned back on. A control still
  waiting for the controller keeps waiting and keeps its mark; turning the
  switch off says how many (for example "3 controls wait for your
  controller").
- **Music:** comes from your Music folder. Drop another folder (or a track
  in it) onto the window to switch, and the app remembers it. You can also
  start it with the folder as the argument.
- **Formats:** MP3, FLAC, WAV and AIFF everywhere. On Windows also MP4 and
  M4A (AAC), AAC, WMA, and WebM, Opus and Ogg: these use Windows' own
  decoders, so they load, play and get their BPM, key and waveform like the
  others. A music video (`.mp4`, `.webm`) plays its sound only; the picture
  is never decoded. WebM, Opus and Ogg need the free **Web Media
  Extensions** from the Microsoft Store (most Windows 10 / 11 PCs have them);
  without them the log says `load: cannot decode ... (Windows has no decoder
  for .webm: install Web Media Extensions ...)` and the deck stays empty. An
  MP3 / WAV / FLAC that the built-in decoders cannot read is tried with
  Windows' decoders too.
- **Gamepad:** any standard pad (Xbox, PlayStation, most USB pads). Buttons
  work by position, like the handheld: right = **A**, bottom = **B**,
  top = **X**, left = **Y**, Back / View / Share = **SELECT**.
  The triggers are L2 / R2.
- **Keyboard:** on the deck screen the keyboard has its own layout, so you can
  play without a controller. **F1** shows it (F1 or Esc closes it). Deck A is
  under the left hand, deck B under the right; the keys go by their place on
  the keyboard, so they sit the same on any layout, and the F1 map names them
  as your keyboard prints them (below: a US keyboard).

  | Deck A | Deck B | |
  |--|--|--|
  | 1 2 3 4 | 7 8 9 0 | hot cues 1-4 (hold on a stopped deck to hear it) |
  | Q | U | SYNC |
  | W | I | LOOP on / off |
  | E / R | O / P | loop ÷2 / x2 |
  | A | J | CUE (hold to hear it, let go to go back) |
  | S | K | PLAY / PAUSE |
  | D | L | headphone cue |
  | Z X C V | M , . / | beat jump -16, -8, +8, +16 |
  | 5 | 6 | tempo to 0 |
  | T | Y | KEY LOCK |
  | F | H | HPF LOCK |
  | G | ; (right of L; Ñ on a Spanish keyboard) | TAP BPM (tap 8 beats) |
  | B | N | crossfader hard A / hard B |

  | Key | |
  |--|--|
  | Left / Right | crossfader (hold slides) |
  | Up / Down | waveform zoom |
  | Shift + Left / Right | load the selected song to deck A / B (also in BROWSE and the library window; pause the deck first) |
  | Shift + Up | quantize on / off |
  | Shift + Down | crossfader to the centre |
  | Enter | BROWSE |
  | F1 | the keyboard map |
  | F4 | Settings open / close (closing saves; a waiting button assignment or MIDI learn is cancelled first; works with keyboard hotkeys off too) |
  | F2 / F3 | library window on / off / focus to the other window |
  | Ctrl+F | search in the library window |
  | F11 | fullscreen |
  | Esc | back (never quits) |

  With Ctrl, Alt or the Windows key held, the deck keys do nothing; a held key
  does not repeat. A held CUE or hot cue is always let go with its key, even
  if a menu opened or Shift changed meanwhile, and every held key is let go
  when the deck window loses focus. While the F1 map is shown it takes the
  keys (only F1, Esc, F2, F3, F4, F11 and Ctrl+F work).

  BROWSE, Settings, the mapping page and the grid editor keep the keys they
  had, shown in their hint bars: arrows choose, L = A (OK / change), K = B
  (back), S = X, A = Y, Q / W = L1 / L2, O / P = R1 / R2, Z / M = L3 / R3,
  Enter = START, Left Shift = SELECT (Left Shift + Enter there still quits,
  as SELECT + START). In BROWSE: A / K load deck A / B, S / L play them,
  W the grid editor, P Settings.

  **Keyboard hotkeys OFF** (Settings > Keyboard hotkeys, or in the F1 map:
  Enter or a click on its HOTKEYS switch): no key changes a deck, the mixer
  or the crossfader. On the deck screen only F1, F2, F3, F4, F11, Ctrl+F and Esc
  work (Enter does not open BROWSE, no toast); F4 opens Settings, where
  Keyboard hotkeys can be turned back on. In BROWSE, Settings and the
  grid editor only the plain arrows, Enter and Esc work, no letters, digits
  or Shift: BROWSE arrows choose and open folders, Enter closes it; in
  Settings the arrows choose and change the selected row and Enter goes back;
  in the grid editor the arrows nudge the grid / BPM and Enter plays or stops
  its preview. Shift + Enter never quits, and Shift + Left / Right loads
  nothing, in the library window either (its search, arrows and Enter work as
  always). Switching off lets go of any key still held. Controllers and
  gamepads are not affected.

  **Esc** only backs out, one step per press: a MIDI learn or button
  assignment that is waiting, a Settings page (mapping, audio routing,
  credits), Settings, the grid editor, BROWSE. With nothing open it does
  nothing (the first time, a toast says so): a stray key must never end a
  live set. To quit, close the deck window (its X) or press SELECT + START
  on a gamepad. In the helper window Esc closes its menu or question, or
  clears the search; closing the helper window only hides it.

  The sticks (jog, stick FX) need a gamepad or a MIDI controller.
- **MIDI controllers:** plug one in, then map it in Settings > Button & MIDI
  mapping (MIDI learn).
- **Controller lights:** a button learned on a MIDI note lights up on the
  controller (Windows and Linux): PLAY while playing (blinking during the
  vinyl brake), CUE on the cue point (blinking when paused elsewhere), SYNC,
  LOOP and loop x2 / ÷2, KEY LOCK, HPF LOCK, headphone cue, EQ kills,
  QUANTIZE, LOAD (track on the deck), hot cues that are set (the SHIFT delete
  pads show the same), sampler pads that hold a sample (blinking while it
  plays) and the selected sampler bank. Pads learned in other modes light on
  their own notes. Turn it off in Settings > Controller lights.
  - **Pioneer DDJ-FLX4** extras: channel level meters, the sampler bank on
    pads 1-4 of sampler mode (for 1.5 s after a bank change when those pads
    are sampler pads too), loop IN / OUT and RELOOP lights, SHIFT + PLAY / CUE
    lights, the track-loaded jog animation, the keep-alive it needs, and
    every light off when the app quits. The pad-mode buttons (HOT CUE,
    BEAT JUMP, SAMPLER, ... and their SHIFT modes) never get a light, even
    when an action is learned on them: on the FLX4 that would switch the mode.
    Pressing one is answered at once, the way the FLX4 expects from its host,
    so the pads switch modes as usual (also with Controller lights OFF).
  - Virtual ports (loopMIDI, Mixxx's ports, MIDI Through, the four stream
    feed ports, and the user's own loopMIDI ports listed in `midi_ignore`)
    are never opened on their own, and never get lights: set `OD2_MIDI_DEV` to a part of a port's
    name to use it as an input (never one of the four feed ports:
    Redwave only sends to those). Lights go to the FLX4, or to the device that
    `OD2_MIDI_DEV` names.
  - `midi_ignore` (in `settings.conf`, no menu): your own virtual ports, which
    can have any name, as parts of their names separated by `;` (up to 16,
    any case), for example `midi_ignore = My Lights;Drum Pads`. Empty by
    default. Edit it while Redwave is closed; the app keeps it when it saves.
- **Helper window ("Redwave - library"):** a second, resizable window
  that opens beside the deck window. It lists the songs of the browser's
  folder or of a crate, so you can pick tracks without opening BROWSE; it
  shares the selection with BROWSE. **F2** (or the HELPER_TOGGLE MIDI
  action) shows / hides it; its close button only hides it, closing the
  deck window quits. **F3** (in either window, or the WINDOW_SWITCH MIDI
  action) moves the keyboard focus to the other window, showing the
  helper if it was hidden; **Ctrl+F** in the deck window jumps to the
  helper's song list, ready to type a search. The pin in its corner keeps it on top. Its place,
  size, on / off and pin are remembered.
  - Columns: artist, title, BPM ("..." while being analysed), key, length,
    and RATING: your own stars (click to rate), or with a ratings file its
    stars and vote count (see "Song ratings"). A narrow window drops
    the stars first, then key, then length, then BPM. Songs that were on air
    for 15 s this session show greyed. There is no deck A / B column.
  - Mouse: wheel scrolls, click selects, double-click opens a folder or
    the up row. **Ctrl**-click marks more tracks, **Shift**-click marks a
    range. LOAD_A / LOAD_B (controller) load the selected track, and
    **right-click > Send to deck A / B** loads the song you right-clicked
    (also with several marked). A playing deck is never replaced: its item
    is greyed ("playing"), and a click says to pause it first; a missing
    file says so. The song menu: Send to deck A, Send to deck B, Rate, Add to
    crate, and in a crate Remove from crate.
  - **Sorting:** click a column title (ARTIST, TITLE, BPM, KEY, TIME): once
    A-Z / low-high, again Z-A / high-low, a third time back to the folder's
    own order. RATING starts with the best (stars, then votes), then the
    other way round. An arrow shows the sorted column. Folders stay on top, tracks
    still being analysed (or without a value) go last, ties go by artist and
    title. KEY follows the Camelot wheel (1A, 1B, 2A ... 12B; Open Key and
    keys like Am or F#m are placed on it too). The browse knob, Up / Down
    and LOAD follow the order you see, the selection stays on its track,
    and the sort is remembered.
  - **Crates** (like Mixxx's): pools of songs that can live in any folder or
    drive. The sidebar lists **FOLDERS**, your crates A-Z with their counts,
    and **+ New crate** (type a name, Enter). Right-click a crate to rename
    or delete it (deleting asks first and removes only the crate, never the
    songs). Drag the sidebar's edge to resize it, « hides it, » brings it
    back; in a window narrower than 420 px it becomes a dropdown above the
    list. The crate you had open is open again at the next start.
    - Add songs: drag a track (or the marked ones) onto a crate (a label
      follows the mouse, the crate under it lights up), or right-click >
      **Add to crate >**. Files or folders dragged from Explorer onto a crate
      (or onto the list while a crate is open) are added too, folders with
      everything inside (up to 5000 files at a time).
    - In a crate: **Delete** (or right-click > Remove from crate) takes the
      selected / marked tracks out, **Ctrl+Z** puts them back. Songs whose
      file is gone (a moved file, an unplugged drive) are dimmed, marked
      **missing** and are not loaded. **Backspace** with an empty search or
      BROWSE_BACK returns to FOLDERS.
    - Crates are plain playlist files, `crates\<name>.m3u8` in the settings
      folder below. `tools/import_mixxx_crates.py --out <folder>` turns
      Mixxx's crates and playlists into such files (it only reads Mixxx's
      database; `--dry-run` shows what it would write).
  - Keys (while it has the focus; they never reach the deck shortcuts):
    type to search artist and title, Backspace edits, **Esc** clears the
    search (it never quits from here), Up / Down move, Page Up / Down,
    Home / End, Enter opens a folder, **Tab** switches SONGS / SAMPLES.
  - **SAMPLES** shows the 16 pads of the current sampler bank (a pad
    lights while it plays; click one to fire it, click BANK for the next
    bank). Map VIEW_SAMPLES / VIEW_SONGS to your controller's pad-mode
    buttons and the window follows the pad mode.
  - Browsing from a controller (Button & MIDI mapping): BROWSE_SCROLL (the
    rotary browse knob; two's-complement CC, 1 = down, 127 = up),
    BROWSE_UP / BROWSE_DOWN, BROWSE_ENTER (open a folder), BROWSE_BACK
    (parent folder), LOAD_A / LOAD_B, CRATE_SCROLL (a second rotary knob
    or SHIFT + the browse knob: steps through FOLDERS and the crates; the
    one you stop on opens after a short rest, and a long crate list scrolls
    along), CRATE_NEXT / CRATE_PREV (buttons, the same way). They work with the
    window hidden too (a toast shows the crate). On the DDJ-FLX4, SHIFT +
    browse knob sends CC 0x64 on channel 7; in `mapping.conf`:
    `midi cc 7 100 CRATE_SCROLL`.
- **Where settings live:** settings, mapping, crates, the analysis cache and
  `log.txt` are in `%APPDATA%\decks4all` (Windows),
  `~/Library/Application Support/decks4all` (macOS) or
  `~/.local/share/decks4all` (Linux). The logs of the last five runs are next to
  it, `log-1.txt` being the newest.
- **One copy at a time (Windows).** Started again while it is still open, Redwave
  waits up to 5 s for the older copy to close, then asks: Try Again, Continue
  (a second copy anyway) or Cancel.

## Send stream feeds (loopMIDI) (Settings, Windows)
Stream overlays and lights that read loopMIDI (a BPM display, sampler
triggers, a HUD of the knobs, a light show) can listen to four loopMIDI
ports. With this setting ON, Redwave sends deck state to them, compatible
with the Mixxx controller scripts that send the same messages, so those tools
work with either app. It is **OFF at every
start and never saved**: turn it on each session, on purpose. Only one app
may send to the ports at a time. One press of LEFT / RIGHT toggles it (holding does not
repeat).

- The four ports must exist in loopMIDI with these names (a name that
  contains them also works): `RedWave BPM`, `RedWave Samplers`,
  `RedWave HUD`, `RedWave Lights`. Redwave only ever *sends* to them; it
  never listens to them and never offers them as a controller.
- Port names can be changed in settings.conf (feed_port_bpm,
  feed_port_samplers, feed_port_hud, feed_port_lights), for example
  `feed_port_bpm = My BPM Port`. No menu: edit the file while Redwave is
  closed (a change applies at the next start); an empty value means the
  default name. Whatever the names, those four ports are never used as the
  controller and never get lights.
- Give the four ports names that do not contain one another (not `RedWave`
  next to `RedWave Samplers`): a port whose name contains a feed name counts
  as that feed port. Redwave never opens a port named exactly as another
  feed for the wrong feed, but distinct names keep it simple.
- A name shorter than 4 characters, or the name of a known controller (such
  as `FLX4`), is ignored with a note in the log, and the default name is used.
  A feed never sends to a known controller, and a controller is never refused
  because of a feed name.
- A port that is missing is named once in a toast ("Feed port X not
  found"); Redwave keeps trying every 5 s quietly and starts sending as soon
  as it appears. Nothing else is affected.
- Turning it OFF (or quitting) first sends "nothing on air": BPM 0, deck 0,
  and both decks stopped on the HUD.
- On air (RedWave BPM) = the loudest audible deck, by the same rule as
  `nowplaying.json`: channel fader squared x crossfader x trim. A deck counts
  only while it plays with its fader at least 10 % up and neither the
  crossfader nor the trim nearly shut. The deck on air stays until the other
  one has been at least 3 dB louder for 1 s (a trim swap or a crossfade moves it
  within about a second; a preview of the waiting song with its trim lower does
  not). Nothing audible = 0. When the deck on air stops (pause, cue tap) it
  stays on air for up to 4 s, unless a new track is loaded on it or the other
  deck has been 3 dB louder than it was for 1 s; a deck that keeps playing but
  is turned down (fader, crossfader, trim) gets no such wait. The BPM is the
  on-air deck's (when none is on air, the loudest playing deck that is heard
  at all).
- The lights port uses the same deck on air, once it has held for 1.5 s.
- In the table, each port is named by its default name.

| Port (loopMIDI) | Channel | Message | Meaning |
|---|---|---|---|
| RedWave BPM | 1 | CC20 / CC52 | BPM x 10 as 14 bits (MSB, then LSB), the deck on air (else the loudest playing deck heard); 0 = nothing playing |
| RedWave BPM | 1 | CC22 / CC54 | length of the track on air in whole seconds, 14 bits (MSB, then LSB) |
| RedWave BPM | 1 | CC21 | deck on air: 1 = A, 2 = B, 0 = none (sent last: it commits the pair) |
| RedWave Samplers | 1 | note on 1-64 | a sampler pad starts (velocity 127; 0 when it stops): bank 1 pads 1-16 = notes 1-16, bank 2 = 17-32, bank 3 = 33-48, bank 4 = 49-64 |
| RedWave HUD | 1 = A, 2 = B | CC1 | filter knob, 64 = centre (off), 0 = full low-pass, 127 = full high-pass |
| RedWave HUD | 1 = A, 2 = B | CC2 / CC3 / CC4 | EQ low / mid / high, 64 = flat, 0 = kill, 127 = full boost |
| RedWave HUD | 1 = A, 2 = B | CC5 | trim, 64 = 0 dB |
| RedWave HUD | 1 = A, 2 = B | CC6 | play: 127 playing, 0 stopped |
| RedWave Lights | 1 | note 36 on, then off | a beat of the deck on air |
| RedWave Lights | 1 | note 37 on, then off | a new song: a deck has been on air (as on RedWave BPM) for 1.5 s |
| RedWave Lights | 1 | CC21 | deck on air (after those 1.5 s): 1 = A, 2 = B, 0 = none |

## Performance notes
When nothing plays and nothing is touched for 2 s the screen drops to ~15
fps, and after 3 more quiet seconds to ~4 fps. Any button wakes it
instantly. The handheld stays cool, so it doesn't throttle when it
matters. (With a MIDI controller connected it stays at ~15 fps, so knobs
answer at once.) All text is drawn in one GPU batch, and the key
lock search runs on NEON (about half the audio CPU of 0.2).

## If something is wrong
Found a bug? Please open an issue on the Redwave GitHub repo. Say what you
were doing and, if you can, attach the `log.txt` from this folder. Thank you!

`log.txt` next to this file has everything: audio driver and rate, pad
name, analysis results, `[mem]` and `status` lines every 15 s.
Buttons feel swapped? Set `OD2_PAD_DEBUG=1` in `pad.conf`, press them,
and read the raw index at the top of the screen.

Credits and licences: Settings > Credits. SDL2 (zlib licence), dr_libs
(public domain / MIT-0), stb_truetype and stb_image_write (public domain /
MIT), Barlow Condensed font (SIL Open Font License).
