#!/usr/bin/env python3
# Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later
"""Show, week, month and year recaps from Redwave's song history.

Redwave appends one line to <data folder>/history.jsonl for every song that
goes on air (time, deck, artist, title, duration, bpm; newer versions add key,
session, play and feeds). This script only READS that file and, when they are
there, history_ends.jsonl (when each song really ended and how long it was
audible), my_ratings.json and ratings_history.jsonl (the DJ's own stars, with
dates) and the chat ratings file, and writes one JSON file per recap, which you
can give to an AI to write a recap, or to another script that draws cards. See
docs/RECAPS.md.

    python tools/redwave_recap.py list                 every show it finds
    python tools/redwave_recap.py show                 the latest show
    python tools/redwave_recap.py show --date 2026-12-20
    python tools/redwave_recap.py week                 the week of the latest show
    python tools/redwave_recap.py month --date 2026-12
    python tools/redwave_recap.py year --date 2026

Options (after the command): --data DIR, --ratings FILE, --out DIR, --gap MIN,
--min-songs N, --exclude DATE_OR_SHOW, --live-only, --min-votes N, --top N.

The data folder defaults to %APPDATA%\\decks4all (Windows),
~/Library/Application Support/decks4all (macOS) or ~/.local/share/decks4all
(Linux). Recaps go to <Documents>\\Redwave Recaps, never into the data folder.

The files hold songs and totals only: no user name, no paths, no computer
name, no chat and no viewers.

Python 3.8+, standard library only.
"""
import argparse
import datetime as dt
import json
import os
import statistics
import sys
import tempfile
import unicodedata

SCHEMA = "redwave-recap"
SCHEMA_VERSION = 2
GENERATOR = "redwave_recap.py 1.1"


# ---- where things are --------------------------------------------------------

def default_data_dir():
    """Redwave's data folder (the same one the app uses, SDL_GetPrefPath)."""
    if os.name == "nt":
        base = os.environ.get("APPDATA") or os.path.join(os.path.expanduser("~"), "AppData", "Roaming")
        return os.path.join(base, "decks4all")
    if sys.platform == "darwin":
        return os.path.join(os.path.expanduser("~"), "Library", "Application Support", "decks4all")
    base = os.environ.get("XDG_DATA_HOME") or os.path.join(os.path.expanduser("~"), ".local", "share")
    return os.path.join(base, "decks4all")


def documents_dir():
    """The user's Documents folder (Windows: the known folder, so a moved one is found)."""
    if os.name == "nt":
        try:
            import ctypes
            from ctypes import wintypes

            class GUID(ctypes.Structure):
                _fields_ = [("d1", wintypes.DWORD), ("d2", wintypes.WORD),
                            ("d3", wintypes.WORD), ("d4", ctypes.c_ubyte * 8)]
            # FOLDERID_Documents {FDD39AD0-238F-46AF-ADB4-6C85480369C7}
            fid = GUID(0xFDD39AD0, 0x238F, 0x46AF,
                       (ctypes.c_ubyte * 8)(0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7))
            out = ctypes.c_wchar_p()
            if ctypes.windll.shell32.SHGetKnownFolderPath(ctypes.byref(fid), 0, None, ctypes.byref(out)) == 0:
                path = out.value
                ctypes.windll.ole32.CoTaskMemFree(out)
                if path:
                    return path
        except Exception:
            pass
    home = os.path.expanduser("~")
    docs = os.path.join(home, "Documents")
    return docs if os.path.isdir(docs) else home


def is_inside(path, folder):
    a = os.path.normcase(os.path.realpath(os.path.abspath(path)))
    b = os.path.normcase(os.path.realpath(os.path.abspath(folder)))
    try:
        return os.path.commonpath([a, b]) == b
    except ValueError:              # different drives
        return False


def read_settings(data_dir):
    """settings.conf as a dict (key = value lines); missing file = {}."""
    out = {}
    try:
        with open(os.path.join(data_dir, "settings.conf"), encoding="utf-8", errors="replace") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#") or "=" not in line:
                    continue
                k, v = line.split("=", 1)
                out[k.strip()] = v.strip()
    except OSError:
        pass
    return out


# ---- reading -----------------------------------------------------------------

def fold(s):
    """Compare names in any case, accents ignored, spaces collapsed."""
    s = unicodedata.normalize("NFKD", s or "")
    s = "".join(c for c in s if not unicodedata.combining(c))
    return " ".join(s.casefold().split())


def song_key(artist, title):
    return fold(artist) + "\x00" + fold(title)


def _num(v):
    if isinstance(v, bool):
        return None
    if isinstance(v, (int, float)) and v == v and abs(v) != float("inf"):
        return float(v)
    return None


def _str(v):
    return v.strip() if isinstance(v, str) else ""


