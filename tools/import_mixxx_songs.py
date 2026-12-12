#!/usr/bin/env python3
# Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later
"""Import the artist / title names of the Mixxx library, for Redwave (one-time tool).

Mixxx keeps its own artist and title for every track in its library database;
when they were cleaned up there (in Mixxx or with another tool), the music
files' tags still have the old names. This tool copies Mixxx's names into a
UTF-8 tab-separated file that Redwave loads at start from
<data folder>/songs.tsv:

    # Redwave songs v1 (path<TAB>artist<TAB>title)
    C:/Music/house/track.mp3	Artist	Title

In the app a name from this file wins over a crate's #EXTINF line, the file's
tags and the file name; an empty artist or title means "no override" for that
field. The music files are never changed.

The Mixxx database is opened READ-ONLY (sqlite URI, mode=ro). When it is
locked or busy (Mixxx running), it is copied to a temporary folder first and
the copy is read (also read-only). Tracks Mixxx has marked deleted are left
out. Paths are absolute with '/' separators (the app compares them like crate
paths: separators ignored, case-insensitive on Windows); a path is written
once. Tabs and line breaks inside names become spaces; a path containing one
is left out. Tracks that are not on disk are still written and counted.

There is no default output file: give --out. An existing file is never
overwritten unless --overwrite is given. --dry-run only prints the report.
--compare N shows N tracks' own tags (ID3v2 TIT2 / TPE1, FLAC Vorbis
comments; other formats show "no tag read") next to Mixxx's names.

    python tools/import_mixxx_songs.py --out build/songs_test/songs.tsv --dry-run --samples 15 --compare 15
    python tools/import_mixxx_songs.py --out "<data folder>/songs.tsv"

Python 3, standard library only.
"""
import argparse
import os
import random
import shutil
import sqlite3
import struct
import sys
import tempfile
import urllib.parse

VERSION = 1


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
    con = sqlite3.connect(uri, uri=True, timeout=2)
    con.text_factory = lambda b: b.decode("utf-8", "replace")   # one bad name must not stop the import
    return con


SQL = """
    SELECT tl.location, l.artist, l.title
      FROM library l
      JOIN track_locations tl ON tl.id = l.location
     WHERE COALESCE(l.mixxx_deleted, 0) = 0
     ORDER BY tl.location"""


def read_rows(db):
    """(rows, how): read-only on the database itself, else on a temporary copy of it"""
    try:
        con = open_ro(db)
        try:
            return con.execute(SQL).fetchall(), "read-only"
        finally:
            con.close()
    except sqlite3.OperationalError as e:
        msg = str(e).lower()
        if "locked" not in msg and "busy" not in msg:
            raise
    tmp = tempfile.mkdtemp(prefix="mixxxdb_copy_")
    try:
        copy = os.path.join(tmp, "mixxxdb.sqlite")
        shutil.copyfile(db, copy)                      # reads the original only
        for ext in ("-wal",):                          # recent changes not yet in the main file
            if os.path.isfile(db + ext):
                shutil.copyfile(db + ext, copy + ext)
        con = open_ro(copy)
        try:
            return con.execute(SQL).fetchall(), "locked: read-only on a temporary copy"
        finally:
            con.close()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def norm_path(loc):
    """absolute, '/' separators (the app's path_norm)"""
    return os.path.abspath(loc).replace("\\", "/")


def path_key(p):
    return p.casefold() if os.name == "nt" else p


def clean(s):
    """no tabs or line breaks inside a value; trimmed"""
    if s is None:
        return ""
    s = str(s)
    s = "".join(" " if ord(c) < 32 or c == "\x7f" else c for c in s)   # no tabs, line breaks or other control characters
    return s.strip()


# ---- the file's own tags (for --compare) --------------------------------------------
def _id3_text(b):
    if not b:
        return ""
    enc, b = b[0], b[1:]
    try:
        if enc == 0:
            s = b.decode("latin-1")
        elif enc == 1:
            s = b.decode("utf-16")
        elif enc == 2:
            s = b.decode("utf-16-be")
        else:
            s = b.decode("utf-8", "replace")
    except UnicodeDecodeError:
        s = b.decode("latin-1", "replace")
    return s.split("\x00")[0].strip()


def _syncsafe(b):
    return (b[0] & 127) << 21 | (b[1] & 127) << 14 | (b[2] & 127) << 7 | (b[3] & 127)


def read_id3(f):
    h = f.read(10)
    if len(h) < 10 or h[:3] != b"ID3":
        return None
    ver, flags, size = h[3], h[5], _syncsafe(h[6:10])
    data = f.read(size)
    if flags & 0x80 and ver < 4:                       # whole-tag unsynchronisation (v2.2 / 2.3)
        data = data.replace(b"\xff\x00", b"\xff")
    p, out = 0, {}
    if ver == 2:
        names = {b"TT2": "title", b"TP1": "artist"}
        while p + 6 <= len(data) and data[p] != 0:
            fid, fs = data[p:p + 3], int.from_bytes(data[p + 3:p + 6], "big")
            if fid in names:
                out[names[fid]] = _id3_text(data[p + 6:p + 6 + fs])
            p += 6 + fs
        return out
    if flags & 0x40 and len(data) >= 4:                # extended header
        p = _syncsafe(data[:4]) if ver == 4 else struct.unpack(">I", data[:4])[0] + 4
    names = {b"TIT2": "title", b"TPE1": "artist"}
    while p + 10 <= len(data) and data[p] != 0:
        fid = data[p:p + 4]
        fs = _syncsafe(data[p + 4:p + 8]) if ver == 4 else struct.unpack(">I", data[p + 4:p + 8])[0]
        if fs <= 0 or p + 10 + fs > len(data):
            break
        if fid in names:
            out[names[fid]] = _id3_text(data[p + 10:p + 10 + fs])
        p += 10 + fs
    return out


