/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* Platform layer: everything that differs between Linux handhelds, Linux
 * desktops, Windows and macOS lives here, so the rest of the code is plain C
 * plus SDL2.
 *
 *   folders        plat_mkdir, plat_replace_file, plat_data_dir, plat_music_dir
 *   threads        plat_lower_thread (background analysis / library scan)
 *   mode           plat_desktop: 0 when started by the PortMaster launcher
 *   MIDI input     plat_midi_open / plat_midi_read / plat_midi_close
 *                    Linux   ALSA raw-MIDI device files (/dev/snd/midiC*D*)
 *                    Windows WinMM (midiIn*), bytes queued from its callback
 *                    macOS   CoreMIDI, every source connected to one port
 *
 *   MIDI output    plat_midi_out_open / plat_midi_send / plat_midi_send_sysex /
 *                  plat_midi_out_close (controller lights; main thread only)
 *                    Windows WinMM (midiOut*), the port named like the input
 *                    Linux   the same raw-MIDI file, when it opens read / write
 *                    macOS   not yet (stubs)
 *                  Never opens a port in test mode (OD2_TEST): tests use a
 *                  fake output in midiout.c instead.
 * MIDI backends only deliver raw MIDI bytes; parsing, learning and actions
 * are in mapping.c. To add a platform, implement the four plat_midi_*
 * functions (or leave the stubs at the bottom: the app then simply has no
 * MIDI) and the folder helpers.
 */
#define _GNU_SOURCE
#if defined(_WIN32) && (!defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0601)
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0601                           /* Windows 7+: SHGetKnownFolderPath (the Music folder) */
#endif
#include "od2.h"
#include "plat.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <shlobj.h>
#  include <knownfolders.h>
#  include <mmsystem.h>
#  include <direct.h>
#  include <io.h>
#elif defined(__APPLE__)
#  if !defined(OD2_NO_MIDI)
#    include <CoreMIDI/CoreMIDI.h>
#  endif
#  include <unistd.h>
#else
#  include <fcntl.h>
#  include <glob.h>
#  include <unistd.h>
#  include <sys/resource.h>
#  include <sys/syscall.h>
#endif

/* ---- mode ----------------------------------------------------------------------- */
int plat_desktop(void) {
    /* The PortMaster launcher always exports OD2_DATA (and the pad layout);
     * started any other way we behave like a desktop app. OD2_DESKTOP=0/1 forces it. */
    const char *f = getenv("OD2_DESKTOP");
    if (f && *f) return atoi(f) != 0;
    return getenv("OD2_DATA") == NULL;
}

/* ---- one running copy per data folder --------------------------------------------- */
#if defined(_WIN32)
WINBASEAPI DWORD WINAPI GetFinalPathNameByHandleA(HANDLE, LPSTR, DWORD, DWORD);   /* (the headers hide it at the Windows version set here) */
#define INST_WAIT_MS 5000                              /* an older copy that is closing gets this long */
/* The lock is a named mutex, owned until the process ends: Windows lets go of it however that
 * happens, so a crash leaves nothing behind. Anything that fails here means: start. */
int plat_single_instance(const char *dir, const char *title, const char **note) {
    char path[1200], name[64]; *note = NULL;
    /* the folder's real path, so every way of writing it gives the same name */
    HANDLE d = CreateFileA(dir, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD l = d == INVALID_HANDLE_VALUE ? 0 : GetFinalPathNameByHandleA(d, path, sizeof path, 0);
    if (d != INVALID_HANDLE_VALUE) CloseHandle(d);
    if (!l || l >= sizeof path) l = GetFullPathNameA(dir, sizeof path, path, NULL);
    if (!l || l >= sizeof path) { *note = "guard: no path for the data folder, not guarded"; return 1; }
    CharLowerA(path);
    unsigned long long h = 1469598103934665603ull;
    for (const char *p = path; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ull;
    snprintf(name, sizeof name, "Local\\Redwave-%016llx", h);
    HANDLE m = CreateMutexA(NULL, FALSE, name);
    if (!m) { *note = "guard: no mutex, not guarded"; return 1; }
    /* the owner's process id, to see it end */
    strcat(name, "-pid");
    HANDLE sh = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(DWORD), name);
    volatile DWORD *pid = sh ? (volatile DWORD *)MapViewOfFile(sh, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DWORD)) : NULL;
    HANDLE old = pid && *pid ? OpenProcess(SYNCHRONIZE, FALSE, *pid) : NULL;
    DWORD r = WaitForSingleObject(m, 0);
    if (r == WAIT_TIMEOUT) {
        r = WaitForSingleObject(m, INST_WAIT_MS);
        *note = r == WAIT_TIMEOUT ? NULL : "guard: waited for an older copy to close";
    }
    while (r == WAIT_TIMEOUT) {
        /* the other window is left where it is: raising it here could put it over the message.
         * A hidden topmost owner keeps the message on top of every app, also when Windows
         * does not let it take the focus (MB_TOPMOST alone does nothing then) */
        HWND own = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, "STATIC", title, WS_POPUP, 0, 0, 0, 0, NULL, NULL, NULL, NULL);
        char t[640];
        snprintf(t, sizeof t, "%s is already open.\n\n"
                 "Close it first, then press Try Again. If it is frozen, end it in Task Manager (Ctrl+Shift+Esc).\n\n"
                 "Continue starts a second copy anyway. Both will then react to the controller.", title);
        int b = MessageBoxA(own, t, title, MB_CANCELTRYCONTINUE | MB_DEFBUTTON2 | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
        if (own) DestroyWindow(own);
        r = WaitForSingleObject(m, b == IDCANCEL ? 0 : b == IDTRYAGAIN ? 1000 : 0);
        if (b == IDCANCEL) { if (r != WAIT_TIMEOUT) ReleaseMutex(m); return 0; }
        if (r != WAIT_TIMEOUT) *note = "guard: the older copy has closed";
        else if (b != IDTRYAGAIN) { *note = "guard: another copy is running, started anyway"; return 1; }   /* (also when the box could not be shown) */
    }
    if (old) WaitForSingleObject(old, 2000);           /* the lock goes first: its files and ports are free once the process is gone */
    if (r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) *note = "guard: the wait failed, not guarded";
    else if (pid) *pid = GetCurrentProcessId();
    return 1;                                          /* the handles stay open until the process ends */
}
#else
int plat_single_instance(const char *dir, const char *title, const char **note) { (void)dir; (void)title; *note = NULL; return 1; }
#endif

