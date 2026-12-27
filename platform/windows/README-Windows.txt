Redwave 1.3.1 (a modified decks4all 1.0) -- Windows (64-bit, Windows 10 or 11)
by Kim Schultz  ·  @kimschultz.jpg  ·  kimschultz.com.br
Modified for Redwave by Aika, 2026. Not affiliated with or endorsed by the
original author.

RUN
  Double-click "redwave.exe". Nothing to install.
  Windows SmartScreen may say "Windows protected your PC" because the app is
  not signed: click "More info" > "Run anyway".

  Music comes from your Music folder. To use another folder, drag it (or any
  track in it) onto the window; it is remembered.
  Sound: pick the output (and a headphone output for cueing, if you have one)
  in Settings > Audio routing & headphone cue. F2 opens the library window.
  Settings: click the gear under the crossfader, or press F4 (also with the
  keyboard hotkeys off); on a gamepad START, then R2.
  In the browser, D-pad / arrow RIGHT opens a folder and LEFT goes up a
  folder, so you can reach music anywhere on your disks.
  Command line: "redwave.exe" [--size WxH] [--fullscreen] [folder]

CONTROLS
  Mouse: each deck has a row of buttons (CUE, play, SYNC, headphones, beat
  jumps, loop, hot cues 1-4); drag VOL, TRIM, EQ and the crossfader; click
  the overview to jump, drag a waveform to scrub. Load a song by dragging it
  from the library window onto a deck, or right-click it > Send to deck A /
  B. At a show you can turn the deck buttons off: Settings > Mouse control
  on the decks (Settings, the library and the gear still work by mouse).
  Gamepad: Xbox / PlayStation / most USB pads, buttons by position like the
  handheld (right = A, bottom = B, top = X, left = Y; Back/View = SELECT).
  Keyboard: press F1 for the keyboard map. Deck A is on the left hand
  (1-4 hot cues, Q SYNC, W LOOP, A CUE, S PLAY, D headphones, Z X C V beat
  jump), deck B on the right (7-0, U, I, J, K, L, M , . /). Arrows:
  crossfader and zoom; Shift + Left / Right loads the selected song; Enter
  opens BROWSE; F11 fullscreen; Esc only backs out, it never quits.
  Typing in chat during a show? Turn the hotkeys off: Settings > Keyboard
  hotkeys, or Enter in the F1 map. The sticks (jog, FX) need a gamepad or MIDI.
  MIDI controllers: plug in, then map them in Settings > Button & MIDI mapping
  with MIDI learn (pick a function, click MIDI LEARN or press S on the
  keyboard or X on a gamepad, then move the control). On the Pioneer
  DDJ-FLX4 only the BEAT FX section works out of the box; everything else is
  set once with MIDI learn and then saved.
  Full list: CONTROLS.md

RECAPS
  Redwave keeps a list of the songs you play (history.jsonl in the folder
  below). tools\redwave_recap.py turns it into a recap file for a show, a
  week, a month or a year, to give to an AI chat or to make recap cards. It
  needs Python 3.8 or newer; see RECAPS.md. Your own song ratings: click the
  stars in the library window's RATING column.

BUGS & IDEAS
  Found a bug, or have an idea? Please open an issue on the Redwave GitHub
  repo, with what you were doing and the log.txt from the folder below.
  Thank you!

FILES
  Settings, mapping, analysis cache and log.txt:
  %APPDATA%\decks4all\  (the decks4all name is kept for compatibility)

LICENSE
  Redwave is free software under the GNU GPL, version 3 or later (see LICENSE).
  The complete source code: https://github.com/Aika-vrdj/redwave
  (this release: tag v1.3.1, also as a source archive on its Releases page).
  Built-in parts and their licences: THIRD_PARTY.md, LICENSE-SDL2.txt,
  LICENSE.font-barlow.txt and LICENSE-MinGW-w64-runtime.txt.
