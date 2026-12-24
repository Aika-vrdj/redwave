# Third-party components

Redwave is a modified version of decks4all by Kim Schultz; modified for
Redwave by Aika, 2026 (see CHANGES-REDWAVE.md).

The libraries below are also listed in the app under Settings > Credits; the
Windows toolchain runtimes and Windows' own DLLs only here.

| Component | Used for | Where | Licence |
|--|--|--|--|
| SDL2 (Sam Lantinga and contributors) | window, graphics, audio, gamepads, keyboard | handheld and Linux: the system's SDL2 at run time; Windows and macOS: linked statically into the app; headers + aarch64 library to link against in `cross/` | zlib licence (`cross/LICENSE-SDL2.txt`) |
| dr_mp3, dr_flac, dr_wav (dr_libs, David Reid) | MP3 / FLAC / WAV / AIFF decoding | `third_party/dr_*.h` | public domain (Unlicense) or MIT-0, see the end of each file |
| Rubber Band Library 4.0.0 (Chris Cannam, Particular Programs Ltd) | key lock and key shift (Settings > Key engine: RUBBER BAND) | `third_party/rubberband/`: the live pitch shifter and what it needs, files unmodified, compiled through `src/rbshift.cpp` with the built-in FFT and resampler. From https://breakfastquay.com/files/releases/rubberband-4.0.0.tar.bz2 (sha256 `af050313ee63bc18b35b2e064e5dce05b276aaf6d1aa2b8a82ced1fe2f8028e9`) | GPL-2.0-or-later (`third_party/rubberband/COPYING`); used here under GPL-3.0 |
| stb_truetype (Sean Barrett) | font rendering | `third_party/stb_truetype.h` | public domain or MIT, see the end of the file |
| stb_image_write (Sean Barrett) | screenshots in the offline test mode | `third_party/stb_image_write.h` | public domain or MIT, see the end of the file |
| Barlow Condensed font (Jeremy Tribby) | all text | `assets/*.ttf`, embedded in `src/fonts.c` | SIL Open Font License 1.1 (`assets/OFL.txt`, `port/decks4all/LICENSE.font-barlow.txt`) |
| MinGW-w64 runtime and winpthreads (the mingw-w64 project; parts by Lockless Inc. and others) | the C runtime start-up and threads of the Windows exe | linked statically into `redwave.exe` by the MSYS2 UCRT64 toolchain (mingw-w64 14.0.0) | BSD / MIT-style notices, shipped as `LICENSE-MinGW-w64-runtime.txt` (`platform/windows/`) |
| GCC runtime libraries: libgcc, libstdc++ (the GCC project) | C++ support for the Rubber Band file, low-level helpers | linked statically into `redwave.exe` (GCC 16.2.0) | GPL-3.0 with the GCC Runtime Library Exception 3.1 (no notice required) |
| Windows Media Foundation, WinMM, Direct Input and other Windows DLLs (Microsoft) | MP4 / M4A / AAC / WMA / WebM / Opus / Ogg decoding, MIDI, audio, input | part of Windows, not shipped; loaded from the system | system libraries (GPL system-library exception) |
| PortMaster (the PortMaster team) | launcher conventions, gptokeyb on handhelds | not shipped; the port uses the handheld's PortMaster | MIT |

Operating system interfaces used directly (no extra libraries): ALSA raw
MIDI device files on Linux, WinMM on Windows, CoreMIDI on macOS.

Build tools (not shipped): GCC, the MinGW-w64 cross compiler, zig (for the
old-glibc Linux build), Apple clang.

The app icon (`platform/icons/`) was made for this project.
