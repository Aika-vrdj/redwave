# Redwave -- Copyright (C) 2026 Aika. SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for redwave_recap.py (made-up songs only).

    python -m unittest discover -s tools -p "test_redwave_recap.py" -v
"""
import contextlib
import datetime as dt
import io
import json
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import redwave_recap as rr  # noqa: E402


def ts(y, mo, d, h, mi, s=0):
    """Unix time of a LOCAL wall-clock time, so the tests pass in any time zone."""
    return dt.datetime(y, mo, d, h, mi, s).timestamp()


def song(t, artist, title, bpm=128.0, duration=240.0, deck="A", **extra):
    o = {"time": int(t), "deck": deck, "artist": artist, "title": title, "duration": duration, "bpm": bpm}
    o.update(extra)
    return o


# Show 1: Fri 2026-03-06 23:30, crosses midnight (gaps of 10 min), 6 songs.
SHOW1 = [song(ts(2026, 3, 6, 23, 30) + i * 600, a, t, bpm=b) for i, (a, t, b) in enumerate([
    ("Test Artist", "First Light", 120.0),
    ("Test Artist", "Second Wind", 124.0),
    ("Nobody Real", "Café Song", 126.0),
    ("Made Up Band", "Loop One", 128.0),
    ("Test Artist", "First Light", 130.0),       # played twice in this show
    ("Fake DJ", "Ending", 140.0),
])]
# a short group (2 songs) on Sat 2026-03-07 16:00: practice, below min songs
SHORT = [song(ts(2026, 3, 7, 16, 0), "Fake DJ", "Warmup"), song(ts(2026, 3, 7, 16, 5), "Fake DJ", "Warmup 2")]
# Show 2: Sun 2026-03-08 20:00, 5 songs, one repeat from show 1 (different case and accent)
SHOW2 = [song(ts(2026, 3, 8, 20, 0) + i * 300, a, t, bpm=b, deck="B" if i % 2 else "A")
         for i, (a, t, b) in enumerate([
             ("NOBODY REAL", "Cafe Song", 150.0),
             ("Ünïcode Ärtist", "Ñandú ♪ 夜", 160.0),
             ("Made Up Band", "Loop Two", 170.0),
             ("", "Untitled Jam", 90.0),
             ("Made Up Band", "Loop Three", 175.0),
         ])]
# Show 3: Wed 2026-04-01, next month, 5 songs
SHOW3 = [song(ts(2026, 4, 1, 19, 0) + i * 300, "April Act", "Track %d" % i) for i in range(5)]

RATINGS = {
    "Test Artist - First Light": {"artist": "Test Artist", "title": "First Light", "total": 15, "votes": 3, "avg": 5.0},
    "Nobody Real - Café Song": {"artist": "Nobody Real", "title": "Café Song", "total": 4, "votes": 1, "avg": 4.0},
    "Made Up Band - Loop Two": {"artist": "Made Up Band", "title": "Loop Two", "total": 18, "votes": 4,
                                "avg": 4.5, "certified": True},
    "Untitled Jam": {"artist": "", "title": "", "total": 12, "votes": 3, "avg": 4.0},   # matched by key only
}


class RecapTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="rwrecap-")
        self.data = os.path.join(self.tmp, "data")
        self.out = os.path.join(self.tmp, "out")
        os.makedirs(self.data)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def write_history(self, rows, extra_lines=()):
        with open(os.path.join(self.data, "history.jsonl"), "w", encoding="utf-8", newline="\n") as f:
            for line in extra_lines:
                f.write(line + "\n")
            for r in rows:
                f.write(json.dumps(r, ensure_ascii=False) + "\n")

    def write_ratings(self, obj=RATINGS, name="ratings.json"):
        p = os.path.join(self.tmp, name)
        with open(p, "w", encoding="utf-8") as f:
            json.dump(obj, f, ensure_ascii=False)
        return p

    def run_cli(self, *args):
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            code = rr.main(list(args) + ["--data", self.data, "--out", self.out])
        return code, buf.getvalue()

    def load(self, name):
        with open(os.path.join(self.out, name), encoding="utf-8") as f:
            return json.load(f)

    def all_rows(self):
        return SHOW1 + SHORT + SHOW2 + SHOW3

    # ---- reading ----

    def test_bad_lines_and_unknown_fields(self):
        rows = list(reversed(self.all_rows()))                 # out of order on purpose
        rows[0] = dict(rows[0], viewer_count=99, chat="hi", path="C:/x.mp3")   # unknown fields: ignored
        self.write_history(rows, ["not json", "[1,2]", '{"time":"x","artist":"A","title":"B"}',
                                  '{"time":1700000000}', ""])
        got, st = rr.load_history(os.path.join(self.data, "history.jsonl"))
        self.assertEqual(st["bad_lines"], 4)
        self.assertEqual(len(got), len(rows))
        self.assertEqual([r["time"] for r in got], sorted(r["time"] for r in got))
        self.assertNotIn("viewer_count", got[-1])
        code, _ = self.run_cli("year", "--date", "2026")
        self.assertEqual(code, 0)
        with open(os.path.join(self.out, "year-2026.json"), encoding="utf-8") as f:
            text = f.read()
        for leak in ("viewer_count", "C:/x.mp3", '"chat"', self.data, self.tmp):
            self.assertNotIn(leak, text)

    def test_missing_and_empty_history(self):
        code, msg = self.run_cli("show")
        self.assertEqual(code, 1)                      # --data was given and has no history
        self.assertIn("No song history yet", msg)
        self.write_history([], ["", "  "])
        code, msg = self.run_cli("month")
        self.assertEqual(code, 0)
        self.assertIn("empty", msg)
        self.assertFalse(os.path.exists(self.out))

    # ---- shows ----

    def test_split_across_midnight_and_min_songs(self):
        self.write_history(self.all_rows())
        shows = rr.make_shows(rr.load_history(os.path.join(self.data, "history.jsonl"))[0], 90, 5, set())
        self.assertEqual([len(s["rows"]) for s in shows], [6, 2, 5, 5])
        self.assertEqual([s["status"] for s in shows], ["kept", "too_short", "kept", "kept"])
        self.assertEqual(shows[0]["id"], "2026-03-06_2330")
        # a smaller gap splits show 1 (10-minute gaps)
        self.assertEqual(len(rr.make_shows(shows[0]["rows"], 5, 1, set())), 6)

    def test_exclude_by_date_and_id(self):
        self.write_history(self.all_rows())
        code, _ = self.run_cli("month", "--date", "2026-03", "--exclude", "2026-03-06")
        self.assertEqual(code, 0)
        m = self.load("month-2026-03.json")
        self.assertEqual(m["totals"]["shows"], 1)
        self.assertEqual(m["left_out"]["excluded"], {"groups": 1, "songs": 6})
        self.assertEqual(m["left_out"]["too_short"], {"groups": 1, "songs": 2})
        self.assertEqual(m["settings"]["excluded"], ["2026-03-06"])
        code, _ = self.run_cli("month", "--date", "2026-03", "--exclude", "2026-03-08_2000,nope")
        m = self.load("month-2026-03.json")
        self.assertEqual(m["shows"][0]["id"], "2026-03-06_2330")
        self.assertEqual(m["totals"]["shows"], 1)

    def test_session_and_ended_fields_when_present(self):
        rows = [dict(r) for r in SHOW1]
        for i, r in enumerate(rows):
            r["session"] = "s1" if i < 3 else "s2"            # an app restart mid-way
            r["ended"] = r["time"] + 120
            r["key"] = "8A"
        self.write_history(rows)
        code, _ = self.run_cli("list")
        shows = rr.make_shows(rr.load_history(os.path.join(self.data, "history.jsonl"))[0], 90, 1, set())
        self.assertEqual([len(s["rows"]) for s in shows], [6])        # back within 30 min: the same show
        self.assertEqual(shows[0]["est"][:3], [120.0, 120.0, 120.0])
        self.assertEqual(len(shows[0]["gaps"]), 1)
        code, _ = self.run_cli("show", "--min-songs", "3")
        d = self.load("show-2026-03-06_2330.json")
        self.assertEqual(d["shows"][0]["tracklist"][0]["key"], "8A")
        self.assertEqual(d["shows"][0]["interruptions"], 1)
        self.assertEqual(d["shows"][0]["interrupted"][0]["minutes"], 8.0)   # off from the 3rd song's end (+2 min) to the 4th
        self.assertEqual(d["totals"]["minutes_est"], 44)        # 52 min start to end, minus 8 min off

    # ---- numbers ----

    def test_show_numbers(self):
        self.write_history(self.all_rows())
        code, out = self.run_cli("show", "--date", "2026-03-06", "--ratings", self.write_ratings())
        self.assertEqual(code, 0, out)
        d = self.load("show-2026-03-06_2330.json")
        self.assertEqual(d["schema"], "redwave-recap")
        self.assertEqual(d["kind"], "show")
        t = d["totals"]
        self.assertEqual((t["shows"], t["songs"], t["different_songs"], t["artists"]), (1, 6, 5, 4))
        self.assertEqual(t["minutes_est"], 54)                  # 5 x 10 min + last song (min(240 s, median 600 s))
        self.assertEqual([x["n"] for x in d["shows"][0]["tracklist"]], [1, 2, 3, 4, 5, 6])
        self.assertEqual(d["shows"][0]["tracklist"][0]["time"], "23:30")
        self.assertEqual(d["most_played_songs"], [{"artist": "Test Artist", "title": "First Light", "plays": 2}])
        self.assertEqual(d["most_played_artists"][0], {"artist": "Test Artist", "plays": 3, "different_songs": 2})
        self.assertEqual(d["bpm"]["lowest"], 120.0)
        self.assertEqual(d["bpm"]["highest"], 140.0)
        self.assertEqual(d["bpm"]["average"], round((120 + 124 + 126 + 128 + 130 + 140) / 6, 1))
        self.assertEqual(d["busiest_day"]["date"], "2026-03-06")   # 3 plays each side of midnight: the earlier day
        self.assertEqual(d["busiest_day"]["plays"], 3)
        self.assertEqual(d["new_songs"]["count"], 5)
        self.assertEqual([x["title"] for x in d["top_rated"]], ["First Light"])   # Café Song has 1 vote
        self.assertEqual(d["top_rated"][0]["scope"], "all time")
        self.assertEqual(d["shows"][0]["tracklist"][2]["rating"]["votes"], 1)    # shown, not ranked
        self.assertIn("estimated", " ".join(d["notes"]))

    def test_month_numbers_new_songs_and_ratings(self):
        self.write_history(self.all_rows())
        rp = self.write_ratings()
        code, _ = self.run_cli("month", "--date", "2026-03", "--ratings", rp)
        m = self.load("month-2026-03.json")
        self.assertEqual(m["totals"]["shows"], 2)
        self.assertEqual(m["totals"]["songs"], 11)
        self.assertEqual(m["totals"]["different_songs"], 9)        # "NOBODY REAL - Cafe Song" = "Nobody Real - Café Song"
        self.assertEqual(m["totals"]["artists"], 5)                # the empty artist is not counted
        self.assertEqual(m["most_played_songs"][0]["plays"], 2)
        self.assertEqual(m["new_songs"]["count"], 9)
        self.assertEqual(m["longest_show"]["id"], "2026-03-06_2330")
        self.assertEqual([x["title"] for x in m["top_rated"]], ["First Light", "Loop Two", "Untitled Jam"])
        self.assertTrue(m["top_rated"][1]["certified"])
        self.assertEqual(m["left_out"]["too_short"]["songs"], 2)
        # April: show 2's songs are not new any more; only April's are
        code, _ = self.run_cli("month", "--date", "2026-04")
        a = self.load("month-2026-04.json")
        self.assertEqual(a["new_songs"]["count"], 5)
        self.assertIn("No ratings file", " ".join(a["notes"]))
        # --min-votes 4 leaves only Loop Two
        self.run_cli("month", "--date", "2026-03", "--ratings", rp, "--min-votes", "4")
        self.assertEqual([x["title"] for x in self.load("month-2026-03.json")["top_rated"]], ["Loop Two"])

    def test_week_and_year_periods(self):
        self.write_history(self.all_rows())
        self.run_cli("week", "--date", "2026-03-06")
        w = self.load("week-2026-W10.json")                     # Mon 2 .. Sun 8 March 2026
        self.assertEqual(w["totals"]["shows"], 2)
        self.run_cli("week", "--date", "2026-W10")
        self.assertEqual(self.load("week-2026-W10.json")["totals"]["shows"], 2)
        code, _ = self.run_cli("year")                           # default: the latest show's year
        self.assertEqual(self.load("year-2026.json")["totals"]["songs"], 16)
        code, msg = self.run_cli("month", "--date", "2026-05")
        self.assertEqual(code, 1)
        self.assertIn("No counted shows", msg)
        code, msg = self.run_cli("month", "--date", "May")
        self.assertEqual(code, 2)

    def test_latest_show_default_and_list(self):
        self.write_history(self.all_rows())
        code, out = self.run_cli("list")
        self.assertEqual(code, 0)
        self.assertIn("2026-03-07_1600", out)
        self.assertIn("fewer than 5", out)
        self.assertFalse(os.path.exists(self.out))               # list writes nothing
        code, out = self.run_cli("show")
        self.assertTrue(os.path.exists(os.path.join(self.out, "show-2026-04-01_1900.json")))
        code, out = self.run_cli("show", "--date", "2026-03-07")
        self.assertEqual(code, 1)
        self.assertIn("only short or excluded", out)

    def test_unicode_kept(self):
        self.write_history(self.all_rows())
        self.run_cli("show", "--date", "2026-03-08")
        d = self.load("show-2026-03-08_2000.json")
        self.assertEqual(d["shows"][0]["tracklist"][1]["artist"], "Ünïcode Ärtist")
        self.assertEqual(d["shows"][0]["tracklist"][1]["title"], "Ñandú ♪ 夜")

    def test_ratings_from_settings_and_bad_ratings(self):
        self.write_history(self.all_rows())
        rp = self.write_ratings()
        with open(os.path.join(self.data, "settings.conf"), "w", encoding="utf-8") as f:
            f.write("skin = 7\nratings_file = %s\n" % rp)
        self.run_cli("month", "--date", "2026-03")
        self.assertEqual(len(self.load("month-2026-03.json")["top_rated"]), 3)
        bad = os.path.join(self.tmp, "bad.json")
        with open(bad, "w") as f:
            f.write("{broken")
        code, out = self.run_cli("month", "--date", "2026-03", "--ratings", bad)
        self.assertEqual(code, 0)
        m = self.load("month-2026-03.json")
        self.assertEqual(m["top_rated"], [])
        self.assertIn("could not be read", " ".join(m["notes"]))

    def test_never_writes_into_data_folder(self):
        self.write_history(self.all_rows())
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            code = rr.main(["show", "--data", self.data, "--out", os.path.join(self.data, "recaps")])
        self.assertEqual(code, 2)
        self.assertEqual(os.listdir(self.data), ["history.jsonl"])

    # ---- newer data (Redwave 1.3): sessions, end lines, feeds, own ratings ----

    def write_lines(self, name, objs):
        with open(os.path.join(self.data, name), "w", encoding="utf-8", newline="\n") as f:
            for o in objs:
                f.write((o if isinstance(o, str) else json.dumps(o, ensure_ascii=False)) + "\n")

    def test_end_lines_and_feeds(self):
        rows = [dict(r, session="s1", play=i + 1, feeds=i != 0, key="8A") for i, r in enumerate(SHOW1)]
        rows[2]["key_played"] = "9A"
        self.write_history(rows)
        ends = [{"session": "s1", "play": i + 1, "time": r["time"], "deck": "A", "ended": r["time"] + 200,
                 "audible_s": 190.5, "feeds": True, "closed": False} for i, r in enumerate(rows)]
        ends[-1]["closed"] = True
        self.write_lines("history_ends.jsonl", ends + ["junk", {"session": "zz", "play": 99}])
        self.run_cli("show")
        d = self.load("show-2026-03-06_2330.json")
        tl = d["shows"][0]["tracklist"]
        self.assertEqual(tl[0]["audible_s"], 190)
        self.assertEqual(tl[0]["minutes_on_air_est"], round(200 / 60.0, 1))   # ended - time, under the 240 s length
        self.assertEqual(tl[2]["key_played"], "9A")
        self.assertEqual([x["feeds"] for x in tl], [False, True, True, True, True, True])
        self.assertEqual(d["shows"][0]["songs_with_feeds_on"], 5)
        self.assertEqual(d["totals"]["minutes_est"], round((5 * 600 + 200) / 60.0))
        self.assertNotIn("The end of each show is estimated from its last song.", d["notes"])
        # joined by time + deck when the end line has no session
        self.write_lines("history_ends.jsonl", [{"time": rows[0]["time"], "deck": "A", "ended": rows[0]["time"] + 100,
                                                  "audible_s": 99}])
        self.run_cli("show")
        self.assertEqual(self.load("show-2026-03-06_2330.json")["shows"][0]["tracklist"][0]["audible_s"], 99)

    def test_same_second_repeat_is_not_new(self):
        rows = [song(ts(2026, 5, 1, 20, 0), "Same Act", "Twice", deck="A"),
                song(ts(2026, 5, 1, 20, 0), "Same Act", "Twice", deck="B")]
        self.write_history(rows)
        self.run_cli("show", "--min-songs", "1")
        tl = self.load("show-2026-05-01_2000.json")["shows"][0]["tracklist"]
        self.assertEqual([x["first_play_ever"] for x in tl], [True, False])

    # ---- interrupted shows (Redwave restarted mid-show) ----

    def sessions(self, start, parts, ended=None):
        """songs every 5 min; parts: [(session, n songs, feeds, minutes off after this part)]"""
        rows, t = [], start
        for ses, n, feeds, off in parts:
            for i in range(n):
                extra = {"session": ses}
                if feeds is not None:
                    extra["feeds"] = feeds
                if ended is not None:
                    extra["ended"] = int(t) + ended
                rows.append(song(t, "Gap Act", "Song %d" % len(rows), duration=300.0, **extra))
                t += 300
            t += off * 60
        return rows

    def shows_of(self, rows, **kw):
        self.write_history(rows)
        got = rr.load_history(os.path.join(self.data, "history.jsonl"))[0]
        return rr.make_shows(got, 90, 1, set(), **kw)

    def test_restart_within_30_min_is_one_show(self):
        sh = self.shows_of(self.sessions(ts(2026, 5, 1, 20, 0), [("a", 4, True, 20), ("b", 4, True, 0)]))
        self.assertEqual([len(s["rows"]) for s in sh], [8])
        (a, b), = sh[0]["gaps"]
        self.assertEqual(round((b - a) / 60), 20)              # measured from the last song's end (start + length)
        self.assertEqual(round(rr.show_minutes(sh[0])), 40)    # 8 songs x 5 min; the 20 min off not counted

    def test_restart_after_30_min_is_a_new_show(self):
        sh = self.shows_of(self.sessions(ts(2026, 5, 1, 20, 0), [("a", 4, True, 31), ("b", 4, True, 0)]))
        self.assertEqual([len(s["rows"]) for s in sh], [4, 4])

    def test_gap_measured_from_the_real_end(self):
        # songs end after 2 min (history_ends): 25 min after the next start would be 28 min off from the end
        rows = self.sessions(ts(2026, 5, 1, 20, 0), [("a", 3, True, 27), ("b", 3, True, 0)], ended=120)
        self.assertEqual([len(s["rows"]) for s in self.shows_of(rows)], [3, 3])   # 3 + 27 = 30 min off: new show
        rows = self.sessions(ts(2026, 5, 1, 20, 0), [("a", 3, True, 25), ("b", 3, True, 0)], ended=120)
        self.assertEqual([len(s["rows"]) for s in self.shows_of(rows)], [6])      # 28 min: the same show

    def test_long_break_with_redwave_open_keeps_90_min_rule(self):
        sh = self.shows_of(self.sessions(ts(2026, 5, 1, 20, 0), [("a", 3, True, 60), ("a", 3, True, 0)]))
        self.assertEqual([len(s["rows"]) for s in sh], [6])
        self.assertEqual(sh[0]["gaps"], [])                    # not an interruption: Redwave stayed open
        sh = self.shows_of(self.sessions(ts(2026, 5, 1, 20, 0), [("a", 3, True, 100), ("a", 3, True, 0)]))
        self.assertEqual([len(s["rows"]) for s in sh], [3, 3])

    def test_several_interruptions_across_midnight_and_month_end(self):
        rows = self.sessions(ts(2026, 5, 31, 23, 30), [("a", 3, True, 10), ("b", 3, True, 10), ("c", 3, True, 0)])
        sh = self.shows_of(rows)
        self.assertEqual([len(s["rows"]) for s in sh], [9])
        self.assertEqual(len(sh[0]["gaps"]), 2)
        self.run_cli("month", "--date", "2026-05", "--min-songs", "1")
        d = self.load("month-2026-05.json")
        self.assertEqual(d["totals"]["shows"], 1)
        self.assertEqual(d["totals"]["songs"], 9)              # the whole show belongs to the month it started in
        self.assertEqual(d["shows"][0]["interruptions"], 2)
        self.assertIn("interrupted", d["about"]["fields"]["shows[]"])

    def test_practice_then_show_is_split(self):
        sh = self.shows_of(self.sessions(ts(2026, 5, 1, 20, 0), [("p", 4, False, 5), ("s", 4, True, 0)]))
        self.assertEqual([len(s["rows"]) for s in sh], [4, 4])

    def test_show_then_restart_with_feeds_off_is_the_same_show(self):
        # the feeds are off after every restart: switched on late, or not at all
        rows = self.sessions(ts(2026, 5, 1, 20, 0), [("s", 4, True, 5), ("t", 4, False, 0)])
        rows[-1]["feeds"] = True
        self.assertEqual([len(s["rows"]) for s in self.shows_of(rows)], [8])
        rows = self.sessions(ts(2026, 5, 1, 20, 0), [("s", 4, True, 5), ("t", 4, False, 0)])
        self.assertEqual([len(s["rows"]) for s in self.shows_of(rows)], [8])

    def test_old_lines_without_session_use_the_gap_rule(self):
        rows = self.sessions(ts(2026, 5, 1, 20, 0), [(None, 3, None, 40), (None, 3, None, 0)])
        for r in rows:
            del r["session"]
        sh = self.shows_of(rows)
        self.assertEqual([len(s["rows"]) for s in sh], [6])
        self.assertEqual(sh[0]["gaps"], [])

    def test_same_show_option(self):
        rows = self.sessions(ts(2026, 5, 1, 20, 0), [("a", 4, True, 20), ("b", 4, True, 0)])
        self.assertEqual([len(s["rows"]) for s in self.shows_of(rows, same_show_minutes=10)], [4, 4])

    def test_live_only(self):
        practice = [dict(r, feeds=False) for r in SHOW2]
        live = [dict(r, feeds=True) for r in SHOW3]
        self.write_history(SHOW1 + practice + live)       # SHOW1 has no feeds field: unknown, kept
        self.run_cli("year", "--date", "2026", "--live-only")
        y = self.load("year-2026.json")
        self.assertEqual(y["totals"]["shows"], 2)
        self.assertEqual(y["left_out"]["feeds_off"], {"groups": 1, "songs": 5})
        self.assertTrue(y["settings"]["live_only"])
        code, out = self.run_cli("list", "--live-only")
        self.assertIn("stream feeds off", out)

    def test_own_ratings_and_dated_changes(self):
        self.write_history(self.all_rows())
        with open(os.path.join(self.data, "my_ratings.json"), "w", encoding="utf-8") as f:
            json.dump({"_format": "x",
                       "Made Up Band - Loop Two": {"artist": "Made Up Band", "title": "Loop Two", "stars": 5, "time": 1},
                       "Nobody Real - Café Song": {"artist": "Nobody Real", "title": "Café Song", "stars": 3, "time": 1},
                       "bad": {"artist": "X", "title": "Y", "stars": 9}}, f, ensure_ascii=False)
        self.write_lines("ratings_history.jsonl", [
            {"time": ts(2026, 3, 9, 10, 0), "artist": "Nobody Real", "title": "Café Song", "stars": 4},
            {"time": ts(2026, 3, 9, 11, 0), "artist": "Nobody Real", "title": "Café Song", "stars": 3},
            {"time": ts(2026, 3, 9, 12, 0), "artist": "Fake DJ", "title": "Ending", "stars": 2},
            {"time": ts(2026, 3, 9, 12, 5), "artist": "Fake DJ", "title": "Ending", "stars": 0},   # cleared again
            {"time": ts(2026, 4, 2, 9, 0), "artist": "April Act", "title": "Track 1", "stars": 4},
            "not json"])
        self.run_cli("month", "--date", "2026-03")
        m = self.load("month-2026-03.json")
        self.assertEqual([(x["title"], x["own_stars"]) for x in m["my_top_rated"]], [("Loop Two", 5), ("Café Song", 3)])
        self.assertEqual(m["rated_in_period"], [{"artist": "Nobody Real", "title": "Café Song", "stars": 3,
                                                 "date": "2026-03-09"}])
        tl = {x["title"]: x for s in m["shows"] for x in s["tracklist"]}
        self.assertEqual(tl["Cafe Song"]["own_stars"], 3)          # the fold: "NOBODY REAL - Cafe Song"
        self.assertNotIn("own_stars", tl["Loop One"])
        self.assertEqual(m["top_rated"], [])                       # no chat ratings file: nothing there
        self.run_cli("month", "--date", "2026-04")
        self.assertEqual([x["title"] for x in self.load("month-2026-04.json")["rated_in_period"]], ["Track 1"])

    def test_about_tells_an_ai_not_to_invent(self):
        self.write_history(self.all_rows())
        self.run_cli("show")
        d = self.load("show-2026-04-01_1900.json")
        rules = " ".join(d["about"]["rules_for_an_ai"])
        self.assertIn("Do not invent", rules)
        self.assertIn("all-time", rules)
        for key in ("totals", "most_played_songs", "top_rated", "new_songs", "bpm"):
            self.assertTrue(any(key in k for k in d["about"]["fields"]), key)


if __name__ == "__main__":
    unittest.main()
