# Show recaps

Redwave keeps a list of every song that goes on air. `tools/redwave_recap.py`
turns that list into a **recap file** for one show, a week, a month or a year.
You can give the file to an AI chat and ask it to write a recap for your
socials, or use it to make recap cards.

The script only reads Redwave's files. It never changes them, and it does not
need Redwave to be running.

## What you need

- **Python 3.8 or newer.** On Windows, get it from python.org or the Microsoft
  Store. Nothing else needs to be installed.
- **Some songs played in Redwave.** A song is written to the list once it has
  been audible on air for about 15 seconds.

## Run it

Open a terminal in the Redwave folder. On Windows, Shift + right-click the
folder and choose "Open in Terminal". Then run:

    python tools/redwave_recap.py list

This shows every show it found, with its id, start and end, number of songs
and whether it is counted. Then make a recap:

    python tools/redwave_recap.py show                    the latest show
    python tools/redwave_recap.py show --date 2026-12-20  the show(s) of that day
    python tools/redwave_recap.py week                    the week of the latest show
    python tools/redwave_recap.py week --date 2026-W51    a given week (or any date in it)
    python tools/redwave_recap.py month --date 2026-12
    python tools/redwave_recap.py year --date 2026

Each run prints the file it wrote. Files go into **Documents\Redwave Recaps**,
for example `show-2026-12-20_1255.json` or `month-2026-12.json`. Running the
same command again replaces that file.

## Practice versus a show

Redwave cannot tell a live show from practice at home yet. The script groups
songs into shows by the gaps between them:

- A new show starts after **90 minutes** without a new song while Redwave
  stays open (a long talk break is not a new show). A show can cross
  midnight, and it belongs to the week, month and year it started in.
  Change the gap with `--gap 60`.
- **Interrupted shows:** if Redwave was closed or crashed and comes back
  within **30 minutes** of the last song ending, it is the same show, however
  many times it happens. The recap lists each interruption (when, how long),
  and the time Redwave was off does not count as time on air. Change it with
  `--same-show 15`. Newer Redwave versions record this (a session per app
  start); older histories only use the 90-minute rule. For a longer
  interruption (a power cut, a reboot), run the recap with a bigger
  `--same-show`, for example `--same-show 60`, to keep it one show.
- Practice right before a show is not glued to it: if the part before the
  restart had **Send stream feeds** off for every song and the part after has
  them on, that is a new show. The other way round stays one show, because
  the feeds are always off after Redwave starts.
- Groups with fewer than **5 songs** are left out (quick tests, a song
  checked at home). Change this with `--min-songs 8`.
- To leave out practice sessions, use `--exclude` with a date or a show id
  from `list`:

      python tools/redwave_recap.py month --exclude 2026-12-08 --exclude 2026-12-10_1731

Each recap says what was left out and why.

If you only switch on **Send stream feeds** when you are live, `--live-only`
leaves out the shows where the feeds were off for every song (histories from
before Redwave recorded that are kept).

## Options

Put these after the command, for example `show --out D:\Recaps`.

| Option | What it does |
|---|---|
| `--data FOLDER` | Redwave's data folder. The default is the app's own: `%APPDATA%\decks4all` on Windows, `~/Library/Application Support/decks4all` on macOS, `~/.local/share/decks4all` on Linux. |
| `--out FOLDER` | Where recaps go (default `Documents\Redwave Recaps`). It cannot be inside the data folder. |
| `--ratings FILE` | A song ratings file. The default is the `ratings_file` set in Redwave's settings.conf, if there is one. |
| `--min-votes N` | Votes a song needs to be in "top rated" (default 3), so a single 5-star vote doesn't win. |
| `--gap MIN`, `--same-show MIN`, `--min-songs N`, `--exclude ...`, `--live-only` | See above. |
| `--top N` | Length of the top lists (default 10). |

## What is in a recap

- totals: shows, songs played, different songs, artists, and estimated hours
- the full tracklist of each show, with times, BPM and deck
- most played songs and artists
- new songs (first played in this period)
- the BPM range and average
- the longest show and the busiest day
- top rated songs with their vote counts, if you have a ratings file
- your own stars: the songs you rated that were played (`my_top_rated`), and
  the songs you rated inside the period, with the date (`rated_in_period`).
  You give them in Redwave's library window (click the stars).

Newer Redwave versions also record when each song really ended, how long it
was audible, its key, and whether "Send stream feeds" was on. The recap uses
them when they are there, and estimates otherwise.

The file starts with an `about` section that explains every field and its
limits to an AI, including "don't invent numbers that aren't here".

**Privacy.** A recap holds songs and totals only: no user name, no folder
paths, no computer name, no chat and no viewers. It does include your local
time zone, so the times are right. Read it before you share it, as you would
any file.

## What the numbers can't tell you

- Times are when a song went on air, about 15 seconds after it became audible.
  Hours on air are **estimates** from those start times.
- BPM is the deck's tempo when the song went on air, after any tempo or sync
  change.
- Ratings from a ratings file (a stream bot's votes) have no dates. They are
  all-time totals, so a recap never says a song was "rated this month". Your
  own ratings do have dates, from the day you give them.
- There are no listener, viewer, chat or request numbers.
- Songs are named as your files are tagged. Fix the tags if names look wrong.

## Example prompt for an AI

Attach the recap file (for example `show-2026-12-20_1255.json`) and write:

> This JSON is a recap of my DJ show, made by Redwave. Read its "about"
> section first and follow its rules. Write a short, upbeat recap post for my
> socials (about 120 words): when it was, how long, how many songs, a few
> highlights from the tracklist, the BPM range, and the top rated song with
> its vote count. Use only the facts in the file, say "about" for estimates,
> and don't invent anything that isn't there. Then give me a three-line
> version for a story or a card.

For a month or a year, ask for "the month in numbers": shows, songs, hours,
the most played artist, new songs, the busiest day and the top rated songs.