def read_jsonl(path):
    """(objects, lines, bad lines, missing) of a JSON-lines file; bad lines are skipped."""
    objs, lines, bad = [], 0, 0
    try:
        f = open(path, "rb")
    except OSError:
        return objs, 0, 0, True
    with f:
        for raw in f:
            text = raw.decode("utf-8", errors="replace").strip()
            if not text:
                continue
            lines += 1
            try:
                o = json.loads(text)
            except ValueError:
                bad += 1
                continue
            if isinstance(o, dict):
                objs.append(o)
            else:
                bad += 1
    return objs, lines, bad, False


def load_history(path):
    """Rows sorted by time, plus counts. Bad lines are skipped and counted;
    fields this script does not know are ignored."""
    objs, lines, bad, missing = read_jsonl(path)
    rows = []
    for o in objs:
        t = _num(o.get("time"))
        artist, title = _str(o.get("artist")), _str(o.get("title"))
        if t is None or t <= 0 or (not artist and not title):
            bad += 1
            continue
        row = {"time": t, "artist": artist, "title": title,
               "deck": _str(o.get("deck"))[:4] or None,
               "duration": _num(o.get("duration")), "bpm": _num(o.get("bpm"))}
        if row["duration"] is not None and row["duration"] <= 0:
            row["duration"] = None
        if row["bpm"] is not None and row["bpm"] <= 0:
            row["bpm"] = None
        # optional fields of later Redwave versions: used when present, never required
        ended = _num(o.get("ended"))
        row["ended"] = ended if ended is not None and ended > t else None
        key = o.get("key")
        row["key"] = (_str(key)[:16] or None) if isinstance(key, str) else None
        kp = o.get("key_played")
        row["key_played"] = (_str(kp)[:16] or None) if isinstance(kp, str) else None
        ses = o.get("session")
        row["session"] = ses if isinstance(ses, (str, int)) and not isinstance(ses, bool) else None
        play = _num(o.get("play"))
        row["play"] = int(play) if play is not None else None
        feeds = o.get("feeds")
        row["feeds"] = feeds if isinstance(feeds, bool) else None
        row["audible_s"] = None
        rows.append(row)
    rows.sort(key=lambda r: r["time"])          # stable: equal times keep their order
    return rows, {"lines": lines, "bad_lines": bad, "missing": missing}


def apply_ends(rows, path):
    """history_ends.jsonl (Redwave 1.3+): one line when a song left its deck. Joined to its
    history row by session + play, else by time + deck. Gives 'ended' and 'audible_s'."""
    objs, _, _, missing = read_jsonl(path)
    if missing:
        return 0
    by_play, by_time = {}, {}
    for o in objs:
        ended, aud, t = _num(o.get("ended")), _num(o.get("audible_s")), _num(o.get("time"))
        ses, play = o.get("session"), _num(o.get("play"))
        e = {"ended": ended, "audible_s": aud}
        if isinstance(ses, (str, int)) and not isinstance(ses, bool) and play is not None:
            by_play[(ses, int(play))] = e
        if t is not None:
            by_time[(int(t), _str(o.get("deck"))[:4])] = e
    n = 0
    for r in rows:
        e = by_play.get((r["session"], r["play"])) if r["session"] is not None and r["play"] is not None else None
        if e is None:
            e = by_time.get((int(r["time"]), r["deck"] or ""))
        if e is None:
            continue
        if e["ended"] is not None and e["ended"] > r["time"] and r["ended"] is None:
            r["ended"] = e["ended"]
        if e["audible_s"] is not None and e["audible_s"] >= 0:
            r["audible_s"] = e["audible_s"]
        n += 1
    return n


def load_own(data_dir):
    """The DJ's own stars: my_ratings.json ({key: {artist, title, stars, time}}) and the dated
    changes in ratings_history.jsonl. (index or None, list of changes)"""
    idx = None
    try:
        with open(os.path.join(data_dir, "my_ratings.json"), "rb") as f:
            data = json.loads(f.read().decode("utf-8", errors="replace"))
    except (OSError, ValueError):
        data = None
    if isinstance(data, dict):
        idx = {}
        for key, e in data.items():
            if not isinstance(e, dict):
                continue
            s = _num(e.get("stars"))
            if s is None or not 1 <= round(s) <= 5:
                continue
            ent = {"stars": int(round(s))}
            a, t = _str(e.get("artist")), _str(e.get("title"))
            if a or t:
                idx.setdefault(("at", song_key(a, t)), ent)
            if isinstance(key, str) and key.strip():
                idx.setdefault(("k", fold(key)), ent)
    changes = []
    objs, _, _, _ = read_jsonl(os.path.join(data_dir, "ratings_history.jsonl"))
    for o in objs:
        t, s = _num(o.get("time")), _num(o.get("stars"))
        a, ti = _str(o.get("artist")), _str(o.get("title"))
        if t is None or s is None or not 0 <= round(s) <= 5 or not (a or ti):
            continue
        changes.append({"time": t, "artist": a, "title": ti, "stars": int(round(s))})
    changes.sort(key=lambda c: c["time"])
    return idx, changes


