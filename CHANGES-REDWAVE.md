# Redwave: what changed and why

Redwave is modified by Aika (2026), based on decks4all by Kim Schultz.

[decks4all](https://github.com/kimschultzdev/decks4all) is a lean two-deck
player; Redwave bends it towards one job: DJing live on stream with a
controller (made with the Pioneer DJ DDJ-FLX4 in mind). It keeps the same
licence (GPL-3.0-or-later). Changed source files carry a line saying so under
Kim's copyright header; new files carry their own header. Each change below
has a short *what* and a *why*, written for DJs who stream live with a
controller.

For the details, see `docs/ARCHITECTURE.md` (how it works) and
`port/decks4all/CONTROLS.md` (how to use it).

## Redwave 1.3.1 (2026-12-27)

The first Redwave release published as a download. It includes 1.3.0 and
everything before it.

### TAP BPM
- **Fix a wrong BPM by tapping.** New actions A_TAP_BPM / B_TAP_BPM (in the
  mapping list next to GRID SNAP / GRID UNDO; no default button), keys **G**
  (deck A) and the key right of **L** (deck B: `;` on a US keyboard, `Ñ` on
  a Spanish one), a click on the deck's BPM number (mouse
  control on), and in the grid editor SELECT + L1 or **T**. Tap 8 beats while
  the deck plays; the header shows `TAP n` and the BPM so far. A 2 s pause
  starts over; one missed or doubled tap is let through. Redwave then finds
  the exact tempo in the track within 3 % of the taps (in the background,
  well under a second) and puts the beats on the kicks near the taps,
  keeping beat 1 as close to the old one as it can. When the audio has no
  clear beat there, the tapped value is used and the toast says so. Half or
  double taps give half or double. Saved like an editor grid; GRID UNDO
  restores the BPM and grid from before the first tap set (two sets in a row
  are one step back; a track with no grid before loses its `.grid`). Not
  while a loop is on (the toast says to turn it off). *Why:* during a live
  set three tracks came out at 124, 250 and 120.7 BPM instead of 150, and
  there was no quick fix.
- **Sloppy taps never break a good grid.** When the track's own BPM is a much
  clearer beat than anything near the taps, nothing changes and nothing is
  saved: `TAPS NOT NEAR 126.00 -- nothing changed, tap again to force`. Tap
  the same tempo again (within 1 %) on the same song, within about 30 s and
  without reloading it, and it is applied as tapped; a load, GRID SNAP or
  GRID UNDO in between starts over. *Why:* in
  testing, a 126 BPM track tapped badly at 131 turned a correct grid into
  131.39.
- **The beats land on the kicks, not on the taps.** Where the beats go is
  found in the audio near the taps (64 beats), over the whole beat, without
  the taps; the taps only choose which attack is the beat (the nearest clear
  one) and which beat is which. Taps up to about 0.15 beat late or early
  (60 ms at 150 BPM), steady or drifting, give the same grid as taps on the
  beat. In a breakdown with no clear attack near the taps, the whole track's
  attacks within a quarter beat are used, leaving out a weak one just beside
  a stronger one (a 16th); with none there, the whole track's nearest clear
  kick however far, and only with no clear attack at all are the beats
  placed near the taps as before (`no clear kick: beats near the taps`).
  The toast says `the taps were +90 ms off the kicks: check the beat` when
  the taps were more than 0.2 beat from the kick (80 ms at 150 BPM), more
  than 0.15 beat with another attack nearly as strong (0.85 x) on the taps'
  other side within 0.4 beat, or between two attacks,
  and `a stronger attack beside the beat: check the beat` when a clearly
  stronger attack lies within 0.3 beat: then look, and GRID SNAP a kick if
  it is the wrong one. Taps a quarter of a beat or more off can land on the
  off-beat. A forced value gets new beats and a new beat 1 too, the same
  way. *Why:* in a test with real taps the BPM was right but the
  beats landed 20-50 ms late, and two tap sets 3 s apart disagreed by 30
  ms: each beat took the steepest rise of the 1 ms energy within 40 ms of
  the taps, and with a loud bass that energy ripples with the waveform, so
  the median stayed wherever the taps were. Then in testing, a 150 BPM track
  with taps 60-80 ms late got its beats on a weak 16th, 100 ms late, with no
  warning. At first every set more than 0.15 beat off warned, and in testing
  that was most correct sets 55-70 ms late (real taps often run 30-60 ms
  late); in the tests every wrong pick past 0.15 beat had a rival on the
  taps' other side or was past 0.2 beat (a 170 BPM track, taps +94 ms: 0.187
  beat from the off-beat it chose, the kick on the other side).
