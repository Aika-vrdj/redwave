# Redwave -- a modified version of decks4all 1.0 by Kim Schultz (C11 + SDL2)
# Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md). The Windows
# build is redwave.exe in dist/redwave-<ver>-Windows.zip. The Linux, macOS and
# PortMaster binaries, packages and folders keep the decks4all name (launcher
# scripts and PortMaster setups carry over), and so does the data folder
# (%APPDATA%\decks4all, ~/.local/share/decks4all) for compatibility.
# Made for 720x720 Linux handhelds (PortMaster); also runs on Linux, Windows
# and macOS desktops. See BUILDING.md for the long version.
#
#   make host       quick desktop build for this machine (needs sdl2-config)
#   make test       offline smoke test of the host build (screenshots, no audio device)
#
#   make aarch64    handheld binary   build/decks4all.aarch64        (aarch64-linux-gnu-gcc, SDL2 in cross/)
#   make port       PortMaster zip    dist/decks4all-1.0-PortMaster.zip
#   make linux      Linux x86_64      dist/decks4all-1.0-Linux-x86_64.tar.gz
#                   (built with `zig cc` against glibc 2.27 when zig is available, else gcc)
#   make windows    Windows x64       build/win/redwave.exe + dist/redwave-1.3.0-Windows.zip
#                   (x86_64-w64-mingw32-gcc; run `make fetch-sdl-windows` once first)
#   make macos      run ON A MAC:     build/mac/decks4all.app + build/mac/decks4all-1.0-macOS-<arch>.zip
#   make source     source archives   dist/decks4all-1.0-source.zip / .tar.gz, and the Mac build kit
#                                     dist/decks4all-1.0-macOS.zip (source + "Build on Mac.command")
#   make dist       port + linux + windows + source
#   make clean

# decks4all base version; the Linux / macOS / PortMaster packages stay decks4all-$(VERSION)
VERSION = 1.0
# Redwave version (keep in step with platform/windows/decks4all.rc); the Windows package
RW_VERSION = 1.3.0
RW_NAME    = redwave-$(RW_VERSION)
SRC = src/main.c src/engine.c src/track.c src/analysis.c src/library.c src/ui.c \
      src/settings.c src/fx.c src/editor.c src/mapping.c src/fonts.c src/third.c src/plat.c \
      src/sampler.c src/nowplaying.c src/helper.c src/midiout.c src/crates.c src/keys.c src/feeds.c \
      src/songs.c src/ratings.c src/mfdec.c src/limiter.c src/keyrb.c
HDR = src/od2.h src/plat.h src/keyrb.h src/rbshift.h
# the one C++ file: the Rubber Band Library (third_party/rubberband) behind a C interface.
# Compiled on its own, then linked by the C compiler with the C++ runtime (static on Windows).
RB_SRC  = src/rbshift.cpp
RB_DEP  = $(RB_SRC) src/rbshift.h $(wildcard third_party/rubberband/*/*.h third_party/rubberband/*/*.cpp third_party/rubberband/*/*/*.h third_party/rubberband/*/*/*.cpp)
CXXFLAGS ?= -O3
CXXFLAGS += -std=gnu++11 -Wall

CFLAGS  ?= -O2
CFLAGS  += -fno-math-errno -std=gnu11 -Wall -Wno-misleading-indentation -Wno-unused-function
CC      ?= gcc
CC_ARM  ?= aarch64-linux-gnu-gcc
STRIP_ARM ?= aarch64-linux-gnu-strip
CXX_ARM ?= aarch64-linux-gnu-g++
CXX_HOST ?= g++
CC_WIN  ?= x86_64-w64-mingw32-gcc
CXX_WIN ?= $(CC_WIN:gcc=g++)
WINDRES ?= x86_64-w64-mingw32-windres
STRIP_WIN ?= x86_64-w64-mingw32-strip
ARM_INC ?= cross/include
ARM_LIB ?= cross/lib
WIN_SDL ?= cross/windows/SDL2-2.32.10/x86_64-w64-mingw32
WIN_SDL_URL = https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.tar.gz
ZIG     ?= $(shell command -v zig 2>/dev/null || (python3 -c "import ziglang" 2>/dev/null && echo "python3 -m ziglang"))
MUSIC   ?= $(HOME)/Music
NAME    = decks4all-$(VERSION)

.PHONY: host aarch64 port linux windows macos source dist test clean fetch-sdl-windows print-src print-rb

print-src:                     # used by platform/macos/build_macos.sh
	@echo $(SRC)
print-rb:
	@echo $(RB_SRC)