def load_ratings(path):
    """{lookup key: entry} from a ratings JSON ("Artist - Title" -> artist,
    title, total, votes, avg, certified). None when there is no usable file."""
    if not path:
        return None
    try:
        with open(path, "rb") as f:
            data = json.loads(f.read().decode("utf-8", errors="replace"))
    except (OSError, ValueError):
        return None
    if not isinstance(data, dict):
        return None
    idx = {}
    for key, e in data.items():
        if not isinstance(e, dict):
            continue
        avg, votes = _num(e.get("avg")), _num(e.get("votes"))
        if avg is None or votes is None or votes < 1:
            continue
        ent = {"avg": round(avg, 2), "votes": int(votes)}
        total = _num(e.get("total"))
        if total is not None:
            ent["total_stars"] = int(total) if total == int(total) else total
        if e.get("certified") is True:
            ent["certified"] = True
        a, t = _str(e.get("artist")), _str(e.get("title"))
        if a or t:
            idx.setdefault(("at", song_key(a, t)), ent)
        if isinstance(key, str) and key.strip():
            idx.setdefault(("k", fold(key)), ent)
    return idx


def rating_for(ratings, artist, title):
    """An entry of a ratings index (chat ratings or own), matched like Redwave does."""
    if not ratings:
        return None
    r = ratings.get(("at", song_key(artist, title)))
    if r is None:
        r = ratings.get(("k", fold(artist + " - " + title if artist else title)))
    return r


# ---- shows -------------------------------------------------------------------

def local(t):
    return dt.datetime.fromtimestamp(t).astimezone()


def iso(t):
    return local(t).isoformat(timespec="seconds")


def song_end(r, nxt=None):
    """When a song stopped: its recorded end, else start + length; never after the next start."""
    end = r["ended"] if r["ended"] is not None else r["time"] + (r["duration"] or 0)
    return min(end, nxt["time"]) if nxt is not None else end


def split_shows(rows, gap_seconds, same_show_seconds=30 * 60):
    """Groups of rows, each with its interruptions: [(rows, [(off_from, back_at), ...]), ...].
    Within one Redwave session (or with old lines that have no session): a new show starts after
    a gap longer than gap_seconds between two songs. A new session (Redwave restarted or crashed)
    is the same show, interrupted, if it starts less than same_show_seconds after the last song
    ended, unless the earlier session had the stream feeds off for every song and the new one has
    them on (practice right before a show). Midnight and period ends never split a show."""
    feeds = {}
    for r in rows:
        if r["session"] is not None and r["feeds"] is not None:
            f = feeds.setdefault(r["session"], [True, False])   # [all off, any on]
            f[0] = f[0] and r["feeds"] is False
            f[1] = f[1] or r["feeds"] is True
    shows, cur, gaps = [], [], []
    for r in rows:
        if cur:
            prev = cur[-1]
            if r["session"] is not None and prev["session"] is not None and r["session"] != prev["session"]:
                off_from = song_end(prev, r)
                pf, nf = feeds.get(prev["session"]), feeds.get(r["session"])
                practice_then_live = pf is not None and nf is not None and pf[0] and nf[1]
                if r["time"] - off_from >= same_show_seconds or practice_then_live:
                    shows.append((cur, gaps))
                    cur, gaps = [], []
                else:
                    gaps.append((off_from, r["time"]))
            elif r["time"] - prev["time"] > gap_seconds:
                shows.append((cur, gaps))
                cur, gaps = [], []
        cur.append(r)
    if cur:
        shows.append((cur, gaps))
    return shows


def on_air_estimates(rows):
    """Seconds each song was on air, estimated: until the next song went on air
    (no longer than the song), or its own 'ended' time when the file has it.
    The last song: its length, but no longer than the show's typical song."""
    est = []
    for i, r in enumerate(rows):
        if r["ended"] is not None:
            s = r["ended"] - r["time"]
        elif i + 1 < len(rows):
            s = rows[i + 1]["time"] - r["time"]
        else:
            s = None
        if s is not None and r["duration"] is not None:
            s = min(s, r["duration"])
        est.append(s)
    if rows and est[-1] is None:
        others = [s for s in est[:-1] if s is not None]
        last = rows[-1]["duration"]
        typical = statistics.median(others) if others else None
        if last is not None and typical is not None:
            est[-1] = min(last, typical)
        else:
            est[-1] = last if last is not None else typical
    return [s if s is None else max(0.0, s) for s in est]


def make_shows(rows, gap_minutes, min_songs, excludes, live_only=False, same_show_minutes=30):
    """Every show with an id and a status: kept, too_short, excluded or feeds_off (--live-only:
    the history says the stream feeds were off for every song of it)."""
    shows, seen = [], {}
    for grp, gaps in split_shows(rows, gap_minutes * 60, same_show_minutes * 60):
        start = local(grp[0]["time"])
        sid = start.strftime("%Y-%m-%d_%H%M")
        seen[sid] = seen.get(sid, 0) + 1
        if seen[sid] > 1:
            sid += "-%d" % seen[sid]
        est = on_air_estimates(grp)
        last_end = grp[-1]["time"] + (est[-1] or 0)
        status = "kept"
        if sid in excludes or start.strftime("%Y-%m-%d") in excludes:
            status = "excluded"
        elif len(grp) < min_songs:
            status = "too_short"
        elif live_only and grp and all(r["feeds"] is False for r in grp):
            status = "feeds_off"
        shows.append({"id": sid, "rows": grp, "est": est, "start": grp[0]["time"],
                      "end_est": last_end, "status": status, "gaps": gaps})
    return shows


