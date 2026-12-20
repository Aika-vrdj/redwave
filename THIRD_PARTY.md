# Third-party components

Everything below is also listed in the app under Settings > Credits.

| Component | Used for | Where | Licence |
|--|--|--|--|
| SDL2 (Sam Lantinga and contributors) | window, graphics, audio, gamepads, keyboard | handheld and Linux: the system's SDL2 at run time; Windows and macOS: linked statically into the app; headers + aarch64 library to link against in `cross/` | zlib licence (`cross/LICENSE-SDL2.txt`) |
| dr_mp3, dr_flac, dr_wav (dr_libs, David Reid) | MP3 / FLAC / WAV / AIFF decoding | `third_party/dr_*.h` | public domain (Unlicense) or MIT-0, see the end of each file |
| Rubber Band Library 4.0.0 (Chris Cannam, Particular Programs Ltd) | key lock and key shift (Settings > Key engine: RUBBER BAND) | `third_party/rubberband/`: the live pitch shifter and what it needs, files unmodified, compiled through `src/rbshift.cpp` with the built-in FFT and resampler. From https://breakfastquay.com/files/releases/rubberband-4.0.0.tar.bz2 (sha256 `af050313ee63bc18b35b2e064e5dce05b276aaf6d1aa2b8a82ced1fe2f8028e9`) | GPL-2.0-or-later (`third_party/rubberband/COPYING`); used here under GPL-3.0 |
| stb_truetype (Sean Barrett) | font rendering | `third_party/stb_truetype.h` | public domain or MIT, see the end of the file |
| stb_image_write (Sean Barrett) | screenshots in the offline test mode | `third_party/stb_image_write.h` | public domain or MIT, see the end of the file |
| Barlow Condensed font (Jeremy Tribby) | all text | `assets/*.ttf`, embedded in `src/fonts.c` | SIL Open Font License 1.1 (`assets/OFL.txt`, `port/decks4all/LICENSE.font-barlow.txt`) |
| PortMaster (the PortMaster team) | launcher conventions, gptokeyb on handhelds | not shipped; the port uses the handheld's PortMaster | MIT |

Operating system interfaces used directly (no extra libraries): ALSA raw
MIDI device files on Linux, WinMM on Windows, CoreMIDI on macOS.

Build tools (not shipped): GCC, the MinGW-w64 cross compiler, zig (for the
old-glibc Linux build), Apple clang.

The app icon (`platform/icons/`) was made for this project.