def read_flac(f):
    if f.read(4) != b"fLaC":
        return None
    out = {}
    while True:
        h = f.read(4)
        if len(h) < 4:
            return out
        last, kind, size = h[0] & 0x80, h[0] & 0x7F, int.from_bytes(h[1:4], "big")
        if kind != 4:                                  # VORBIS_COMMENT
            f.seek(size, 1)
        else:
            b = f.read(size)
            vl = struct.unpack("<I", b[:4])[0]
            p = 4 + vl
            n = struct.unpack("<I", b[p:p + 4])[0]; p += 4
            for _ in range(n):
                l = struct.unpack("<I", b[p:p + 4])[0]; p += 4
                k, _, v = b[p:p + l].decode("utf-8", "replace").partition("=")
                p += l
                if k.upper() in ("TITLE", "ARTIST") and k.lower() not in out:
                    out[k.lower()] = v.strip()
            return out
        if last:
            return out


def file_tags(path):
    """{'artist', 'title'} from the file, or None when no tag could be read"""
    try:
        with open(path, "rb") as f:
            t = read_id3(f)
            if t is None:
                f.seek(0)
                t = read_flac(f)
            return t
    except (OSError, ValueError, struct.error):
        return None


def show(a, t):
    return "%s - %s" % (a or "?", t or "?")


def main():
    ap = argparse.ArgumentParser(description="Export the Mixxx library's artist / title names as Redwave songs.tsv (read-only on the Mixxx database).")
    ap.add_argument("--out", required=True, help="the .tsv file to write (required, no default)")
    ap.add_argument("--db", default=None, help="Mixxx database (default: %%LOCALAPPDATA%%\\Mixxx\\mixxxdb.sqlite)")
    ap.add_argument("--dry-run", action="store_true", help="print the report only, write nothing")
    ap.add_argument("--overwrite", action="store_true", help="replace --out when it exists")
    ap.add_argument("--samples", type=int, default=5, metavar="N", help="print N random rows (default 5)")
    ap.add_argument("--compare", type=int, default=0, metavar="M", help="for M random tracks on disk: the file's tags next to Mixxx's names")
    ap.add_argument("--seed", type=int, default=None, help="random seed for --samples / --compare (repeatable picks)")
    a = ap.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")   # names in any script, also when redirected

    db = a.db or default_db()
    if not os.path.isfile(db):
        sys.exit("no Mixxx database at %s" % db)
    out = os.path.abspath(a.out)
    try:
        rows, how = read_rows(db)
    except (sqlite3.Error, OSError) as e:
        sys.exit("cannot read %s: %s" % (db, e))

    songs, seen, dups, badpath, empty = [], set(), 0, 0, 0
    for loc, artist, title in rows:
        if not loc:
            continue
        if any(c in loc for c in "\t\r\n"):
            badpath += 1
            continue
        p = norm_path(loc)
        k = path_key(p)
        if k in seen:
            dups += 1
            continue
        seen.add(k)
        ar, ti = clean(artist), clean(title)
        if not ar and not ti:
            empty += 1                                 # nothing to override: not written
            continue
        songs.append((p, ar, ti))
    on_disk = sum(1 for p, _, _ in songs if os.path.isfile(p))
    rnd = random.Random(a.seed)

    print("Mixxx database: %s (%s)" % (db, how))
    print("Output file:    %s%s" % (out, "  (dry run: nothing is written)" if a.dry_run else ""))
    print("tracks (not deleted):     %d" % len(rows))
    print("songs to write:           %d" % len(songs))
    print("  with an artist:         %d" % sum(1 for _, ar, _ in songs if ar))
    print("  with a title:           %d" % sum(1 for _, _, ti in songs if ti))
    print("  on disk:                %d (missing %d)" % (on_disk, len(songs) - on_disk))
    if dups:
        print("repeated paths left out:  %d" % dups)
    if badpath:
        print("paths with tab / line break left out: %d" % badpath)
    if empty:
        print("no artist and no title, left out: %d" % empty)
    if a.samples > 0 and songs:
        print("\n%d random rows:" % min(a.samples, len(songs)))
        for p, ar, ti in rnd.sample(songs, min(a.samples, len(songs))):
            print("  %s\n      %s" % (p, show(ar, ti)))
    if a.compare > 0:
        present = [s for s in songs if os.path.isfile(s[0])]
        pick = rnd.sample(present, min(a.compare, len(present)))
        print("\n%d tracks: the file's tags -> Mixxx's names" % len(pick))
        changed = 0
        for p, ar, ti in pick:
            t = file_tags(p)
            if t is None:
                before = "(no tag read: %s)" % (os.path.splitext(p)[1] or "no extension")
            else:
                before = show(t.get("artist"), t.get("title"))
            same = t is not None and (t.get("artist") or "") == ar and (t.get("title") or "") == ti
            changed += not same
            print("  %s\n      file:  %s\n      mixxx: %s%s" % (os.path.basename(p), before, show(ar, ti), "   (same)" if same else ""))
        print("  differ: %d of %d" % (changed, len(pick)))

    if a.dry_run:
        return
    if os.path.exists(out) and not a.overwrite:
        sys.exit("%s exists (--overwrite replaces it)" % out)
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    tmp = out + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write("# Redwave songs v%d (path<TAB>artist<TAB>title)\n" % VERSION)
        for p, ar, ti in songs:
            f.write("%s\t%s\t%s\n" % (p, ar, ti))
    os.replace(tmp, out)                               # atomic
    print("written: %s (%d songs)" % (out, len(songs)))


if __name__ == "__main__":
    main()