/* ---- folders -------------------------------------------------------------------- */
int plat_mkdir(const char *path) {
#if defined(_WIN32)
    return _mkdir(path);
#else
    return mkdir(path, 0755);
#endif
}

int plat_replace_file(const char *tmp, const char *dst) {
#if defined(_WIN32)
    /* rename() refuses to overwrite on Windows */
    if (MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 0;
    remove(tmp); return -1;
#else
    if (rename(tmp, dst) == 0) return 0;
    unlink(tmp); return -1;
#endif
}

int plat_move_file(const char *from, const char *to) {
#if defined(_WIN32)
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
#else
    return rename(from, to);
#endif
}

int plat_sync_file(FILE *f) {
    if (fflush(f) != 0) return -1;
#if defined(_WIN32)
    return _commit(_fileno(f));
#else
    return fsync(fileno(f));
#endif
}

char *plat_read_shared(const char *path, long max, long *len) {
    *len = -1;
#if defined(_WIN32)
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0) { CloseHandle(h); return NULL; }
    if (sz.QuadPart > max) { CloseHandle(h); *len = -2; return NULL; }
    char *b = malloc((size_t)sz.QuadPart + 1);
    if (!b) { CloseHandle(h); return NULL; }
    DWORD got = 0; long n = 0;
    while (n < (long)sz.QuadPart && ReadFile(h, b + n, (DWORD)(sz.QuadPart - n), &got, NULL) && got > 0) n += (long)got;
    CloseHandle(h);
    if (n != (long)sz.QuadPart) { free(b); return NULL; }   /* short read: "cannot read", tried again */
#else
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    struct stat st;
    if (fstat(fileno(f), &st) != 0) { fclose(f); return NULL; }
    if (st.st_size > max) { fclose(f); *len = -2; return NULL; }
    char *b = malloc((size_t)st.st_size + 1);
    if (!b) { fclose(f); return NULL; }
    long n = (long)fread(b, 1, (size_t)st.st_size, f);
    fclose(f);
    if (n != (long)st.st_size) { free(b); return NULL; }
#endif
    b[n] = 0; *len = n;
    return b;
}

long plat_handle_count(void) {
#if defined(_WIN32)
    DWORD n = 0;
    return GetProcessHandleCount(GetCurrentProcess(), &n) ? (long)n : -1;
#else
    return -1;
#endif
}

uint64_t plat_file_stamp(const char *path) {
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return 0;
    uint64_t t = (uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
    uint64_t s = (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
#else
    struct stat st;
    if (stat(path, &st) != 0) return 0;
#  if defined(__APPLE__)
    uint64_t t = (uint64_t)st.st_mtimespec.tv_sec * 1000000000u + (uint64_t)st.st_mtimespec.tv_nsec;
#  else
    uint64_t t = (uint64_t)st.st_mtim.tv_sec * 1000000000u + (uint64_t)st.st_mtim.tv_nsec;
#  endif
    uint64_t s = (uint64_t)st.st_size;
#endif
    uint64_t h = t * 0x9E3779B97F4A7C15ull ^ (s + 0x632BE59BD9B4E019ull);
    return h ? h : 1;
}

int plat_is_link(const char *path) {
#if defined(_WIN32)
    DWORD a = GetFileAttributesA(path);               /* the manifest makes the A calls UTF-8 */
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
#endif
}

void plat_data_dir(char *out, size_t n) {
    /* desktop: the per-user app folder
     *   Windows  %APPDATA%\decks4all
     *   macOS    ~/Library/Application Support/decks4all
     *   Linux    ~/.local/share/decks4all  */
#ifdef RW_TEST_BUILD
    /* test builds keep their own folder (%APPDATA%\redwave-test), however they are started */
    char *p = SDL_GetPrefPath("", "redwave-test");
#else
    char *p = SDL_GetPrefPath("", "decks4all");
#endif
    if (!p) { snprintf(out, n, "./data"); return; }
    size_t l = strlen(p);
    while (l && (p[l - 1] == '/' || p[l - 1] == '\\')) p[--l] = 0;
    snprintf(out, n, "%s", p); SDL_free(p);

    /* builds before the rename kept their files in decks4all/OpenDeck 2 Tracks:
     * move settings, mapping, music folder and analysis cache up one level */
    char old[1100], a[1200], b[1200]; struct stat st;
    snprintf(old, sizeof old, "%s/OpenDeck 2 Tracks", out);
    snprintf(a, sizeof a, "%s/settings.conf", out);
    if (stat(old, &st) != 0 || stat(a, &st) == 0) return;
    static const char *const keep[] = { "settings.conf", "mapping.conf", "music_dir.txt", "cache" };
    for (int i = 0; i < 4; i++) {
        snprintf(a, sizeof a, "%s/%s", old, keep[i]);
        snprintf(b, sizeof b, "%s/%s", out, keep[i]);
        if (stat(a, &st) == 0 && stat(b, &st) != 0) rename(a, b);
    }
}

void plat_music_dir(char *out, size_t n) {
#if defined(_WIN32)
    /* Windows' own Music folder (FOLDERID_Music: also when moved, e.g. into OneDrive or to another
     * drive), as UTF-8 like every path here; else %USERPROFILE%\Music as before */
    PWSTR w = NULL;
    int ok = 0;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Music, 0, NULL, &w)) && w) {
        int k = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL);
        struct stat st;
        ok = k > 1 && stat(out, &st) == 0 && (st.st_mode & S_IFDIR);
    }
    if (w) CoTaskMemFree(w);
    if (ok) return;
    const char *h = getenv("USERPROFILE");
    snprintf(out, n, "%s\\Music", h && *h ? h : ".");
