## Fastchess matches

Local alternative to OpenBench - runs SPRT tests and fixed-games matches (eg. release tests) on a
single machine using [fastchess](https://github.com/Disservin/fastchess).

### Setup

Build fastchess (or download a release) and either put it in `PATH` or point to it:

```
git clone https://github.com/Disservin/fastchess.git
make -C fastchess -j
export FASTCHESS=$(pwd)/fastchess/fastchess
```

`jq` is required for reading the config.

### Running

```
./tests/fastchess/run-match.sh main                              # SPRT: the working tree against main
./tests/fastchess/run-match.sh -c release-ltc v1.9 main -d       # release test: main against v1.9 at LTC
./tests/fastchess/run-match.sh -c release-stc v1.9 path/to/meltdown --threads 4
```

`run-match.sh [options] [<base> [dev]]` builds the two versions and plays them against each other.
A version is a git ref (branch, tag or commit) or the path to an engine binary - dev defaults to the
current working tree (including uncommitted changes). Refs are built from a temporary git worktree,
so the current checkout is never touched. Leave out both versions to reuse the previously built
engines. In the results the engines are named after their branch or ref.

The results are written to the `outputs` directory. Each opening is played twice (once from each
side) and the result is reported with pentanomial statistics from dev's view.

### Pausing and resuming

A match can be split over several sessions, eg. an LTC test over a few evenings:

```
./tests/fastchess/run-match.sh main -d        # ctrl-c: pause
./tests/fastchess/run-match.sh --resume -d    # continue the newest paused match
./tests/fastchess/run-match.sh --resume tests/fastchess/outputs/results_<name>.txt
```

`ctrl-c` pauses the match: no new game pairs are started, the running ones are played to the end, and
fastchess saves the match and stops - no game is lost. A second `ctrl-c` stops at once (the running
games are dropped, the match can still be resumed). `--resume` continues with the same engines,
settings, statistics and the next openings, and appends to the same results and games files. The
engines are copied next to the results for that (`outputs/engines_<name>`), so building other
engines meanwhile is fine - they're deleted with the saved match (`state_<name>.json`) when the
match is finished.

Pausing needs the fastchess of the nix dev shell, which is patched for it
(`patches/fastchess-pause.patch`, SIGUSR1 pauses). With another fastchess `ctrl-c` stops at once,
and the match can be resumed in the same way.

### Configs

The settings are taken from a config in `configs/`, chosen with `-c/--config` (default: `sprt`):

| config        | games         | time control | hash   | book                      |
| :------------ | :------------ | :----------- | :----- | :------------------------ |
| `sprt`        | SPRT `[0, 3]` | `8+0.08`     | 16 MB  | `UHO_Lichess_4852_v1.epd` |
| `release-stc` | 1000          | `8+0.08`     | 128 MB | `Pohl.epd`                |
| `release-ltc` | 1000          | `40+0.4`     | 128 MB | `Pohl.epd`                |

`--config` also takes a path to your own config. `--games`, `--tc`, `--threads`, `--hash`, `--book`
and `--concurrency` override the config - see `run-match.sh --help`. The concurrency is `auto` in the
configs: the number of cores divided by the threads, so the engines don't compete for cores.

The books are downloaded to `tests/books` on the first run (`opening_book_url` in the config): the
unbalanced `UHO_Lichess_4852_v1.epd` from the [Stockfish books](https://github.com/official-stockfish/books)
resolves SPRTs faster, and the balanced Pohl book (the one OpenBench uses) is closer to real games.

### Dashboard

`meltdown-match` shows a running (or finished) match as a live terminal dashboard: Elo, LLR between the
bounds (for SPRT runs), W/L/D, pentanomial pairs, game endings and graphs of the LLR and Elo over the games.

```
./tests/fastchess/run-match.sh --dashboard main    # run the match in the dashboard

meltdown-match                                     # follow the newest results file (eg. in another terminal)
meltdown-match tests/fastchess/outputs/results_<time>.txt
meltdown-match --once <file>                       # print the current state and exit
```

With the nix dev shell (`nix develop`) `meltdown-match` is already on the PATH. Without nix:
`pip install -e tests/fastchess/dashboard` (requires python 3.10+ and installs rich).

The stats are taken from fastchess' reports, which are printed every 10 game pairs. Following a file
can be stopped with `ctrl-c` without stopping the match. With `--dashboard`, `ctrl-c` pauses or stops the
match (see above) - fastchess doesn't print final results then, so the last report is shown.
When the match is over the result is printed below the dashboard in a few plain lines.

### Guidelines

* `concurrency`: `auto` uses all cores - use the number of *physical* cores if they're hyperthreaded and
  leave one free if the machine is used meanwhile.
* `time_control`: `8+0.08` (STC) for most tests - verify bigger changes at `40+0.4` (LTC).
* `sprt`: `[0, 3]` for gainers, `[-3, 0]` for non-regression (simplifications, refactors).
* `opening_book`: EPD and PGN books are detected by their extension - the included `8moves_v3.pgn`
  works without a download.

### GitHub Actions

The `SPRT` workflow runs the same test on a GitHub runner. Start it from the Actions tab (or
`gh workflow run sprt.yml -f dev=<branch> -f base=main`) with:

* `dev` / `base`: branches, tags or commits to test against each other.
* `max_minutes`: the test is stopped after this many minutes (max 330), unless the SPRT is
  concluded before.
* `time_control`, `elo0` and `elo1`: same as in the config.

The verdict and the last reported stats are shown in the run summary, and the results and games
are uploaded as an artifact. Runners only have a few cores, so tests are slower than locally.

#### Pull request command

Comment `/sprt` on a pull request to test it against its base branch - the result is posted as a
comment on the pull request in the same format as OpenBench results. Options (all optional):

```
/sprt tc=8+0.08 bounds=0,3 minutes=60
```

Only users with write access can start a test and pull requests from forks are not supported.
For stacked changes, open each pull request against the branch it's based on - then every
`/sprt` tests exactly that change.