def show_minutes(s):
    """Minutes on air: start to end, without the time Redwave was closed in an interruption."""
    off = sum(b - a for a, b in s.get("gaps", []))
    return (s["end_est"] - s["start"] - off) / 60.0


# ---- the recap ---------------------------------------------------------------

ABOUT = {
    "what_this_is": (
        "A recap of DJ shows played with Redwave, a two-deck DJ app, made from the app's song "
        "history. Every number here was counted by a script from that history. It holds songs "
        "and totals only."),
    "rules_for_an_ai": [
        "Use only the numbers and names in this file. Do not invent plays, listeners, viewers, "
        "chat, votes, dates, genres or anything else that is not here.",
        "Say 'about' for every value marked as an estimate (anything ending in _est).",
        "Chat ratings (rating, top_rated) are all-time totals with no dates: never say a song was "
        "rated this week, this month or in this show. Say 'rated N stars on average by V votes "
        "(all time)'.",
        "Own ratings (own_stars, my_top_rated) are the DJ's own opinion (one person), not votes. "
        "Only rated_in_period has dates: only those may be called rated in this period.",
        "If a list is empty, leave that part out rather than guessing.",
        "Songs and artists are written exactly as the DJ's files tag them; keep the spelling.",
    ],
    "fields": {
        "schema / schema_version": "The format of this file; a later version may add fields.",
        "kind": "show, week, month or year.",
        "period": "What the recap covers, in the DJ's local time: start and end (for a week, month "
                  "or year the end is exclusive; for a show it is end_est), label and time zone "
                  "(its UTC offset).",
        "generated": "When this file was made (local time).",
        "settings": "How shows were found: a new show starts after a gap of gap_minutes without a "
                    "new song while Redwave stays open. When Redwave was restarted (the history has "
                    "sessions), it is the same show if it came back within same_show_minutes of the "
                    "last song (see interrupted), unless the first part was practice with the stream "
                    "feeds off and the second part had them on. Shows "
                    "with fewer than min_songs songs are left out; excluded lists dates or shows "
                    "the user left out on purpose; live_only leaves out shows where the stream "
                    "feeds were off for every song; top_rated needs min_votes votes.",
        "history_first_day": "The first day in the song history. Nothing before it is known.",
        "first_counted_show": "The first show in the history that is counted (enough songs, not excluded). "
                              "first_play_ever and new_songs count from here.",
        "totals.shows": "Shows in the period.",
        "totals.songs": "Songs played (plays). The same song played twice counts twice.",
        "totals.different_songs": "Different songs (same artist and title, any case, count once).",
        "totals.artists": "Different artist names. A collaboration (\"A x B\") is one name, as tagged.",
        "totals.minutes_est / hours_est": "Estimated time on air, from the song start times.",
        "totals.songs_with_rating": "Different songs played in the period that have any rating.",
        "shows[]": "Each show: id, start, end_est, weekday, songs, minutes_est, songs_with_feeds_on "
                   "(only if recorded), interruptions and interrupted (only if Redwave was closed or "
                   "crashed during it: when it went off, when it was back, minutes off) and its full "
                   "tracklist. An interrupted show is ONE show, not two: say it was interrupted. "
                   "minutes_est does not count the time it was off.",
        "tracklist[]": "In play order: n, time (local, HH:MM, when the song went on air), artist, "
                       "title, length_s (the whole file), bpm (the deck's tempo when it went on "
                       "air), deck, minutes_on_air_est, audible_s (seconds it was really audible, "
                       "only if recorded), key and key_played (Camelot; key_played only when the "
                       "deck played it in another key), feeds (the stream feeds were on, only if "
                       "recorded), own_stars (the DJ's own rating, if any), first_play_ever "
                       "(true if no counted show before played it), rating "
                       "(all-time stars, if the song has any).",
        "most_played_songs": "Songs played more than once in the period, most plays first.",
        "most_played_artists": "Artists by plays in the period, most first.",
        "new_songs": "Songs no earlier counted show played: new in this period (as far as the history goes).",
        "bpm": "Lowest, highest, average and median BPM of the plays that have a BPM.",
        "longest_show": "The show with the most estimated minutes on air.",
        "busiest_day": "The local date with the most plays.",
        "top_rated": "Songs played in the period with at least min_votes votes, by average stars "
                     "(all-time chat ratings; votes is how many people voted).",
        "my_top_rated": "Songs played in the period that the DJ rated, most stars first (their current "
                        "own rating).",
        "rated_in_period": "Songs the DJ rated (or re-rated) inside this period, with the stars and the "
                           "date; whether or not they were played in it.",
        "left_out": "Groups of songs in the period that were not counted, and why.",
        "notes": "Things to know about this particular file.",
    },
    "limits": [
        "A song counts once it has been audible on air for about 15 seconds, so start times are "
        "a little late and very short plays may be missing.",
        "minutes_on_air_est, minutes_est and hours_est are estimates: the time until the next "
        "song went on air, never more than the song's length, or until the song really ended "
        "when the history has that. Mixing overlaps are not measured.",
        "The history cannot reliably tell a live show from practice at home. This file may "
        "include practice; the user can leave dates or shows out (excluded). Newer histories "
        "record whether the stream feeds were on, a hint only.",
        "There are no listener, viewer, chat or request counts in the data.",
        "bpm is the deck's tempo when the song went on air, after any tempo or sync change.",
        "Chat ratings (rating, top_rated) have no dates; they are all-time totals. Only the DJ's "
        "own ratings have dates (rated_in_period).",
    ],
}