#else
    const char *h = getenv("HOME");
    snprintf(out, n, "%s/Music", h && *h ? h : ".");
#endif
}

/* the top of the folder tree on Windows: one entry per drive letter */
int plat_drives(char (*out)[8], int max) {
#if defined(_WIN32)
    DWORD m = GetLogicalDrives(); int n = 0;
    for (int i = 0; i < 26 && n < max; i++) if (m & (1u << i)) snprintf(out[n++], 8, "%c:/", 'A' + i);
    return n;
#else
    (void)out; (void)max; return 0;
#endif
}

/* ---- threads -------------------------------------------------------------------- */
void plat_lower_thread(int niceness) {
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
#if defined(__linux__)
    /* SDL's LOW is not enough on 4 small cores: also renice this thread so
     * analysis never competes with the audio and render threads */
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), niceness);
#else
    (void)niceness;
#endif
}

/* ---- MIDI: byte queue shared by the callback-based backends ------------------- */
#if defined(OD2_NO_MIDI)
#  define OD2_MIDI_NONE 1                           /* build without MIDI (any platform) */
#endif

#if !defined(OD2_MIDI_NONE) && (defined(_WIN32) || defined(__APPLE__))
#define MQ 4096                                      /* power of two */
static uint8_t g_mq[MQ];
static _Atomic unsigned g_mq_w, g_mq_r;
static _Atomic int g_m_gone;
static void mq_push(const uint8_t *b, int n) {        /* MIDI thread (single producer) */
    unsigned w = atomic_load_explicit(&g_mq_w, memory_order_relaxed);
    unsigned r = atomic_load_explicit(&g_mq_r, memory_order_acquire);
    for (int i = 0; i < n && w - r < MQ; i++) g_mq[w++ & (MQ - 1)] = b[i];
    atomic_store_explicit(&g_mq_w, w, memory_order_release);
}
static int mq_pop(uint8_t *b, int max) {               /* UI thread (single consumer) */
    unsigned r = atomic_load_explicit(&g_mq_r, memory_order_relaxed);
    unsigned w = atomic_load_explicit(&g_mq_w, memory_order_acquire);
    int n = 0;
    while (r != w && n < max) b[n++] = g_mq[r++ & (MQ - 1)];
    atomic_store_explicit(&g_mq_r, r, memory_order_release);
    return n;
}
static int wants(const char *name) {                  /* OD2_MIDI_DEV: part of a device name */
    const char *f = getenv("OD2_MIDI_DEV");
    return !f || !*f || (name && strstr(name, f));
}
#endif

/* ---- MIDI: which ports may be opened (all backends) -------------------------------
 * Virtual / loop-back ports (loopMIDI, Mixxx's own ports, ALSA "MIDI Through",
 * "Virtual ...", the GS Wavetable synth) are never picked on their own: lights
 * sent to a loop-back port come straight back in as button presses. They open
 * only when OD2_MIDI_DEV names them, and then as an input only. An output opens
 * only when OD2_MIDI_DEV is set, or for a controller midiout.c knows (FLX4).
 * Ports named in the midi_ignore setting count as virtual too.
 * filter: the OD2_MIDI_DEV value (NULL / "" = none). No I/O: the tests call it. */
static int has_ci(const char *s, const char *w) {
    size_t n = strlen(w);
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && s[i] && (s[i] | 32) == (w[i] | 32)) i++;
        if (i == n) return 1;
    }
    return 0;
}
/* Redwave: midi_ignore in settings.conf ("name1;name2;..."): the user's own
 * virtual ports, which can have any name. A port whose name contains one of
 * them (case-insensitive) counts as virtual. Set once by settings_load(). */
