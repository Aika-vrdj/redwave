#!/usr/bin/env python3
# Red Wave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later
"""Import the musical keys Mixxx detected, for decks4all (one-time tool).

Reads the Mixxx library database READ-ONLY (sqlite URI, mode=ro) and writes a
UTF-8 tab-separated file that decks4all loads at start from
<data folder>/keys_imported.tsv:

    # decks4all keys_imported v1 (path<TAB>key id 1-24, Mixxx ChromaticKey numbering)
    C:/Music/house/track.mp3	22

The key is Mixxx's key_id (its ChromaticKey enum), never the display text:
  1-12  = C, Db, D, Eb, E, F, F#, G, Ab, A, Bb, B major
  13-24 = Cm, C#m, Dm, D#m, Em, Fm, F#m, Gm, G#m, Am, Bbm, Bm
Tracks without a key (key_id 0 / NULL) and tracks Mixxx has marked deleted
are left out. Paths are absolute with '/' separators (the app compares them
like crate paths: separators ignored, case-insensitive on Windows); a path is
written once. Tracks that are not on disk are still written and counted.

In the app a track's own tag (TKEY) wins over this file, and this file wins
over the app's own key detection.

There is no default output file: give --out. An existing file is never
overwritten unless --overwrite is given. --dry-run only prints the report.

    python tools/import_mixxx_keys.py --out build/keys_test/keys_imported.tsv --dry-run
    python tools/import_mixxx_keys.py --out "$env:APPDATA\\decks4all\\keys_imported.tsv"   (the real import, PowerShell)
    (in cmd.exe the folder is written "%APPDATA%\\decks4all\\keys_imported.tsv")

Python 3, standard library only.
"""
import argparse
import os
import sqlite3
import sys
import urllib.parse

VERSION = 1
NAMES = ["C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
         "Cm", "C#m", "Dm", "D#m", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"]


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


def norm_path(loc):
    """absolute, '/' separators (the app's path_norm)"""
    return os.path.abspath(loc).replace("\\", "/")


def path_key(p):
    return p.casefold() if os.name == "nt" else p


SQL = """
    SELECT tl.location, l.key_id
      FROM library l
      JOIN track_locations tl ON tl.id = l.location
     WHERE COALESCE(l.mixxx_deleted, 0) = 0
     ORDER BY tl.location"""


def main():
    ap = argparse.ArgumentParser(description="Export Mixxx's detected keys as decks4all keys_imported.tsv (read-only on the Mixxx database).")
    ap.add_argument("--out", required=True, help="the .tsv file to write (required, no default)")
    ap.add_argument("--db", default=None, help="Mixxx database (default: %%LOCALAPPDATA%%\\Mixxx\\mixxxdb.sqlite)")
    ap.add_argument("--dry-run", action="store_true", help="print the report only, write nothing")
    ap.add_argument("--overwrite", action="store_true", help="replace --out when it exists")
    ap.add_argument("--show-missing", type=int, default=5, metavar="N", help="list up to N keyed tracks missing on disk (default 5)")
    a = ap.parse_args()

    db = a.db or default_db()
    if not os.path.isfile(db):
        sys.exit("no Mixxx database at %s" % db)
    out = os.path.abspath(a.out)
    try:
        con = open_ro(db)
        rows = con.execute(SQL).fetchall()
        con.close()
    except sqlite3.Error as e:
        sys.exit("cannot read %s: %s" % (db, e))

    total = len(rows)
    keyed, seen, dups, bad = [], set(), 0, 0
    per_key = [0] * 25
    for loc, kid in rows:
        if not loc:
            continue
        try:
            kid = int(kid or 0)
        except (TypeError, ValueError):
            kid = 0
        if kid == 0:
            continue
        if not 1 <= kid <= 24:
            bad += 1
            continue
        p = norm_path(loc)
        k = path_key(p)
        if k in seen:
            dups += 1
            continue
        seen.add(k)
        keyed.append((p, kid))
        per_key[kid] += 1
    missing = [p for p, _ in keyed if not os.path.isfile(p)]

    print("Mixxx database: %s (read-only)" % db)
    print("Output file:    %s%s" % (out, "  (dry run: nothing is written)" if a.dry_run else ""))
    print("tracks (not deleted):   %d" % total)
    print("with a key:             %d" % len(keyed))
    print("  of those missing on disk: %d" % len(missing))
    if dups:
        print("  repeated paths left out:  %d" % dups)
    if bad:
        print("  key_id out of range, left out: %d" % bad)
    for m in missing[:a.show_missing]:
        print("    missing: %s" % m)
    if len(missing) > a.show_missing:
        print("    ... and %d more" % (len(missing) - a.show_missing))
    print("per key: " + ", ".join("%s %d" % (NAMES[i - 1], per_key[i]) for i in range(1, 25) if per_key[i]))

    if a.dry_run:
        return
    if os.path.exists(out) and not a.overwrite:
        sys.exit("%s exists (--overwrite replaces it)" % out)
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    tmp = out + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write("# decks4all keys_imported v%d (path<TAB>key id 1-24, Mixxx ChromaticKey numbering)\n" % VERSION)
        for p, kid in keyed:
            if "\t" in p or "\n" in p:
                continue
            f.write("%s\t%d\n" % (p, kid))
    os.replace(tmp, out)                               # atomic, like the app's saves
    print("written: %s (%d keys)" % (out, len(keyed)))


if __name__ == "__main__":
    main()