- **Tapped tempos are whole numbers unless the audio clearly says
  otherwise.** The whole BPM nearest the audio's answer wins unless the
  fractional one folds clearly better over the whole song; a half BPM needs
  the same evidence as any other fraction. With no clear beat the tapped
  value is rounded too (also when forced). *Why:* a short intro without a
  kick came out at 149.71 instead of 150 in 8 of 18 tap sets.
  Real fractional songs (137.98, 140.078, 142.012, 130.233 ...) keep their
  tempo.
- **No deck you hear changes speed.** The tapped deck keeps its speed (the
  tempo fader is allowed for). A playing deck that follows the tapped one
  with SYNC lets go of SYNC first and keeps its speed; a stopped synced deck
  follows the new BPM. Tapping the deck that follows: if it is heard in the
  main mix (channel fader and crossfader, the on-air rule) it lets go of SYNC
  and keeps its speed, with a toast to press SYNC to line up again; if it is
  not heard (fader down or barely open -- under 10 % --, crossfader away,
  headphones only) it follows with the right BPM at once. When it lets go
  with its tempo past the tempo fader's range (the phase lock's share is
  kept), the fader's end stop on that side picks up, and the tempo glides to
  the fader at 1 % a second instead of stepping.

### KEY SYNC
- **At most 2 semitones.** First the same or relative key if it is within
  2 semitones, else the nearest key one Camelot number away (the same letter
  before the other letter). The toast names the result. The KEY SYNC light
  is on while the decks are within one Camelot number. *Why:* up to 6
  semitones (2A against 8B gave -6) sounded bent and wobbly on air.

### Keyboard
- **F4 opens and closes Settings**, also with keyboard hotkeys off (closing
  saves, as Esc does; on the mapping page a button assignment or MIDI learn
  that is waiting is cancelled first, then the mapping is saved). Shown in the F1 map, the hotkeys-off hint line and the
  Settings row. *Why:* with hotkeys off there was no way into Settings from
  the keyboard, so hotkeys could not be turned back on without the mouse.

### Log
- One `key:` line per key action (KEY SYNC, up, down, reset, key lock,
  RESET SYNC): deck, own and effective key, the other deck's key, shift
  before and after, playing or not. TAP BPM logs taps, tapped BPM, the
  audio's BPM, the old BPM and both decks' tempo before and after.

## Redwave 1.3.0 (2026-12-22)

Its source was published on GitHub, but it was never offered as a
download; 1.3.1 includes it. The versions below it were used on stream but
never published; 1.3.0 includes all of them.