#define MIDI_IGNORE_MAX 16
static char g_ignore[MIDI_IGNORE_MAX][64];
static int  g_nignore;
void plat_midi_set_ignore(const char *list) {
    g_nignore = 0;
    for (const char *p = list ? list : ""; *p && g_nignore < MIDI_IGNORE_MAX; ) {
        size_t n = strcspn(p, ";");
        const char *a = p, *b = p + n;
        while (a < b && (*a == ' ' || *a == '\t')) a++;
        while (b > a && (b[-1] == ' ' || b[-1] == '\t')) b--;
        if (b > a) {
            size_t k = (size_t)(b - a) < sizeof g_ignore[0] ? (size_t)(b - a) : sizeof g_ignore[0] - 1;
            memcpy(g_ignore[g_nignore], a, k); g_ignore[g_nignore][k] = 0; g_nignore++;
        }
        p += n; if (*p) p++;
    }
}
int plat_midi_port_virtual(const char *name) {
    /* loop-back drivers and apps (Mixxx's own ports too), and the four configured
     * feed ports: never auto-picked, never a light output */
    static const char *V[] = { "loopMIDI", "Mixxx", "MIDI Through", "Virtual", "Wavetable", "VirMIDI" };
    for (size_t i = 0; i < sizeof V / sizeof V[0]; i++) if (has_ci(name, V[i])) return 1;
    for (int i = 0; i < g_nignore; i++) if (has_ci(name, g_ignore[i])) return 1;   /* midi_ignore */
    return plat_midi_port_feed(name);
}
/* Redwave: the stream feed port names, settings.conf feed_port_bpm / _samplers /
 * _hud / _lights (bounded, trimmed; empty = the default). Set once by settings_load()
 * before the first MIDI poll and only read on the main thread afterwards. */
const char *const PLAT_FEED_DEFAULT[PLAT_FEEDS] = { "RedWave BPM", "RedWave Samplers", "RedWave HUD", "RedWave Lights" };
static char g_feed_name[PLAT_FEEDS][PLAT_FEED_NAME_MAX] = { "RedWave BPM", "RedWave Samplers", "RedWave HUD", "RedWave Lights" };
void plat_midi_set_feed_ports(const char *const names[PLAT_FEEDS]) {
    for (int s = 0; s < PLAT_FEEDS; s++) {
        const char *a = names && names[s] ? names[s] : "", *b;
        while (*a == ' ' || *a == '\t') a++;
        b = a + strlen(a);
        while (b > a && (b[-1] == ' ' || b[-1] == '\t')) b--;
        size_t k = (size_t)(b - a);
        if (k > PLAT_FEED_NAME_MAX - 1) {             /* cut, but never inside a UTF-8 character */
            k = PLAT_FEED_NAME_MAX - 1;
            while (k > 0 && ((unsigned char)a[k] & 0xC0) == 0x80) k--;
        }
        memcpy(g_feed_name[s], a, k); g_feed_name[s][k] = 0;
        /* guards: a very short name would match half the ports there are, and a controller's
         * name would make the controller a feed port (refused as input, sent feed bytes) */
        const char *why = !k ? NULL : k < 4 ? "shorter than 4 characters"
                        : midiout_known_controller(g_feed_name[s]) ? "the name of a known controller" : NULL;
        if (why) od2_log("settings: feed port \"%s\" ignored (%s) -- using \"%s\"", g_feed_name[s], why, PLAT_FEED_DEFAULT[s]);
        if (!k || why) snprintf(g_feed_name[s], sizeof g_feed_name[s], "%s", PLAT_FEED_DEFAULT[s]);
    }
}
const char *plat_midi_feed_name(int slot) {
    return slot >= 0 && slot < PLAT_FEEDS ? g_feed_name[slot] : "";
}
/* Redwave: the stream feed ports (the four configured names above). Redwave
 * only ever opens them as outputs, through plat_midi_feed_open() and only while
 * its setting is on. Here they are refused for everything else -- never an input
 * (even when OD2_MIDI_DEV names one: what goes out to loopMIDI comes straight
 * back in), never a light output, never auto-picked. A port whose name contains
 * a configured name (any case) counts. */
int plat_midi_port_feed(const char *name) {
    if (!name || midiout_known_controller(name)) return 0;   /* the controller is never a feed port */
    for (int i = 0; i < PLAT_FEEDS; i++) if (g_feed_name[i][0] && has_ci(name, g_feed_name[i])) return 1;
    return 0;
}
/* Which port slot's feed opens: the exact configured name first, else the first port
 * that contains it (any case). Never a known controller, never a port that is not a
 * feed port, and in the substring pass never a port named exactly as ANOTHER slot
 * ("RedWave" must not grab "RedWave Samplers"). try_open(i) opens port i (1 = ok;
 * NULL = only say which). Returns the index, or -1. No I/O: the tests call it. */
int plat_midi_feed_pick(int slot, const char *const *names, int n, int (*try_open)(int i, void *ctx), void *ctx) {
    if (slot < 0 || slot >= PLAT_FEEDS || !g_feed_name[slot][0]) return -1;
    const char *want = g_feed_name[slot];
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            const char *nm = names[i];
            if (!nm || !*nm || midiout_known_controller(nm) || !plat_midi_port_feed(nm)) continue;
            if (pass == 0) { if (strcmp(nm, want)) continue; }
            else {
                if (!has_ci(nm, want)) continue;
                int other = 0;
                for (int s = 0; s < PLAT_FEEDS; s++) if (s != slot && !strcmp(nm, g_feed_name[s])) other = 1;
                if (other) continue;
            }
            if (!try_open || try_open(i, ctx)) return i;
        }
    return -1;
}
int plat_midi_port_ok(const char *name, int output, const char *filter) {
    if (!name || !*name) return 0;                    /* an empty name would match anything */
    if (plat_midi_port_feed(name)) return 0;          /* stream feeds: only plat_midi_feed_open() */
    int named = filter && *filter;
    if (named && !strstr(name, filter)) return 0;
    if (plat_midi_port_virtual(name)) return named && !output;
    if (!output) return 1;
    return named || midiout_known_controller(name);
}
/* once: set by the caller after its first scan, so each port is logged once.
 * Ports that OD2_MIDI_DEV does not name are left out silently (the user chose). */