def song_entry(r, ratings, first_play_ever, n=None, est=None):
    e = {}
    if n is not None:
        e["n"] = n
        e["time"] = local(r["time"]).strftime("%H:%M")
    e["artist"] = r["artist"]
    e["title"] = r["title"]
    if n is not None:
        e["length_s"] = None if r["duration"] is None else round(r["duration"])
        e["bpm"] = None if r["bpm"] is None else round(r["bpm"], 1)
        e["deck"] = r["deck"]
        e["minutes_on_air_est"] = None if est is None else round(est / 60.0, 1)
        if r["audible_s"] is not None:
            e["audible_s"] = round(r["audible_s"])
        if r["key"]:
            e["key"] = r["key"]
        if r["key_played"]:
            e["key_played"] = r["key_played"]
        if r["feeds"] is not None:
            e["feeds"] = r["feeds"]
        e["first_play_ever"] = first_play_ever
    rt = rating_for(ratings, r["artist"], r["title"])
    if rt:
        e["rating"] = dict(rt, scope="all time")
    if n is not None and OWN[0]:
        o = rating_for(OWN[0], r["artist"], r["title"])
        if o:
            e["own_stars"] = o["stars"]
    return e


OWN = [None]                    # the own ratings index while a recap is built (song_entry looks here)


def show_summary(s):
    st = local(s["start"])
    out = {"id": s["id"], "start": iso(s["start"]), "end_est": iso(s["end_est"]),
           "weekday": st.strftime("%A"), "songs": len(s["rows"]),
           "minutes_est": round(show_minutes(s))}
    if any(r["feeds"] is not None for r in s["rows"]):
        out["songs_with_feeds_on"] = sum(1 for r in s["rows"] if r["feeds"])
    if s.get("gaps"):
        out["interruptions"] = len(s["gaps"])
        out["interrupted"] = [{"off_from": iso(a), "back_at": iso(b), "minutes": round((b - a) / 60.0, 1)}
                              for a, b in s["gaps"]]
    return out