### Library
- **Your own song ratings.** The library window's RATING column is there for
  everyone now: click a star to give a song 1 to 5 stars, click it again to
  clear it; right-click > **Rate** does it for one song or all the marked ones.
  Faint empty stars on the selected row and under the mouse show where to
  click; the click never selects, loads or drags. Saved in `my_ratings.json`
  a moment after the last click, off the screen's thread (a damaged file is
  kept as `.<date-time>.bad`; a failed save never touches the old file; two
  Redwaves on one data folder merge, the newer change of each song wins), and
  every saved change goes into `ratings_history.jsonl` with its date. BROWSE
  shows the stars too. With a `ratings_file` set (a stream bot's votes) the
  column shows those stars exactly as before and Redwave never writes to that
  file; own stars are then given and seen in right-click > Rate.
  *Why:* without a bot the column had nothing to show, and a DJ's own stars
  are the first thing a recap or a crate wants.

- **Right-click > Send to deck A / B** in the library window loads the
  song you right-clicked, with the same rules as LOAD_A / LOAD_B (a playing
  deck refuses, greyed in the menu; a missing file says so, in the library
  window too). It is at the top of the song menu, then Rate and Add to crate.
  *Why:* new users had no way to load a song with the mouse.

- **Setting up by mouse in the deck window.** A library icon (the library
  window, as F2) and a gear (Settings) under the crossfader; QUANT beside
  them, red when on. Settings and its pages: click a row, click its < >,
  wheel, BACK / CLOSE or right-click to go back; a first click only selects.
  BROWSE: click, double-click a folder. Mapping: pad button, MIDI LEARN and
  clear buttons on the selected row. The click that brings the window to the
  front presses nothing; the handheld is unchanged.
  *Why:* new users set Redwave up before they have a controller mapped.

- **Playing by mouse in the deck window.** A button row per deck: CUE (hold),
  play / pause, SYNC, headphones, -8 / +8 (right-click 16), ÷2, loop, ×2,
  hot cues 1-4 (click set / jump, hold preview, right-click delete). The
  mixer gets TRIM and takes the mouse: VOL, TRIM, HI / MID / LOW and the
  crossfader by drag (relative, never a jump), double-click resets; QUANT
  click. Overview click jumps, waveform drag scrubs, a song dragged from the
  library window onto a deck loads it. With the buttons the waveforms are
  34 px shorter each. A lost release (focus, leaving the window, a page
  opening, a release that never came) always lets go. A MIDI fader or knob
  the mouse moved waits for pickup, so the controller never makes a volume
  or trim jump, and it keeps a small amber mark until the controller has
  taken over. VOL and TRIM ignore the double-click while their deck plays.
  No key lock or filter buttons: those stay on controllers.
  *Why:* a new user without a controller could not play at all with the
  mouse.

- **Button & MIDI mapping shows the keyboard.** On a computer with no
  gamepad connected, the PAD BUTTON column (the old handheld's buttons)
  becomes KEYBOARD: each function's deck-screen key, named for the user's
  keyboard layout as on the F1 map, or `--`; dimmed while Keyboard hotkeys
  are OFF. Display only: no button box or button learning, and clearing a
  row clears only its MIDI control, so the pad lines in `mapping.conf` stay
  as they were. The A key (also deck A's CUE key) clears only on a second
  press on the same row within 3 s; the mouse's x clears at once. The hints
  and the bottom line give the keys of this page. With a gamepad plugged in
  (or on the handheld) the PAD BUTTON column works as before, switching live.
  *Why:* without a gamepad the pad button names meant nothing.

- **Settings > Mouse control on the decks** (ON by default, `mouse_decks` in
  settings.conf). OFF: no deck buttons and none of their click areas, the
  waveforms at full height, the mixer and overview ignore the mouse, the small
  status texts as before; only the library and gear icons take a click, BROWSE
  ignores the wheel and clicks, and Settings stays fully usable by mouse.
  Controls still waiting for pickup keep waiting (a message counts them).
  *Why:* at a show the controller does everything, and a stray click must not.

### Song history
- **history.jsonl gets more fields at the end of each line:** the key
  (Camelot, and the key it was played in when shifted), a session id per app
  start, the play number in that session, and whether "Send stream feeds" was
  on (a hint for show versus practice). The first six fields and the moment the
  line is written are unchanged, so live readers keep working.
- **history_ends.jsonl**, a new file: when a song leaves its deck (or the app
  quits), the time it was last audible, the seconds it was audible on the
  master, whether the feeds were on, and whether the app quit while it played.
  *Why:* recaps had to guess how long songs and shows ran. It is a separate
  file so that nothing reading history.jsonl can take an end line for a song.

### Tools
- **Recap script**, new: `tools/redwave_recap.py` reads the song history
  (never changes it) and writes a recap JSON for a show, week, month or year,
  to give to an AI chat or to make recap cards; see `docs/RECAPS.md`. It uses
  the new files when they are there: real end times and audible seconds, the
  key, own stars (`my_top_rated`) and dated own ratings (`rated_in_period`),
  and `--live-only` to leave out shows whose feeds were off throughout. Songs
  and totals only: no names, paths or chat. Python 3.8+, standard library
  only; the Windows zip has it in `tools\` with `RECAPS.md`.
  *Why:* the history was there, but nothing turned it into a recap.
- Recaps: a show interrupted by a restart or a crash stays one show when
  Redwave is back within 30 minutes of the last song (`--same-show`), across
  midnight and period ends too; the JSON lists the interruptions and leaves
  the off time out of the minutes. Practice with the feeds off right before a
  show is not glued to it.

### Fixes
- **A time never shows 60 seconds**: the deck times rounded the seconds
  after splitting off the minutes, so 1:59.97 showed as `-01:60.0` (in 1.2.0
  too); it shows `-02:00.0` now.

## Redwave 1.2.0 (2026-12-21)

### Mixing
- **Limiter**, on by default (Settings > Limiter, key `limiter`), on the master
  and on the headphones. It is the last thing on the master, after both decks, the Beat FX and the
  samples, and turns the level down just before a peak would pass -1 dBFS.
  **LIMIT** under the Beat FX line lights up with the reduction in dB (red from
  6 dB: time to turn the trims down). Below that level nothing is touched. It
  looks 1.8 ms ahead, so the sound comes out 1.8 ms later. The headphone cue has
  its own limiter, just as late, so it stays aligned, and a loud cued deck
  doesn't turn the master down, on the speakers or in the headphones. OFF gives the old soft clip,
  with no delay. The channel meters show each deck before the master, so they
  can still go red.
  *Why:* the soft clip squared off the peaks, so hot trims distorted (a 50 Hz
  tone 12 dB over: 35 % distortion, with the limiter under 0.01 %).
- **TRIM goes from -12 to +12 dB**, the same per turn on both sides, with 0 dB
  at 12 o'clock. Only the very end on the left fades to silence (the deck screen
  shows TRIM MUTE). **Positions left of centre are louder than before:** 9
  o'clock is now about -7 dB, it was about -37 dB. 12 o'clock and the right side
  are unchanged. *Why:* the left side fell to -60 dB, too steep to set a level.
- **Key engine** (Settings > Key engine, key `key_engine`): key lock and key
  shift now run on the Rubber Band Library (**RUBBER BAND**, the default).
  **CLASSIC** is the old engine, unchanged to the bit; you can switch between
  them while a track plays. PLAY, cues, jumps and loops still start at once,
  and beats stay where they belong: within about 0.5 ms on average of a deck
  without key lock at the usual tempos and keys (1 - 3 ms with the tempo moved
  by 30 % or more). It needs more of the processor (about 6 % of one core per
  deck on a 2020 desktop PC, and for a moment up to about 60 % of the time an
  audio block has when both decks jump around at once), only while a deck's
  pitch is actually being corrected. On Linux ARM handhelds CLASSIC is the default.
  *Why:* after a key change, music wobbled like an old vinyl record. The old
  engine pastes the sound together from pieces too short for bass notes, and
  their pitch swung by up to 97 cents (nearly a semitone); now it
  stays within half a cent.

### Library
- **The Music folder is Windows' own** (the Music library folder, also when
  moved to OneDrive or another drive), with `%USERPROFILE%\Music` as before
  when Windows does not have one. A folder from the command line, OD2_MUSIC
  or the last folder you dropped still comes first.
  *Why:* on many PCs the Music folder is not under the user profile.
- **Music videos and other formats (Windows).** MP4 and M4A (AAC), AAC,
  WMA, WebM, Opus and Ogg files now show in BROWSE and the helper, load on a
  deck, play, and get BPM, key, waveform and length like MP3s. They are
  decoded by Windows' own Media Foundation, so nothing extra ships with
  Redwave. A video file gives its first sound track only; its picture is
  never decoded, so a 4-minute video loads in under a second. WebM / Opus /
  Ogg need Windows' Web Media Extensions; without them the log says so and
  the deck stays empty. An MP3 / WAV / FLAC the built-in decoders cannot read
  (an AAC file with the wrong extension, say) is tried with Windows'
  decoders too.
  *Why:* a library built for Mixxx has hundreds of music videos and M4A /
  WebM files that Redwave listed as nothing or could not open.
- **The beat grid starts in the right place in M4A files.** AAC encoders put
  about 46 ms of priming in front of the music; the file says how much, and
  Redwave now drops it (Windows' decoder keeps it), so M4A tracks start on
  the same sample as in other players. *Why:* those 46 ms would put the grid
  and hot cues late.
- The log names the reason when a file cannot be decoded (`load: cannot
  decode FILE (why)`, and `library: cannot decode ...` for the background
  analysis). A file that is not audio or video at all never reaches Windows'
  decoders, and one that failed is not tried again every time you open its
  folder (until the file changes).
- **5.1 and other surround files keep their centre.** Concert videos in 5.1
  (and multichannel WAV / FLAC) are folded to stereo with the usual downmix:
  centre and surrounds at -3 dB into left and right, scaled so it cannot
  clip. Before, only the front left and right were heard, so vocals on the
  centre channel were missing. Mono and stereo files play exactly as before.
- A stream that changes format part-way (rare: some joined AAC files) stops
  at that point with a log line instead of playing at the wrong speed.
- **The crate list follows the crate knob.** With more crates than fit in the
  library window's sidebar, turning the knob (or CRATE_NEXT / CRATE_PREV) past
  the last visible one now scrolls the list, as the song list already did. The
  dropdown of the narrow window does the same, and opens on the current crate.
  The mouse wheel still scrolls freely. *Why:* the highlighted crate was off
  screen, so you could not see where the knob was.

### Controller
- **Button & MIDI mapping lists the functions by what they are for**: per
  deck (A, then B) play (CUE, PLAY, headphone cue), sync and tempo, beat jump
  (-16, -8, +8, +16), loop (on / off, /2, x2), hot cues 1-8 and their
  deletes, key, the mixer (volume, trim, EQ knobs, kills, FX knob), the jog
  wheel and the beat grid; then the sampler, browsing and the library, Beat FX
  and the rest (crossfader, headphone mix, zoom, window switch). Only the menu
  order changed: `mapping.conf` reads and saves the same.
  *Why:* related buttons (beat jump +8 next to +16) were scattered, in the
  order they were added.
- **Play from the keyboard.** The deck screen has its own keyboard layout,
  deck A on the left hand and deck B on the right: hot cues 1-4 on 1 2 3 4 /
  7 8 9 0, SYNC / LOOP / loop /2 / x2 on Q W E R / U I O P, CUE / PLAY /
  headphone cue on A S D / J K L, beat jump -16 -8 +8 +16 on Z X C V / M , . /,
  plus tempo 0 (5 / 6), KEY LOCK (T / Y), HPF LOCK (F / H) and crossfader hard
  A / B (B / N). Shift + Left / Right loads the selected song to deck A / B,
  from the deck window, BROWSE and the library window. **F1** shows the map,
  with the keys named as your keyboard prints them (they go by place, so any
  layout works). CUE and hot cues hold to preview as on a controller; a key
  is always let go, even if a menu opened or Shift changed meanwhile, and
  losing focus lets go of all of them. Ctrl / Alt / Win combinations and key
  repeat do nothing. Menus, Settings, the grid editor and BROWSE keep their
  keys. Moved: Left Shift is no longer SELECT on the deck screen, so what it
  reached there moved to keys of its own (Shift + Up quantize, Shift + Down
  crossfader centre, B / N hard A / B, T / Y key lock, F / H HPF lock, 5 / 6
  tempo 0); Z / M are now beat jump -16 (they were +16). The gamepad and its
  mapping are unchanged.
  *Why:* to try Redwave without a controller; the old keys were the
  handheld's buttons, not a DJ layout.
- **Keyboard hotkeys ON / OFF** (Settings > Keyboard hotkeys, saved as
  `kb_hotkeys`; ON when missing). OFF: no key changes a deck, the mixer or
  the crossfader; menus keep the arrows, Enter and Esc, and Shift + Enter
  never quits. The F1 map shows the state and turns it on or off with Enter
  or a click.
  *Why:* typing in chat while the deck window has focus must never touch the
  mix.

### Look
- **New logo**, redrawn by Aika: cleaner wave lines and spray
  (`art/logo/redwave-logo.svg`). The Windows icon, the PNGs and the README
  wordmark are rebuilt from it. The icon also comes in 20, 24 and 40 px (for
  125 % and 150 % display scaling), and both windows now show it in the
  title bar and the taskbar.
  *Why:* the first version was a quick trace.
- **REDWAVE is the default skin** for a new setup (a settings.conf without a
  `skin` line). A saved skin stays as it is.
  *Why:* new users should see Redwave's own look first.
- **Texts name the keys you would press.** An empty deck says "ENTER to
  browse" on the keyboard (with the hotkeys OFF: BROWSE from the controller,
  F2, F1), "START to browse" on a gamepad; the grid editor's tips, the
  mapping page and its toasts name keyboard keys too. With the hotkeys OFF
  they keep the controller's button names for what only the controller can
  do.
  *Why:* a computer user without a gamepad does not know which key START is.

### Fixes
- **The stream feed's deck on air follows the trims and the crossfader.** The
  RedWave BPM port's deck on air (CC21), its track length and its BPM used to
  go by the channel faders alone, ties to deck A. With both faders up and the
  song on air told apart only by its trim, it named the wrong deck, and a
  preview with a channel fader flipped it for as long as the fader was up. It
  now uses the same rule as `nowplaying.json`: fader squared x crossfader x
  trim, and a deck must count as audible there (fader 10 %, crossfader and trim
  not nearly shut). The deck on air stays until the other one has been at least
  3 dB louder for 1 s, so a trim swap or a crossfade moves it within about a
  second and a preview of the waiting song (trim lower, or the same level for a
  moment) does not. Nothing audible = deck 0. When the deck on air stops
  (pause, cue tap, a loop stopped and restarted) it stays on air for up to 4 s,
  as in `nowplaying.json`, unless a new track is loaded on it or the other deck
  is 3 dB louder than it was for 1 s. The lights port (beat pulses, "new song",
  its CC21) follows the same deck on air, still after its 1.5 s hold, so "new
  song" fires at a trim swap and not at a preview.
  *Why:* a chat bot names the song by this deck number, so it has to agree with
  the now-playing file.
- **SHIFT pressed while holding the platter no longer freezes the deck**
  (DDJ-FLX4). The controller then reports the release as another note, so the
  deck thought it was still held: silent, not playing on, and refusing a new
  track because it was "playing". Either note now lets go, with no change to the
  mapping; the same for CUE held for a preview. A controller that disconnects
  lets go of both platters and of CUE too. *Why:* it could stop a deck in the middle of a set.
- **With SYNC on, the playing song leads.** When the deck with SYNC plays and
  the other one stops (or starts to brake or backspin), SYNC moves over to the
  stopped deck and the playing one keeps its tempo. So a newly loaded track follows the song on air, and nothing
  you do on a stopped deck (load, tempo, grid) changes the playing song's BPM.
  SYNC pressed on the playing deck then switches it on or off for the stopped one.
  On a stopped deck that follows the playing one, the tempo fader, TEMPO 0,
  BPM +-1 and keyboard or gamepad tempo do nothing until that deck plays, and a
  message says so. RESET SYNC only resets its key; on the playing deck it resets
  that deck, and the stopped one follows. SYNC stays on, so the next track
  follows too; only the SYNC button switches it off. *Why:* after mixing
  into the synced deck, the next load pulled the playing song to the new track's
  BPM.
- **CUE and hot cues can be set at the very start of a song.** When the nearest
  beat would lie before the start of the file, the cue goes where the playhead
  is. A loop pressed in that first partial beat now starts at the start of the
  file, not at the next beat. *Why:* in songs that begin just after a beat, the
  cue jumped to the second beat.
- **Quantized PLAY no longer skips the first kick.** PLAY pressed a little early
  from a cue at the start of a song: the deck waits, silent, for at most half a
  beat, then plays from 0:00 on the other deck's beat. PLAY, CUE or a touch of the
  platter ends the wait. *Why:* it started up to a beat into the song.
- **A loop can no longer leave the song.** A beat jump in a loop moves it only by
  as many whole beats as fit before the start or the end of the file, and says so
  when there is no room at all. LOOP or loop x2 in the last beats moves the loop
  back so that it fits. *Why:* a jump back near the start looped silence, and a
  loop past the end never came round, so the song just ended.
- **GRID SNAP also sets beat 1.** The beat you snap on becomes beat 1 of a bar,
  with the red line, and the bars are counted from there both ways; the beats
  land where they did before. Undo brings the old bars back too. Snap on the
  "one". Grids saved earlier stay as they are. *Why:* the beat was right after a
  snap, but the red line stayed on the wrong beat.
- **SYNC with a tempo out of range plays steady** at the range limit (its speed
  swung by up to 3 %), and a message says so when the track is loaded.
- **The tempo fader no longer takes over by mistake** when it had not really
  passed the deck's tempo, or only repeated its position.
- **Only one copy runs at a time (Windows).** Starting Redwave again while an
  older copy is still closing waits for it (up to 5 s) and then starts. If the
  older one stays, a message offers to try again, or to start a second copy
  anyway. Each data folder counts by itself.
  *Why:* two copies both react to the controller and write the same files.
- **The logs of the last runs are kept:** on a computer, `log.txt` becomes
  `log-1.txt` at the next start, up to `log-5.txt`. It now also says when a
  platter is touched and let go, and why a deck refused a track. *Why:*
  restarting after a problem used to erase the log that explained it.
- **Settings are kept when you close the window with the page open.** Closing
  with X while Settings (or its Effects or Audio routing page) was on screen
  lost the changes made there. *Why:* they were only saved on leaving the page.

### Known limits
- The surround downmix goes by the number of channels and the usual channel
  order; it does not read a file's channel mask yet, so a file with an
  unusual layout (for example 4 channels that are L R C LFE) is folded as if
  it had the usual one.
- The downmix is scaled so it cannot clip, so a 5.1 file whose sound is only
  in the front left and right plays about 7.7 dB quieter than the same mix in
  stereo.

## Redwave 1.1.0 (2026-12-12)

The app is now called **Redwave** (one word) wherever you read its name:
window titles, the settings header, credits, the Windows file info, the
skin (REDWAVE) and the docs. `redwave.exe`, the data folder, settings keys
and the `RedWave ...` feed port names stay the same, so nothing needs to be
set up again.

### Mixing
- **Beat FX unit** for the DDJ-FLX4's BEAT FX section (or any controller):
  ECHO, REVERB, ROLL, GATE, CRUSH, FLANGER and NOISE on deck A, B or both,
  locked to each deck's beat grid, with beat select, level / depth, ON / OFF,
  echo / reverb tails and RELEASE FX. Settings > Effects holds the filter knob
  effects, the Beat FX start effect and beat, and the tails switch.
- **Quantized PLAY lines up at once:** with Play button quantization ON, PLAY
  starts immediately and moves the deck by at most half a beat onto the
  playing deck's beats, with or without SYNC (it used to wait for the next
  beat, SYNC only).
- **Key lock stays on the beat:** a key-locked deck played about 8.7 ms late
  against one without key lock; now they line up, SYNC follows what you hear,
  and switching key lock on / off while playing no longer clicks.
- **Sampler volume** in Settings (OFF, 5-150 %, default 100 %).

### Library
- **Song names database** (`songs.tsv`): clean artist / title names without
  touching the files, made once from the Mixxx library with
  `tools/import_mixxx_songs.py` (read-only on Mixxx's database).
- **Rating stars:** an optional `ratings_file` (JSON written by another
  program, for example a chat vote) shows 0-5 stars in BROWSE and in a
  sortable RATING column of the library window, updated within seconds.
- **No deck A / B column:** BROWSE and the library window no longer show the
  A / B deck markers, and the library window's small A / B load buttons are
  gone; load with the controller's LOAD buttons (or Y / B in BROWSE). The
  names get the room.
- **Played songs are greyed:** a song that was on air for 15 s this session
  shows its name (and BPM) greyed, in BROWSE and the library window, instead
  of the old green dot.

### Controller
- **Jog release coast:** letting go of a platter flicked at 4x or more keeps it
  spinning and eases back to play speed, as on the Mixxx FLX4 script; on a
  paused deck a flick spins down and stays paused. The platter's own
  free-spinning ticks after a release are ignored (no more sudden search
  jump).
- **Beat FX defaults** for the FLX4 are added to an existing `mapping.conf`
  wherever their notes are still free.

### Stream feeds
- `nowplaying.json` and `history.jsonl` use the `songs.tsv` names, so overlays
  and announcements show the clean names.
- The loopMIDI feed messages and port settings are unchanged since 1.0.1.

### Fixes
- A paused deck turned past a loop's end no longer swirls round the loop at
  8x forever; a platter left alone ends platter mode after 5 s.
- BRAKE during a jog coast brakes from the coast's speed; SYNC ignores a
  leader that is being scratched or coasting.
- A paused platter coming to rest fades out instead of cutting.
- Key lock on / off while the tempo is moved no longer clicks.
- Beat FX never claims the FLX4's LOAD B note.
- A crate entry without an artist keeps the file's tag artist.

### For developers
- Test builds (`-DRW_TEST_BUILD`) say "Redwave TEST" in their titles, keep
  their own data folder (`redwave-test`) and log jog release / coast details.

## Redwave 1.0.1 (2026-12-11)

The first release, used on stream (not published as a download). The
sections below explain each feature, what it does and why; the ones marked
(1.1.0) came with 1.1.0, and the changes of 1.2.0 and 1.3.0 are in their own
sections at the top.

## Names and files

- **What:** on Windows the program is `redwave.exe`, packaged as
  `redwave-<version>-Windows.zip`. The data folder is still
  `%APPDATA%\decks4all` (and `~/.local/share/decks4all`,
  `~/Library/Application Support/decks4all`), kept for compatibility. The
  `OD2_*` environment variables, the source file names and the Linux, macOS
  and PortMaster packages keep their decks4all names. Window titles
  ("Redwave" and "Redwave - library"), the settings header, the credits
  page, the Windows file info and the Windows icon say Redwave.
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
- **Sampler volume** (1.1.0) in Settings (OFF, 5-150 %, default 100 %, key
  `smp_volume`), because the pads were too loud next to the decks.

## TRIM per deck

- **What:** a TRIM / gain knob per deck over MIDI (fully left silent,
  centre 0 dB, fully right +12 dB; the left side changed in 1.2.0, see
  *Redwave 1.2.0*).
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

- **What:** "beat 1 on the playhead" puts the beat grid on the current play
  position, with beat 1 there (since 1.2.0, see *Redwave 1.2.0*), and an undo takes the last snap back (A_GRID_SNAP / A_GRID_UNDO,
  B the same; for example on SHIFT + LOAD). The edited grid is saved like
  the grid editor's.
- **Why:** fixing a beat grid live, from the controller.

## Library helper window

- **What:** a second, resizable window ("Redwave - library") with the song
  list always in view, a sample pads view, type-to-search, the browse knob
  and LOAD buttons from the controller, and F3 / Ctrl+F (or WINDOW_SWITCH) to
  move between the windows. Since 1.1.0 there is no A / B column (and no
  A / B buttons): tracks load from the controller, and songs played this
  session show greyed.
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

## Song names database (1.1.0)

- **What:** `songs.tsv` in the data folder gives tracks clean artist / title
  names without touching the files; it wins over crate `#EXTINF` names, tags
  and file names in BROWSE, the library window, the decks, `nowplaying.json`
  and `history.jsonl`. `tools/import_mixxx_songs.py` makes it from the names in
  the Mixxx library (read-only on Mixxx's database).
- **Why:** names cleaned up in Mixxx's library never reached the files' tags,
  so the stream overlay and song announcements showed the old ones.

## Quantized PLAY lines up at once (1.1.0)

- **What:** with Settings > Play button quantization ON, PLAY on a stopped
  deck starts it immediately, moved by at most half a beat so its beat grid
  lines up with the playing deck, with or without SYNC. It replaces the old
  "wait for the beat" start (silent until the next matching beat, SYNC only).
- **Why:** a slightly late press waited almost a whole beat, and without
  SYNC nothing lined up at all.

## Key lock stays on the beat (1.1.0)

- **What:** a deck with key lock on now plays where its position (and its
  waveform, beat phase and SYNC) says it is. Before, it played about 8.7 ms
  late against a deck without key lock, and switching key lock off while
  the tempo was moved gave a click. Now the two line up (0.0 ms at tempo 0,
  within about 0.6 ms with SYNC at +-6 %), and key lock on/off is click-free.
- **Why:** mixing a key-locked track with one without key lock flammed, and
  SYNC could not fix it because it trusted the wrong position.

## Song ratings in the library (1.1.0)

- **What:** an optional `ratings_file` in settings.conf points at a JSON file
  of song ratings (artist, title, average, votes, certified) that another
  program writes. Rated songs show 0-5 stars (half stars too) in BROWSE and
  in a sortable RATING column of the library window; a changed file shows
  within about 5 seconds. Off (no column) when the setting is empty.
- **Why:** viewers rate the song on air with a chat command; the DJ sees the
  crowd's favourites while picking the next track.

## Musical keys

- **What:** a track's key comes from its tag, else from the one-time Mixxx
  key import (`tools/import_mixxx_keys.py`), else from Redwave's own key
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

## Jog release coast (1.1.0)

- **What:** letting go of a touched platter on a playing deck at 4x or more
  (the wheel's speed over the last 70 ms, capped at 8x, backwards too) keeps it
  spinning and eases back to play speed. It ends close to play speed, after
  3 s, or on PLAY, CUE, a hot cue, a jump, a load, a re-touch or the track's
  start / end. A paused deck flicked the same way spins down and stays paused;
  PLAY during that spin plays on from there. Untouched wheel ticks during a
  coast and for 0.3 s after a release are the platter spinning by itself and
  are ignored.
- **Why:** a flick and release felt dead, and the free-spinning platter's
  ticks were read as a fast search that jumped the track.

## Hot cue fixes

- Pressing SHIFT while holding a hot cue pad no longer leaves the preview
  stuck: the FLX4 sends that release as the delete pad's note, and it now
  ends the preview too.
- If the pad is deleted during its preview, letting go stops on the main
  cue (as releasing CUE does) instead of wherever the deck was.

## Three new dark skins

- **What:** Settings > Skin has three new choices:
  - **REDWAVE:** black and red like the logo, with a crimson deck A, a
    foam-white deck B and a red-to-foam waveform.
  - **MIDNIGHT:** deep ink blue.
  - **GRAPHITE:** soft neutral charcoal.
- **Why:** dark screens are easier on the eyes during long night sets and
  look calm on stream.

## Beat FX (1.1.0)

- **What:** one Beat FX unit, as on Pioneer gear, for deck A, deck B or both
  (each deck on its own BPM and beat grid): ECHO, REVERB, ROLL, GATE, CRUSH,
  FLANGER and NOISE, reusing the stick FX engine. FX SELECT (SHIFT: previous),
  BEAT left / right (1/4 .. 4 beats), LEVEL / DEPTH as wet / dry, ON / OFF with
  a 12 ms fade, echo and reverb tails after OFF, RELEASE FX (SHIFT + ON / OFF:
  off with no tail) and the channel switch. It sits after the channel fader,
  so echo outs work. The DDJ-FLX4's BEAT FX section is in the default mapping
  (and offered once to older mapping files where its notes are free), the ON /
  OFF button lights up, and the deck screen shows a small Beat FX line under
  the crossfader. New actions BFX_* in the mapping menu.
- **Why:** the FLX4's Beat FX section did nothing in Redwave; echo outs and
  quick builds are part of a live set.

## Effects page in Settings (1.1.0)

- **What:** Settings > Effects holds the four stick / filter knob rows (on a
  computer named *Deck A filter knob RIGHT / LEFT*, *Deck B filter knob RIGHT
  / LEFT*; the stick names stay on the handheld), the Beat FX start effect and
  beat, and *Echo/reverb tails*. The main list is four rows shorter. The
  settings keys `fx_au` / `fx_ad` / `fx_bu` / `fx_bd` are unchanged; new keys
  `bfx_effect`, `bfx_beat`, `bfx_tails`.
- **Why:** on a controller those rows are the filter knobs, and the effects
  belong together.

## How changes are made

Every feature is built, reviewed, and tested on a real controller before it
counts as done. New features get an entry on this page.