/* Choosing the input. OD2_MIDI_DEV set: the first port it names. Unset: a known
 * controller (midiout_known_controller: the FLX4) first; only when none is there,
 * any other non-virtual port (loopMIDI ports can have any name).
 * A known controller that is there but will not open (Mixxx holding it) is never
 * passed over for another port: *busy is set, the caller retries in 2 s.
 * try_open(i) opens port i (1 = ok). Returns the index opened, or -1. */
int plat_midi_pick_input(const char *const *names, int n, const char *filter,
                         int (*try_open)(int i, void *ctx), void *ctx, int *busy) {
    *busy = -1;
    if (filter && *filter) {
        for (int i = 0; i < n; i++) if (plat_midi_port_ok(names[i], 0, filter) && try_open(i, ctx)) return i;
        return -1;
    }
    for (int i = 0; i < n; i++)
        if (plat_midi_port_ok(names[i], 0, NULL) && midiout_known_controller(names[i])) {
            if (try_open(i, ctx)) return i;
            if (*busy < 0) *busy = i;
        }
    if (*busy >= 0) return -1;
    for (int i = 0; i < n; i++)
        if (plat_midi_port_ok(names[i], 0, NULL) && !midiout_known_controller(names[i]) && try_open(i, ctx)) return i;
    return -1;
}
static void busy_log(const char *name, int *said) {    /* once, until it opens */
    if (*said) return;
    *said = 1;
    od2_log("midi: %s is busy (is Mixxx running?) -- trying again every 2 s", name);
}

static void skip_log(const char *what, const char *name, int *once) {
    const char *f = getenv("OD2_MIDI_DEV");
    if (*once || !name || !*name || (f && *f && !strstr(name, f))) return;
    od2_log("midi: skipped %s port \"%s\" (%s)", what, name,
            plat_midi_port_virtual(name) ? (f && *f ? "virtual / loop-back: never an output" : "virtual / loop-back: set OD2_MIDI_DEV to use it")
                                         : "not a known controller: set OD2_MIDI_DEV to send it lights");
}

#define MIDI_OUT_STUBS \
    int  plat_midi_out_open(const char *in_name, char *name, size_t n) { (void)in_name; (void)name; (void)n; return 0; } \
    int  plat_midi_send(const uint8_t *b, int n) { (void)b; (void)n; return -1; } \
    int  plat_midi_send_sysex(const uint8_t *b, int n) { (void)b; (void)n; return -1; } \
    void plat_midi_out_close(void) {}     int  plat_midi_echo_ccs(void) { return 0; }

#if defined(OD2_MIDI_NONE)
int  plat_midi_open(char *name, size_t n) { (void)name; (void)n; return 0; }
int  plat_midi_read(uint8_t *buf, int max) { (void)buf; (void)max; return -1; }
void plat_midi_close(void) {}
MIDI_OUT_STUBS

#elif defined(_WIN32)
/* ---- MIDI: Windows (WinMM) ------------------------------------------------------- */
static HMIDIIN g_hin;
static UINT g_ndev;
static _Atomic unsigned g_sx_at;                     /* timeGetTime() of the last sysex sent (+1, 0 = none) */
static _Atomic int g_echo;                           /* CCs that came in <= 30 ms after it */
static void CALLBACK win_midi_cb(HMIDIIN h, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR p2) {
    (void)h; (void)inst; (void)p2;
    if (msg == MIM_DATA) {
        uint8_t b[3] = { (uint8_t)p1, (uint8_t)(p1 >> 8), (uint8_t)(p1 >> 16) };
        unsigned at = atomic_load_explicit(&g_sx_at, memory_order_relaxed);
        if ((b[0] & 0xF0) == 0xB0 && at && timeGetTime() + 1 - at <= 30) atomic_fetch_add(&g_echo, 1);
        int st = b[0], n = st >= 0xF8 ? 1 : (st & 0xE0) == 0xC0 ? 2 : 3;
        if (st >= 0xF0 && st < 0xF8) n = 1;
        mq_push(b, n);
    } else if (msg == MIM_CLOSE) atomic_store(&g_m_gone, 1);
}
int plat_midi_echo_ccs(void) { return atomic_exchange(&g_echo, 0); }
static int win_try_in(int i, void *ctx) {
    (void)ctx;
    atomic_store(&g_m_gone, 0);
    if (midiInOpen(&g_hin, (UINT)i, (DWORD_PTR)win_midi_cb, 0, CALLBACK_FUNCTION) != MMSYSERR_NOERROR) { g_hin = NULL; return 0; }
    midiInStart(g_hin);
    return 1;
}
int plat_midi_open(char *name, size_t n) {
    static int logged, busy_said;
    UINT cnt = midiInGetNumDevs();
    g_ndev = cnt;
    if (cnt > 64) cnt = 64;
    static char nm[64][MAXPNAMELEN]; const char *names[64];
    for (UINT i = 0; i < cnt; i++) {
        MIDIINCAPSA caps;
        nm[i][0] = 0;
        if (midiInGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR) snprintf(nm[i], sizeof nm[i], "%s", caps.szPname);
        names[i] = nm[i];
        if (!plat_midi_port_ok(nm[i], 0, getenv("OD2_MIDI_DEV"))) skip_log("input", nm[i], &logged);
    }
    logged = 1;
    int busy, got = plat_midi_pick_input(names, (int)cnt, getenv("OD2_MIDI_DEV"), win_try_in, NULL, &busy);
    if (got < 0) { if (busy >= 0) busy_log(names[busy], &busy_said); return 0; }
    busy_said = 0;
    snprintf(name, n, "%s", names[got]);
    return 1;
}
int plat_midi_read(uint8_t *buf, int max) {
    if (!g_hin) return -1;
    if (atomic_load(&g_m_gone) || midiInGetNumDevs() < g_ndev) return -1;   /* unplugged */
    return mq_pop(buf, max);
}
void plat_midi_close(void) {
    if (g_hin) { midiInStop(g_hin); midiInReset(g_hin); midiInClose(g_hin); g_hin = NULL; }
}