# ---- this machine ------------------------------------------------------------------
host: build/decks4all.host
build/decks4all.host: $(SRC) $(HDR) $(RB_DEP)
	mkdir -p build
	$(CXX_HOST) $(CXXFLAGS) -c $(RB_SRC) -o build/rbshift.host.o
	$(CC) $(CFLAGS) -o $@ $(SRC) build/rbshift.host.o $$(sdl2-config --cflags --libs) -lstdc++ -lm -lpthread

test: build/decks4all.host
	OD2_TEST=1 OD2_MUSIC="$(MUSIC)" OD2_DATA=build/testdata OD2_WAIT_LIBRARY=1 OD2_SECONDS=8 \
	  OD2_SCRIPT="0:browser=1,1:shot=build/browser.png" SDL_VIDEODRIVER=dummy ./build/decks4all.host

# ---- handheld (PortMaster) ---------------------------------------------------------
aarch64: build/decks4all.aarch64
build/decks4all.aarch64: $(SRC) $(HDR) $(RB_DEP)
	mkdir -p build
	$(CXX_ARM) $(CXXFLAGS) -mcpu=cortex-a35 -c $(RB_SRC) -o build/rbshift.aarch64.o
	ln -sf libSDL2-2.0.so.0 $(ARM_LIB)/libSDL2.so
	$(CC_ARM) $(CFLAGS) -mcpu=cortex-a35 -I$(ARM_INC) -I$(ARM_INC)/SDL2 -D_REENTRANT \
	  -o $@ $(SRC) build/rbshift.aarch64.o -L$(ARM_LIB) -lSDL2 -static-libgcc -Wl,-Bstatic -lstdc++ -Wl,-Bdynamic -lm -lpthread -Wl,--as-needed
	$(STRIP_ARM) $@

port: build/decks4all.aarch64
	rm -rf build/port && mkdir -p build/port dist
	cp -r port/. build/port/
	cp build/decks4all.aarch64 build/port/decks4all/
	chmod 755 "build/port/decks4all.sh" build/port/decks4all/decks4all.aarch64
	cd build/port && rm -f ../../dist/$(NAME)-PortMaster.zip && zip -qrX ../../dist/$(NAME)-PortMaster.zip "decks4all.sh" decks4all
	@echo "dist/$(NAME)-PortMaster.zip -- unzip into roms/ports/ (or install with PortMaster)"

# ---- Linux desktop x86_64 ----------------------------------------------------------
# zig cc targets an old glibc (2.27) so the binary runs on most distributions.
# It links against the system's libSDL2-2.0.so.0 (only to resolve names; the
# user's own SDL2 is loaded at run time).
build/linux/decks4all.x86_64: $(SRC) $(HDR) $(RB_DEP)
	mkdir -p build/linux/sdl
	@if [ -n "$(ZIG)" ]; then \
	  cp -L $$(ls /usr/lib/x86_64-linux-gnu/libSDL2-2.0.so.0 /usr/lib64/libSDL2-2.0.so.0 /usr/lib/libSDL2-2.0.so.0 2>/dev/null | head -1) build/linux/sdl/libSDL2-2.0.so.0 && \
	  ln -sf libSDL2-2.0.so.0 build/linux/sdl/libSDL2.so && \
	  echo "zig cc (glibc 2.27)" && \
	  $(ZIG) c++ -target x86_64-linux-gnu.2.27 $(CXXFLAGS) -c $(RB_SRC) -o build/linux/rbshift.o && \
	  $(ZIG) cc -target x86_64-linux-gnu.2.27 $(CFLAGS) -I$(ARM_INC) -I$(ARM_INC)/SDL2 -D_REENTRANT \
	    -o $@ $(SRC) build/linux/rbshift.o -Lbuild/linux/sdl -lSDL2 -lc++ -lm -lpthread; \
	else \
	  echo "zig not found: gcc build, needs this machine's glibc or newer"; \
	  $(CXX_HOST) $(CXXFLAGS) -c $(RB_SRC) -o build/linux/rbshift.o && \
	  $(CC) $(CFLAGS) -o $@ $(SRC) build/linux/rbshift.o $$(sdl2-config --cflags --libs) -lstdc++ -lm -lpthread; \
	fi
	strip $@

