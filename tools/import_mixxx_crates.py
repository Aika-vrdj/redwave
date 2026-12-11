#!/usr/bin/env python3
# Red Wave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later
"""Import Mixxx crates and playlists as decks4all crates (one-time tool).

Reads the Mixxx library database READ-ONLY (sqlite URI, mode=ro) and writes one
extended M3U file (UTF-8, .m3u8) per crate and per visible playlist into the
folder given with --out -- the same format decks4all keeps in
<data folder>/crates/:

    #EXTM3U
    #PLAYLIST:My crate
    #EXTINF:245,Artist - Title
    C:\\Music\\house\\track.mp3

What it imports:
  * every crate (tables crates / crate_tracks)
  * every visible playlist (Playlists.hidden = 0, PlaylistTracks), in playlist
    order; a playlist whose name is already a crate's gets " (playlist)"
Artist, title and length come from Mixxx's library table, paths from
track_locations.location. Tracks Mixxx has marked deleted are left out.
Tracks that are not on disk are still written (decks4all shows them as
missing) and are listed in the report. A path is written once per list.

There is no default output folder: give --out. Existing .m3u8 files there
are never overwritten unless --overwrite is given. --dry-run only prints the
report and writes nothing.

    python tools/import_mixxx_crates.py --out build/mixxx_import --dry-run
    python tools/import_mixxx_crates.py --out "$env:APPDATA\\decks4all\\crates"   (the real import, PowerShell)
    (in cmd.exe the folder is written "%APPDATA%\\decks4all\\crates")

Python 3, standard library only.
"""
import argparse
import os
import sqlite3
import sys
import unicodedata
import urllib.parse

NAME_MAX = 100          # bytes, as CRATE_NAME_MAX in src/od2.h
# Windows device names (as in src/crates.c): also COM0 / LPT0 and the superscript-digit forms
RESERVED = ({"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"}
            | {p + d for p in ("COM", "LPT") for d in "0123456789\u00b9\u00b2\u00b3"})


def default_db():
    base = os.environ.get("LOCALAPPDATA")
    if sys.platform.startswith("win") and base:
        return os.path.join(base, "Mixxx", "mixxxdb.sqlite")
    if sys.platform == "darwin":
        return os.path.expanduser("~/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxxdb.sqlite")
    return os.path.expanduser("~/.mixxx/mixxxdb.sqlite")


def open_ro(path):
    """The database, read-only: nothing in it can change, no journal is written."""
    p = os.path.abspath(path).replace("\\", "/")
    if not p.startswith("/"):
        p = "/" + p                                    # file:///C:/...
    uri = "file:" + urllib.parse.quote(p, safe="/:") + "?mode=ro"
    return sqlite3.connect(uri, uri=True)


def fold(s):
    """case- and accent-insensitive key (like the app's search fold), for name clashes"""
    s = unicodedata.normalize("NFKD", s)
    return "".join(c for c in s if not unicodedata.combining(c)).casefold()


def clean_name(s):
    s = " ".join((s or "").replace("\r", " ").replace("\n", " ").split())
    b = s.encode("utf-8")
    if len(b) > NAME_MAX:                              # the app keeps 100 bytes
        s = b[:NAME_MAX].decode("utf-8", "ignore").rstrip()
    return s or "crate"


def safe_file_stem(name):
    """the same rules as sanitize() in src/crates.c"""
    t = "".join("_" if (ord(c) < 32 or c in '<>:"/\\|?*') else c for c in name)
    t = t.lstrip(" .").rstrip(" .")
    stem = t.split(".", 1)[0].rstrip(" ")
    if stem.upper() in RESERVED:
        t = "_" + t
    t = t or "crate"
    b = t.encode("utf-8")[:120]
    return b.decode("utf-8", "ignore")


def native(path):
    return path.replace("/", "\\") if os.sep == "\\" else path


def inf_text(s):
    return (s or "").replace("\r", " ").replace("\n", " ").strip()


def tracks_of(con, sql, arg):
    """(artist, title, secs, location) rows; a path once (the first time it appears)"""
    out, seen, dups = [], set(), 0
    for artist, title, dur, loc in con.execute(sql, (arg,)):
        if not loc:
            continue
        key = loc.replace("\\", "/")
        key = key.casefold() if os.name == "nt" else key
        if key in seen:
            dups += 1
            continue
        seen.add(key)
        secs = int(round(dur)) if dur and dur > 0 else -1
        out.append((inf_text(artist), inf_text(title), secs, loc))
    return out, dups


CRATE_SQL = """
    SELECT l.artist, l.title, l.duration, tl.location
      FROM crate_tracks ct
      JOIN library l ON l.id = ct.track_id
      JOIN track_locations tl ON tl.id = l.location
     WHERE ct.crate_id = ? AND COALESCE(l.mixxx_deleted, 0) = 0
     ORDER BY tl.location"""