/* output: the port with the input's name (the FLX4 has one of each), else one
 * whose name contains it or is contained in it; always within OD2_MIDI_DEV */
static HMIDIOUT g_hout;
static MIDIHDR  g_sx;                                /* one sysex in flight at a time */
static char     g_sx_buf[256];
static int      g_sx_prep;
int plat_midi_out_open(const char *in_name, char *name, size_t n) {
    static int logged;
    if (g_hout) return 1;
    if (getenv("OD2_TEST") || !in_name || !*in_name) return 0;
    UINT cnt = midiOutGetNumDevs();
    for (int pass = 0; pass < 2; pass++)
        for (UINT i = 0; i < cnt; i++) {
            MIDIOUTCAPSA caps;
            if (midiOutGetDevCapsA(i, &caps, sizeof caps) != MMSYSERR_NOERROR || !caps.szPname[0]) continue;
            if (!plat_midi_port_ok(caps.szPname, 1, getenv("OD2_MIDI_DEV"))) { if (pass) skip_log("output", caps.szPname, &logged); continue; }
            int match = pass == 0 ? !strcmp(caps.szPname, in_name)
                                  : strstr(caps.szPname, in_name) != NULL || strstr(in_name, caps.szPname) != NULL;
            if (!match) continue;
            if (midiOutOpen(&g_hout, i, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { g_hout = NULL; continue; }
            snprintf(name, n, "%s", caps.szPname);
            logged = 1;
            return 1;
        }
    logged = 1;
    return 0;
}
int plat_midi_send(const uint8_t *b, int n) {
    if (!g_hout || n < 1 || n > 3) return -1;
    DWORD m = b[0] | (n > 1 ? (DWORD)b[1] << 8 : 0) | (n > 2 ? (DWORD)b[2] << 16 : 0);
    return midiOutShortMsg(g_hout, m) == MMSYSERR_NOERROR ? 0 : -1;
}
/* returns 0 sent, 1 busy (the last one is still going out: skipped), -1 error */
int plat_midi_send_sysex(const uint8_t *b, int n) {
    if (!g_hout || n < 2 || n > (int)sizeof g_sx_buf) return -1;
    if (g_sx_prep) {
        if (!(g_sx.dwFlags & MHDR_DONE)) return 1;
        midiOutUnprepareHeader(g_hout, &g_sx, sizeof g_sx); g_sx_prep = 0;
    }
    memcpy(g_sx_buf, b, (size_t)n);
    memset(&g_sx, 0, sizeof g_sx);
    g_sx.lpData = g_sx_buf; g_sx.dwBufferLength = (DWORD)n; g_sx.dwBytesRecorded = (DWORD)n;
    if (midiOutPrepareHeader(g_hout, &g_sx, sizeof g_sx) != MMSYSERR_NOERROR) return -1;
    g_sx_prep = 1;
    if (midiOutLongMsg(g_hout, &g_sx, sizeof g_sx) != MMSYSERR_NOERROR) {   /* never left prepared */
        midiOutUnprepareHeader(g_hout, &g_sx, sizeof g_sx); g_sx_prep = 0;
        return -1;
    }
    atomic_store_explicit(&g_sx_at, timeGetTime() + 1, memory_order_relaxed);
    return 0;
}
void plat_midi_out_close(void) {
    if (!g_hout) return;
    MMRESULT r = MMSYSERR_NOERROR, e;
    if (g_sx_prep) {                                  /* a sysex in flight: up to 20 ms, then cut it off */
        Uint32 t0 = SDL_GetTicks();
        while (!(g_sx.dwFlags & MHDR_DONE) && SDL_GetTicks() - t0 < 20) Sleep(1);
        if (!(g_sx.dwFlags & MHDR_DONE) && (e = midiOutReset(g_hout)) != MMSYSERR_NOERROR) r = e;
        if ((e = midiOutUnprepareHeader(g_hout, &g_sx, sizeof g_sx)) != MMSYSERR_NOERROR && !r) r = e;
        g_sx_prep = 0;
    }
    if ((e = midiOutClose(g_hout)) != MMSYSERR_NOERROR && !r) r = e;
    if (r) od2_log("midi: closing the output port reported error %u (unplugged?)", (unsigned)r);
    g_hout = NULL;
    atomic_store(&g_sx_at, 0);
}

#elif defined(__APPLE__)
/* ---- MIDI: macOS (CoreMIDI) ------------------------------------------------------ */
static MIDIClientRef g_mc;
static MIDIPortRef g_mp;
static int g_mopen;
static void mac_notify(const MIDINotification *m, void *ref) {
    (void)ref;
    if (m->messageID == kMIDIMsgSetupChanged) atomic_store(&g_m_gone, 1);  /* reconnect */
}
static void mac_read(const MIDIPacketList *pl, void *ref, void *src) {
    (void)ref; (void)src;
    const MIDIPacket *p = &pl->packet[0];
    for (UInt32 i = 0; i < pl->numPackets; i++) { mq_push(p->data, p->length); p = MIDIPacketNext(p); }
}
int plat_midi_open(char *name, size_t n) {
    if (!g_mc) {
        if (MIDIClientCreate(CFSTR("decks4all"), mac_notify, NULL, &g_mc) != noErr) return 0;
        if (MIDIInputPortCreate(g_mc, CFSTR("in"), mac_read, NULL, &g_mp) != noErr) return 0;
    }
    atomic_store(&g_m_gone, 0);
    int got = 0;
    ItemCount cnt = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < cnt; i++) {
        MIDIEndpointRef src = MIDIGetSource(i);
        char nm[128] = "MIDI";
        CFStringRef s = NULL;
        if (MIDIObjectGetStringProperty(src, kMIDIPropertyDisplayName, &s) == noErr && s) {
            CFStringGetCString(s, nm, sizeof nm, kCFStringEncodingUTF8); CFRelease(s);
        }
        if (!wants(nm)) continue;
        if (MIDIPortConnectSource(g_mp, src, NULL) == noErr) {
            if (!got) snprintf(name, n, "%s", nm);
            got++;
        }
    }
    g_mopen = got > 0;
    return g_mopen;
}
int plat_midi_read(uint8_t *buf, int max) {
    if (!g_mopen || atomic_load(&g_m_gone)) return -1;
    return mq_pop(buf, max);
}
void plat_midi_close(void) {
    if (g_mopen) {
        ItemCount cnt = MIDIGetNumberOfSources();
        for (ItemCount i = 0; i < cnt; i++) MIDIPortDisconnectSource(g_mp, MIDIGetSource(i));
    }
    g_mopen = 0;
}
MIDI_OUT_STUBS                                       /* CoreMIDI output: not yet */

#elif defined(__linux__)
/* ---- MIDI: Linux (ALSA raw-MIDI device files, no libraries needed) --------------- */
static int g_mfd = -1, g_mrw;                        /* g_mrw: opened read / write (lights possible) */
static int g_mvirt;                                  /* the open device is a virtual / loop-back one */
static Uint32 g_sx_at;                               /* SDL_GetTicks() of the last sysex (+1, 0 = none) */
static int g_echo;
static void card_name(const char *path, char *name, size_t n) {   /* friendly name: the sound card id */
    snprintf(name, n, "%s", path);
    int card = -1; sscanf(path, "/dev/snd/midiC%d", &card);
    if (card < 0) return;
    char p[64], id[96] = ""; snprintf(p, sizeof p, "/proc/asound/card%d/id", card);
    FILE *f = fopen(p, "r");
    if (f) { if (fgets(id, sizeof id, f)) { id[strcspn(id, "\n")] = 0; if (id[0]) snprintf(name, n, "%s", id); } fclose(f); }
}
static int lin_open_path(const char *path) {
    int fd = open(path, O_RDWR | O_NONBLOCK);
    g_mrw = fd >= 0;
    if (fd < 0) fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    g_mfd = fd;
    return 1;
}
static int lin_try_in(int i, void *ctx) { return lin_open_path(((glob_t *)ctx)->gl_pathv[i]); }
int plat_midi_open(char *name, size_t n) {
    static int logged, busy_said;
    const char *forced = getenv("OD2_MIDI_DEV");      /* here: a device path, e.g. /dev/snd/midiC1D0 */
    char nm[160] = "";
    if (forced && *forced) {                          /* named explicitly: that device */
        card_name(forced, nm, sizeof nm);
        if (!lin_open_path(forced)) return 0;
        snprintf(name, n, "%s", nm); g_mvirt = plat_midi_port_virtual(nm);
        return 1;
    }
    glob_t gl; memset(&gl, 0, sizeof gl);
    int ok = 0;
    if (glob("/dev/snd/midiC*D*", 0, NULL, &gl) == 0) {
        int cnt = gl.gl_pathc > 64 ? 64 : (int)gl.gl_pathc;
        static char nms[64][160]; const char *names[64];
        for (int i = 0; i < cnt; i++) {
            card_name(gl.gl_pathv[i], nms[i], sizeof nms[i]); names[i] = nms[i];
            if (!plat_midi_port_ok(nms[i], 0, NULL)) skip_log("input", nms[i], &logged);
        }
        int busy, got = plat_midi_pick_input(names, cnt, NULL, lin_try_in, &gl, &busy);
        if (got >= 0) { snprintf(name, n, "%s", names[got]); g_mvirt = plat_midi_port_virtual(names[got]); ok = 1; busy_said = 0; }
        else if (busy >= 0) busy_log(names[busy], &busy_said);
    }
    globfree(&gl);
    logged = 1;
    return ok;
}
int plat_midi_echo_ccs(void) { int e = g_echo; g_echo = 0; return e; }
int plat_midi_read(uint8_t *buf, int max) {
    if (g_mfd < 0) return -1;
    ssize_t r = read(g_mfd, buf, (size_t)max);
    if (r < 0) return errno == EAGAIN || errno == EINTR ? 0 : -1;
    if (r == 0) return getenv("OD2_MIDI_DEV") ? 0 : -1;  /* EOF: device went away */
    if (g_sx_at && SDL_GetTicks() + 1 - g_sx_at <= 30)   /* keep-alive echo (read time: approximate) */
        for (ssize_t i = 0; i < r; i++) if ((buf[i] & 0xF0) == 0xB0) g_echo++;
    return (int)r;
}
void plat_midi_close(void) { if (g_mfd >= 0) close(g_mfd); g_mfd = -1; g_mrw = 0; }
static int g_mout;
int plat_midi_out_open(const char *in_name, char *name, size_t n) {
    static int logged;
    if (getenv("OD2_TEST") || g_mfd < 0 || !g_mrw || !in_name || !*in_name) return 0;
    const char *forced = getenv("OD2_MIDI_DEV");
    /* the path names the device explicitly; the card id decides virtual / known */
    if (g_mvirt || !(forced && *forced ? 1 : plat_midi_port_ok(in_name, 1, NULL))) { skip_log("output", in_name, &logged); logged = 1; return 0; }
    snprintf(name, n, "%s", in_name);
    g_mout = 1;
    return 1;
}
static int raw_write(const uint8_t *b, int n) {
    if (!g_mout || g_mfd < 0) return -1;
    ssize_t w = write(g_mfd, b, (size_t)n);
    if (w < 0) return errno == EAGAIN ? 1 : -1;
    return w == n ? 0 : 1;
}
int plat_midi_send(const uint8_t *b, int n) { return n >= 1 && n <= 3 ? raw_write(b, n) : -1; }
int plat_midi_send_sysex(const uint8_t *b, int n) { int r = raw_write(b, n); if (!r) g_sx_at = SDL_GetTicks() + 1; return r; }
void plat_midi_out_close(void) { g_mout = 0; g_sx_at = 0; }   /* the file is the input's: closed with it */

#else
/* ---- MIDI: no backend on this platform ------------------------------------------- */
int  plat_midi_open(char *name, size_t n) { (void)name; (void)n; return 0; }
int  plat_midi_read(uint8_t *buf, int max) { (void)buf; (void)max; return -1; }
void plat_midi_close(void) {}
MIDI_OUT_STUBS
#endif

/* ---- MIDI: stream feed outputs (Redwave) --------------------------------------------
 * Up to PLAT_FEEDS output-only ports, opened by name: the exact name first,
 * else the first port whose name contains it (case-insensitive), and only if
 * plat_midi_port_feed() lists it (the allow-list). Never an input, never in
 * test mode (feeds.c has a fake sink for tests). Main thread only; WinMM short
 * messages to loopMIDI do not block. Other systems: not found (loopMIDI is
 * Windows-only). */
#if defined(_WIN32) && !defined(OD2_MIDI_NONE)
static HMIDIOUT g_feed_out[PLAT_FEEDS];
static int win_try_feed(int i, void *ctx) {
    int slot = *(int *)ctx;
    if (midiOutOpen(&g_feed_out[slot], (UINT)i, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { g_feed_out[slot] = NULL; return 0; }
    return 1;
}
int plat_midi_feed_open(int slot, const char *want, char *name, size_t n) {
    if (slot < 0 || slot >= PLAT_FEEDS || !want || !*want || strcmp(want, g_feed_name[slot]) || !plat_midi_port_feed(want)) return 0;
    if (g_feed_out[slot]) return 1;
    if (getenv("OD2_TEST")) return 0;
    UINT cnt = midiOutGetNumDevs();
    if (cnt > 64) cnt = 64;
    static char nm[64][MAXPNAMELEN]; const char *names[64];
    for (UINT i = 0; i < cnt; i++) {                  /* device index = list index (empty name if caps fail) */
        MIDIOUTCAPSA caps;
        nm[i][0] = 0;
        if (midiOutGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR) snprintf(nm[i], sizeof nm[i], "%s", caps.szPname);
        names[i] = nm[i];
    }
    int got = plat_midi_feed_pick(slot, names, (int)cnt, win_try_feed, &slot);   /* skips known controllers in every pass */
    if (got < 0) return 0;
    snprintf(name, n, "%s", names[got]);
    return 1;
}
int plat_midi_feed_send(int slot, const uint8_t *b, int n) {
    if (slot < 0 || slot >= PLAT_FEEDS || !g_feed_out[slot] || n < 1 || n > 3) return -1;
    DWORD m = b[0] | (n > 1 ? (DWORD)b[1] << 8 : 0) | (n > 2 ? (DWORD)b[2] << 16 : 0);
    return midiOutShortMsg(g_feed_out[slot], m) == MMSYSERR_NOERROR ? 0 : -1;
}
void plat_midi_feed_close(int slot) {
    if (slot < 0 || slot >= PLAT_FEEDS || !g_feed_out[slot]) return;
    midiOutClose(g_feed_out[slot]);
    g_feed_out[slot] = NULL;
}
#else
int  plat_midi_feed_open(int slot, const char *want, char *name, size_t n) { (void)slot; (void)want; (void)name; (void)n; return 0; }
int  plat_midi_feed_send(int slot, const uint8_t *b, int n) { (void)slot; (void)b; (void)n; return -1; }
void plat_midi_feed_close(int slot) { (void)slot; }
#endif