linux: build/linux/decks4all.x86_64
	rm -rf build/linux/pkg && mkdir -p "build/linux/pkg/decks4all" dist
	cp build/linux/decks4all.x86_64 "build/linux/pkg/decks4all/decks4all"
	cp platform/linux/decks4all.sh platform/linux/install-desktop-entry.sh platform/linux/README-Linux.txt \
	   platform/icons/decks4all.png port/decks4all/CONTROLS.md THIRD_PARTY.md "build/linux/pkg/decks4all/"
	cp port/decks4all/LICENSE.font-barlow.txt cross/LICENSE-SDL2.txt "build/linux/pkg/decks4all/"
	chmod 755 "build/linux/pkg/decks4all/decks4all" "build/linux/pkg/decks4all/"*.sh
	cd build/linux/pkg && tar --owner=0 --group=0 -czf ../../../dist/$(NAME)-Linux-x86_64.tar.gz decks4all
	@echo "dist/$(NAME)-Linux-x86_64.tar.gz"

# ---- Windows x64 -------------------------------------------------------------------
# One self-contained .exe: SDL2 linked statically, only Windows' own DLLs needed.
fetch-sdl-windows:
	mkdir -p cross/windows && cd cross/windows && curl -fsSLo sdl2-mingw.tar.gz $(WIN_SDL_URL) && tar xzf sdl2-mingw.tar.gz && rm sdl2-mingw.tar.gz

build/win/redwave.exe: $(SRC) $(HDR) $(RB_DEP) platform/windows/decks4all.rc platform/windows/decks4all.manifest
	@[ -d "$(WIN_SDL)" ] || { echo "SDL2 for Windows missing: run 'make fetch-sdl-windows'"; exit 1; }
	mkdir -p build/win
	$(WINDRES) platform/windows/decks4all.rc -O coff -o build/win/decks4all-res.o
	$(CXX_WIN) $(CXXFLAGS) -c $(RB_SRC) -o build/win/rbshift.o
	$(CC_WIN) $(CFLAGS) -I$(WIN_SDL)/include -I$(WIN_SDL)/include/SDL2 -o $@ $(SRC) build/win/rbshift.o build/win/decks4all-res.o \
	  -L$(WIN_SDL)/lib -lmingw32 -lSDL2main -Wl,-Bstatic -lSDL2 -Wl,-Bdynamic -mwindows -lm \
	  -ldinput8 -ldxguid -ldxerr8 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lshell32 \
	  -lsetupapi -lversion -luuid -lmfplat -lmfreadwrite -lmfuuid \
	  -static-libgcc -Wl,-Bstatic -lstdc++ -lwinpthread -Wl,-Bdynamic
	$(STRIP_WIN) $@

windows: build/win/redwave.exe
	rm -rf build/win/pkg && mkdir -p "build/win/pkg/redwave" dist
	cp build/win/redwave.exe "build/win/pkg/redwave/redwave.exe"
	cp LICENSE platform/windows/README-Windows.txt port/decks4all/CONTROLS.md THIRD_PARTY.md \
	   port/decks4all/LICENSE.font-barlow.txt cross/LICENSE-SDL2.txt platform/windows/LICENSE-MinGW-w64-runtime.txt \
	   "build/win/pkg/redwave/"
	mkdir -p "build/win/pkg/redwave/tools"
	cp tools/redwave_recap.py "build/win/pkg/redwave/tools/"
	cp docs/RECAPS.md "build/win/pkg/redwave/"
	cd build/win/pkg && rm -f ../../../dist/$(RW_NAME)-Windows.zip && zip -qrX ../../../dist/$(RW_NAME)-Windows.zip "redwave"
	@echo "dist/$(RW_NAME)-Windows.zip"

# ---- macOS (run on a Mac) ----------------------------------------------------------
macos:
	./platform/macos/build_macos.sh

# ---- source archives + the Mac build kit ----------------------------------------
# Everything needed to build: the committed files only (git archive), so no .git,
# build output, downloaded SDL2 or private untracked notes end up in the archive.
source:
	rm -rf build/src && mkdir -p build/src/$(NAME) dist
	git archive --format=tar HEAD | (cd build/src/$(NAME) && tar xf -)
	cd build/src && rm -f ../../dist/$(NAME)-source.tar.gz ../../dist/$(NAME)-source.zip ../../dist/$(NAME)-macOS.zip && \
	  tar --owner=0 --group=0 -czf ../../dist/$(NAME)-source.tar.gz $(NAME) && \
	  zip -qrX ../../dist/$(NAME)-source.zip $(NAME) && \
	  mv $(NAME) $(NAME)-macOS && zip -qrX ../../dist/$(NAME)-macOS.zip $(NAME)-macOS
	@echo "dist/$(NAME)-source.tar.gz, dist/$(NAME)-source.zip, dist/$(NAME)-macOS.zip"

dist: port linux windows source

clean:
	rm -rf build dist