PLAYLIST_SQL = """
    SELECT l.artist, l.title, l.duration, tl.location
      FROM PlaylistTracks pt
      JOIN library l ON l.id = pt.track_id
      JOIN track_locations tl ON tl.id = l.location
     WHERE pt.playlist_id = ? AND COALESCE(l.mixxx_deleted, 0) = 0
     ORDER BY pt.position"""


def m3u8_text(name, tracks):
    lines = ["#EXTM3U", "#PLAYLIST:" + name]
    for artist, title, secs, loc in tracks:
        if artist and title:
            lines.append("#EXTINF:%d,%s - %s" % (secs, artist, title))
        elif title or artist:
            lines.append("#EXTINF:%d,%s" % (secs, title or artist))
        lines.append(native(loc))
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser(description="Import Mixxx crates and visible playlists as decks4all .m3u8 crates (read-only on the Mixxx database).")
    ap.add_argument("--out", required=True, help="folder for the .m3u8 files (required, no default)")
    ap.add_argument("--db", default=None, help="Mixxx database (default: %%LOCALAPPDATA%%\\Mixxx\\mixxxdb.sqlite)")
    ap.add_argument("--dry-run", action="store_true", help="print the report only, write nothing")
    ap.add_argument("--overwrite", action="store_true", help="replace .m3u8 files that are already in --out")
    ap.add_argument("--show-missing", type=int, default=3, metavar="N", help="list up to N missing paths per list (default 3)")
    a = ap.parse_args()

    db = a.db or default_db()
    if not os.path.isfile(db):
        sys.exit("no Mixxx database at %s" % db)
    out = os.path.abspath(a.out)
    try:
        con = open_ro(db)
        crates = con.execute("SELECT id, name FROM crates ORDER BY name COLLATE NOCASE").fetchall()
        playlists = con.execute("SELECT id, name FROM Playlists WHERE hidden = 0 ORDER BY position").fetchall()
    except sqlite3.Error as e:
        sys.exit("cannot read %s: %s" % (db, e))

    lists = []                                         # (kind, name, tracks, dups)
    taken = set()
    for cid, name in crates:
        name = clean_name(name)
        tr, dups = tracks_of(con, CRATE_SQL, cid)
        lists.append(("crate", name, tr, dups))
        taken.add(fold(name))
    for pid, name in playlists:
        name = clean_name(name)
        if fold(name) in taken:                        # a crate has that name
            name = clean_name(name + " (playlist)")
        k, base = 2, name
        while fold(name) in taken:
            name = "%s (%d)" % (base, k); k += 1
        taken.add(fold(name))
        tr, dups = tracks_of(con, PLAYLIST_SQL, pid)
        lists.append(("playlist", name, tr, dups))
    con.close()

    print("Mixxx database: %s (read-only)" % db)
    print("Output folder:  %s%s" % (out, "  (dry run: nothing is written)" if a.dry_run else ""))
    print("%d crates, %d visible playlists\n" % (len(crates), len(playlists)))
    if not a.dry_run:
        os.makedirs(out, exist_ok=True)
    used = set()                                       # file names taken in this run
    tot_t = tot_m = written = skipped = 0
    width = max([len(n) for _, n, _, _ in lists] + [10])
    for kind, name, tracks, dups in lists:
        stem = safe_file_stem(name)
        fn, k = stem + ".m3u8", 2
        while fn.casefold() in used:                   # two names that make the same safe file name
            fn = "%s (%d).m3u8" % (stem, k); k += 1
        used.add(fn.casefold())
        missing = [t[3] for t in tracks if not os.path.isfile(t[3])]
        tot_t += len(tracks); tot_m += len(missing)
        note = []
        if missing:
            note.append("%d missing on disk" % len(missing))
        if dups:
            note.append("%d repeats left out" % dups)
        print("  %-8s %-*s  %5d tracks%s  -> %s" % (kind, width, name, len(tracks), ("  (" + ", ".join(note) + ")") if note else "", fn))
        for m in missing[:a.show_missing]:
            print("             missing: %s" % m)
        if len(missing) > a.show_missing:
            print("             ... and %d more" % (len(missing) - a.show_missing))
        dst = os.path.join(out, fn)
        if os.path.exists(dst) and not a.overwrite:    # never replace a crate that is already there
            print("             %s: %s exists (--overwrite replaces it)" % ("would skip" if a.dry_run else "skipped", fn))
            skipped += 1
            continue
        if a.dry_run:
            continue
        tmp = dst + ".tmp"
        with open(tmp, "w", encoding="utf-8", newline="\n") as f:
            f.write(m3u8_text(name, tracks))
        os.replace(tmp, dst)                           # atomic, like the app's saves
        written += 1
    if a.dry_run:
        tail = ", %d would be skipped (exist)" % skipped if skipped else ""
    else:
        tail = ", %d files written to %s" % (written, out) + (", %d skipped (exist)" % skipped if skipped else "")
    print("\n%d lists, %d tracks, %d missing on disk%s" % (len(lists), tot_t, tot_m, tail))


if __name__ == "__main__":
    main()