def tz_info(t):
    d = local(t)
    off = d.utcoffset() or dt.timedelta(0)
    mins = int(off.total_seconds() // 60)
    sign = "+" if mins >= 0 else "-"
    return {"utc_offset": "%s%02d:%02d" % (sign, abs(mins) // 60, abs(mins) % 60)}


def build_recap(kind, label, p_start, p_end, period_shows, all_shows, ratings, ratings_state, opts,
                history_first, history_start):
    first_seen = {}
    for s in all_shows:
        if s["status"] == "kept":
            for r in s["rows"]:
                first_seen.setdefault(song_key(r["artist"], r["title"]), r)      # the row itself: two plays can share a second

    plays = [(s, r) for s in period_shows for r in s["rows"]]
    songs, artists = {}, {}
    for s, r in plays:
        k = song_key(r["artist"], r["title"])
        d = songs.setdefault(k, {"row": r, "plays": 0, "first": r["time"]})
        d["plays"] += 1
        if r["artist"]:
            a = artists.setdefault(fold(r["artist"]), {"artist": r["artist"], "plays": 0, "songs": set(),
                                                       "first": r["time"]})
            a["plays"] += 1
            a["songs"].add(k)

    shows_out = []
    for s in period_shows:
        tl = [song_entry(r, ratings, first_seen.get(song_key(r["artist"], r["title"])) is r,
                         i + 1, s["est"][i])
              for i, r in enumerate(s["rows"])]
        so = show_summary(s)
        so["tracklist"] = tl
        shows_out.append(so)

    top = opts.top
    most_songs = sorted((d for d in songs.values() if d["plays"] > 1), key=lambda d: (-d["plays"], d["first"]))[:top]
    most_artists = sorted(artists.values(), key=lambda a: (-a["plays"], a["first"]))[:top]
    new = sorted((d for k, d in songs.items() if k in first_seen and p_start <= first_seen[k]["time"] < p_end),
                 key=lambda d: d["first"])

    bpms = [r["bpm"] for _, r in plays if r["bpm"] is not None]
    bpm = None
    if bpms:
        lo, hi = min(bpms), max(bpms)
        bpm = {"lowest": round(lo, 1), "highest": round(hi, 1), "average": round(sum(bpms) / len(bpms), 1),
               "median": round(statistics.median(bpms), 1), "plays_with_bpm": len(bpms),
               "lowest_song": next(song_entry(r, None, False) for _, r in plays if r["bpm"] == lo),
               "highest_song": next(song_entry(r, None, False) for _, r in plays if r["bpm"] == hi)}

    days = {}
    for s, r in plays:
        d = local(r["time"]).strftime("%Y-%m-%d")
        x = days.setdefault(d, {"plays": 0, "shows": set()})
        x["plays"] += 1
        x["shows"].add(s["id"])
    busiest = None
    if days:
        bd = sorted(days.items(), key=lambda kv: (-kv[1]["plays"], kv[0]))[0]
        busiest = {"date": bd[0], "weekday": dt.date.fromisoformat(bd[0]).strftime("%A"),
                   "plays": bd[1]["plays"], "shows": len(bd[1]["shows"])}

    longest = None
    if period_shows:
        longest = show_summary(max(period_shows, key=lambda s: (show_minutes(s), -s["start"])))

    rated = []
    if ratings:
        for d in songs.values():
            rt = rating_for(ratings, d["row"]["artist"], d["row"]["title"])
            if rt and rt["votes"] >= opts.min_votes:
                rated.append((d, rt))
    rated.sort(key=lambda x: (-x[1]["avg"], -x[1]["votes"], x[0]["first"]))
    top_rated = []
    for d, rt in rated[:top]:
        e = song_entry(d["row"], None, False)
        e.update(avg=rt["avg"], votes=rt["votes"], plays_in_period=d["plays"], scope="all time")
        if rt.get("certified"):
            e["certified"] = True
        top_rated.append(e)

    own = OWN[0]
    my_top = []
    if own:
        for d in songs.values():
            o = rating_for(own, d["row"]["artist"], d["row"]["title"])
            if o:
                my_top.append((d, o["stars"]))
        my_top.sort(key=lambda x: (-x[1], x[0]["first"]))
    latest = {}
    for c in getattr(opts, "own_changes", []):
        if p_start <= c["time"] < p_end:
            latest[song_key(c["artist"], c["title"])] = c         # the last change in the period wins
    rated_in = [{"artist": c["artist"], "title": c["title"], "stars": c["stars"],
                 "date": local(c["time"]).strftime("%Y-%m-%d")}
                for c in sorted(latest.values(), key=lambda c: c["time"]) if c["stars"] > 0]

    left = {"too_short": {"groups": 0, "songs": 0}, "excluded": {"groups": 0, "songs": 0},
            "feeds_off": {"groups": 0, "songs": 0}}
    for s in all_shows:
        if s["status"] != "kept" and p_start <= s["start"] < p_end:
            left[s["status"]]["groups"] += 1
            left[s["status"]]["songs"] += len(s["rows"])

    minutes = sum(show_minutes(s) for s in period_shows)
    notes = ["The song history has no marker for practice at home versus a live show: groups of "
             "songs are treated as shows. Shows with fewer than %d songs are left out%s."
             % (opts.min_songs, ", and so are the dates or shows the user excluded" if opts.exclude_set else "")]
    if history_first is not None and p_start <= history_first < p_end:
        notes.append("The first counted show is in this period (%s), so every song in it counts as "
                     "new and nothing earlier is known." % local(history_first).strftime("%Y-%m-%d"))
    if ratings_state == "none":
        notes.append("No ratings file was found, so there are no ratings.")
    elif ratings_state == "unreadable":
        notes.append("The ratings file could not be read, so there are no ratings.")
    elif not top_rated:
        notes.append("No song played in this period has %d or more votes." % opts.min_votes)
    if any(s["rows"][-1]["ended"] is None for s in period_shows):
        notes.append("The end of each show is estimated from its last song.")
    if not own and not rated_in:
        notes.append("The DJ has no own ratings (my_ratings.json), so my_top_rated is empty.")

    rated_songs = sum(1 for d in songs.values() if rating_for(ratings, d["row"]["artist"], d["row"]["title"]))
    return {
        "schema": SCHEMA,
        "schema_version": SCHEMA_VERSION,
        "kind": kind,
        "period": {"label": label, "start": iso(p_start), "end": iso(p_end), "time_zone": tz_info(p_start)},
        "generated": dt.datetime.now().astimezone().isoformat(timespec="seconds"),
        "generator": GENERATOR,
        "about": ABOUT,
        "settings": {"gap_minutes": opts.gap, "same_show_minutes": getattr(opts, "same_show", 30), "min_songs": opts.min_songs,
                     "excluded": sorted(opts.exclude_set), "live_only": bool(getattr(opts, "live_only", False)),
                     "min_votes": opts.min_votes, "top": top},
        "history_first_day": local(history_start).strftime("%Y-%m-%d"),
        "first_counted_show": None if history_first is None else local(history_first).strftime("%Y-%m-%d"),
        "totals": {"shows": len(period_shows), "songs": len(plays), "different_songs": len(songs),
                   "artists": len(artists), "minutes_est": round(minutes), "hours_est": round(minutes / 60.0, 1),
                   "songs_with_rating": rated_songs},
        "longest_show": longest,
        "busiest_day": busiest,
        "bpm": bpm,
        "most_played_songs": [dict(song_entry(d["row"], None, False), plays=d["plays"]) for d in most_songs],
        "most_played_artists": [{"artist": a["artist"], "plays": a["plays"], "different_songs": len(a["songs"])}
                                for a in most_artists],
        "new_songs": {"count": len(new), "songs": [song_entry(d["row"], None, False) for d in new]},
        "top_rated": top_rated,
        "my_top_rated": [dict(song_entry(d["row"], None, False), own_stars=s, plays_in_period=d["plays"])
                         for d, s in my_top[:top]],
        "rated_in_period": rated_in,
        "left_out": left,
        "notes": notes,
        "shows": shows_out,
    }


# ---- periods -----------------------------------------------------------------

def _midnight(d):
    return dt.datetime(d.year, d.month, d.day).astimezone()


def period_for(kind, when):
    """(label, start unix, end unix, file stem) of the week / month / year holding date `when`."""
    if kind == "week":
        mon = when - dt.timedelta(days=when.weekday())
        y, w, _ = mon.isocalendar()
        a, b = _midnight(mon), _midnight(mon + dt.timedelta(days=7))
        label = "week %d of %d (%s to %s)" % (w, y, mon.isoformat(), (mon + dt.timedelta(days=6)).isoformat())
        stem = "week-%d-W%02d" % (y, w)
    elif kind == "month":
        a = _midnight(dt.date(when.year, when.month, 1))
        b = _midnight(dt.date(when.year + (when.month == 12), when.month % 12 + 1, 1))
        label = a.strftime("%B %Y")
        stem = "month-%04d-%02d" % (when.year, when.month)
    else:
        a, b = _midnight(dt.date(when.year, 1, 1)), _midnight(dt.date(when.year + 1, 1, 1))
        label = "%d" % when.year
        stem = "year-%04d" % when.year
    return label, a.timestamp(), b.timestamp(), stem


def parse_when(kind, text):
    """A date inside the wanted period, from --date; ValueError if it does not parse."""
    t = text.strip()
    if kind == "week" and "-W" in t.upper():
        y, w = t.upper().split("-W")
        y, w = int(y), int(w)
        return dt.datetime.strptime("%d-W%02d-1" % (y, w), "%G-W%V-%u").date()
    if kind == "year" and len(t) == 4:
        return dt.date(int(t), 1, 1)
    if kind in ("month", "year") and len(t) == 7:
        y, m = t.split("-")
        return dt.date(int(y), int(m), 1)
    return dt.date.fromisoformat(t)


# ---- output ------------------------------------------------------------------

def write_json(folder, stem, obj):
    """Write folder/stem.json via a temp file, so a crash never leaves half a file."""
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, stem + ".json")
    fd, tmp = tempfile.mkstemp(prefix=".recap-", suffix=".tmp", dir=folder)
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
            json.dump(obj, f, ensure_ascii=False, indent=2)
            f.write("\n")
        os.replace(tmp, path)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise
    return path


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(errors="replace")
        except (AttributeError, ValueError):
            pass

    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--data", help="Redwave's data folder (default: the app's own)")
    common.add_argument("--ratings", help="song ratings JSON (default: ratings_file in settings.conf)")
    common.add_argument("--out", help="where the recap files go (default: Documents/Redwave Recaps)")
    common.add_argument("--gap", type=float, default=90, metavar="MIN",
                        help="minutes without a new song that end a show (default 90)")
    common.add_argument("--same-show", type=float, default=30, metavar="MIN",
                        help="Redwave restarted within this many minutes of the last song: the same show (default 30)")
    common.add_argument("--min-songs", type=int, default=5, metavar="N",
                        help="shows with fewer songs are left out (default 5)")
    common.add_argument("--exclude", action="append", default=[], metavar="DATE_OR_SHOW",
                        help="leave out a date (2026-12-07) or a show id from 'list' (2026-12-07_1603); "
                             "repeat it or separate with commas")
    common.add_argument("--live-only", action="store_true",
                        help="leave out shows where the history says the stream feeds were off for every song")
    common.add_argument("--min-votes", type=int, default=3, metavar="N",
                        help="votes a song needs for top_rated (default 3)")
    common.add_argument("--top", type=int, default=10, metavar="N", help="length of the top lists (default 10)")

    ap = argparse.ArgumentParser(prog="redwave_recap.py",
                                 description="Recaps (JSON) from Redwave's song history. See docs/RECAPS.md.")
    sub = ap.add_subparsers(dest="cmd", metavar="{show,week,month,year,list}")
    sub.required = True
    p = sub.add_parser("show", parents=[common], help="the latest show, or every show that started on --date")
    p.add_argument("--date", help="YYYY-MM-DD or a show id from 'list'")
    for k, h in (("week", "YYYY-MM-DD (any day of it) or YYYY-Www"), ("month", "YYYY-MM"), ("year", "YYYY")):
        p = sub.add_parser(k, parents=[common], help="the %s of the latest show, or of --date" % k)
        p.add_argument("--date", help=h)
    sub.add_parser("list", parents=[common], help="list the shows found (writes nothing)")
    o = ap.parse_args(argv)

    if o.gap <= 0 or o.same_show < 0 or o.min_songs < 1 or o.min_votes < 1 or o.top < 1:
        ap.error("--gap, --min-songs, --min-votes and --top must be positive (--same-show 0 or more)")
    o.exclude_set = {x.strip() for e in o.exclude for x in e.split(",") if x.strip()}

    data = o.data or default_data_dir()
    rows, st = load_history(os.path.join(data, "history.jsonl"))
    apply_ends(rows, os.path.join(data, "history_ends.jsonl"))
    OWN[0], o.own_changes = load_own(data)
    if st["missing"]:
        print("No song history yet: history.jsonl is not in the data folder (%s)." % data)
        print("Redwave writes it once songs go on air (about 15 seconds audible on the master).")
        return 1 if o.data else 0
    if st["bad_lines"]:
        print("Skipped %d line(s) of history.jsonl that could not be read." % st["bad_lines"])
    if not rows:
        print("The song history is empty: no songs have gone on air yet.")
        return 0

    ratings_path = o.ratings or read_settings(data).get("ratings_file", "")
    ratings = load_ratings(ratings_path) if ratings_path else None
    ratings_state = "none" if not ratings_path else ("unreadable" if ratings is None else "ok")
    if ratings_state == "unreadable":
        print("Note: the ratings file could not be read; the recap has no ratings.")

    shows = make_shows(rows, o.gap, o.min_songs, o.exclude_set, o.live_only, o.same_show)
    kept = [s for s in shows if s["status"] == "kept"]
    unknown = sorted(x for x in o.exclude_set if not any(x == s["id"] or x == s["id"][:10] for s in shows))
    if unknown:
        print("Note: --exclude matched no show: %s" % ", ".join(unknown))
    history_first = kept[0]["start"] if kept else None

    if o.cmd == "list":
        print("%-18s %-26s %5s %7s  %s" % ("show id", "start - end (est.)", "songs", "hours~", "counted"))
        for s in shows:
            a, b = local(s["start"]), local(s["end_est"])
            span = a.strftime("%a %Y-%m-%d %H:%M") + b.strftime("-%H:%M")
            why = {"kept": "yes", "too_short": "no: fewer than %d songs" % o.min_songs,
                   "excluded": "no: excluded", "feeds_off": "no: stream feeds off (--live-only)"}[s["status"]]
            if s["gaps"]:
                why += "  (interrupted %dx: Redwave restarted)" % len(s["gaps"])
            print("%-18s %-26s %5d %7.1f  %s" % (s["id"], span, len(s["rows"]), show_minutes(s) / 60, why))
        print()
        print("%d show(s) counted; %d song(s) in the history. Leave practice out with --exclude."
              % (len(kept), len(rows)))
        return 0

    if not kept:
        print("No shows to recap: every group of songs has fewer than %d songs or is excluded "
              "(try --min-songs, or 'list')." % o.min_songs)
        return 1

    out = o.out or os.path.join(documents_dir(), "Redwave Recaps")
    if is_inside(out, data):
        print("The recaps must not go into Redwave's data folder; choose another --out.")
        return 2

    written = []
    if o.cmd == "show":
        if o.date and o.date != "latest":
            pick = [s for s in kept if s["id"] == o.date or s["id"][:10] == o.date]
            if not pick:
                other = any(s["id"] == o.date or s["id"][:10] == o.date for s in shows)
                print("No counted show on %s%s. Try 'list'." % (o.date, " (only short or excluded ones)" if other else ""))
                return 1
        else:
            pick = [kept[-1]]
        for s in pick:
            a = local(s["start"])
            label = "show of %s %s" % (a.strftime("%A"), a.strftime("%Y-%m-%d %H:%M"))
            rec = build_recap("show", label, s["start"], s["end_est"] + 1, [s], shows, ratings, ratings_state, o,
                              history_first, rows[0]["time"])
            rec["period"] = {"label": label, "start": iso(s["start"]), "end_est": iso(s["end_est"]),
                             "time_zone": tz_info(s["start"])}
            written.append(write_json(out, "show-" + s["id"], rec))
    else:
        if o.date:
            try:
                when = parse_when(o.cmd, o.date)
            except ValueError:
                print("Could not read --date %r for %s." % (o.date, o.cmd))
                return 2
        else:
            when = local(kept[-1]["start"]).date()
        label, a, b, stem = period_for(o.cmd, when)
        inside = [s for s in kept if a <= s["start"] < b]
        if not inside:
            print("No counted shows in %s." % label)
            return 1
        written.append(write_json(out, stem, build_recap(o.cmd, label, a, b, inside, shows, ratings,
                                                         ratings_state, o, history_first, rows[0]["time"])))
    for w in written:
        print("Wrote %s" % w)
    return 0


if __name__ == "__main__":
    sys.exit(main())
