## Fastchess SPRT tests

Local alternative to OpenBench - runs SPRT tests on a single machine using
[fastchess](https://github.com/Disservin/fastchess).

### Setup

Build fastchess (or download a release) and either put it in `PATH` or point to it:

```
git clone https://github.com/Disservin/fastchess.git
make -C fastchess -j
export FASTCHESS=$(pwd)/fastchess/fastchess
```

`jq` is required for reading the config.

Optionally copy `config.json.example` to `config.json` to adjust the settings - otherwise the
example config is used.

### Running

```
./tests/fastchess/run-sprt.sh main
```

This builds the current working tree (including uncommitted changes) as `meltdown-dev` and the
provided ref as `meltdown-base`. The base is built from a temporary git worktree, so the current
checkout is never touched. Leave out the ref to reuse the previously built engines.

The results are written to the `outputs` directory. Each opening is played twice (once from each
side) and the result is reported with pentanomial statistics.

### Guidelines

* `concurrency`: number of *physical* cores - leave one free if the machine is used meanwhile.
* `time_control`: `8+0.08` (STC) for most tests - verify bigger changes at `40+0.4` (LTC).
* `sprt`: `[0, 5]` for gainers, `[-5, 0]` for non-regression (simplifications, refactors).
* `opening_book`: the included `8moves_v3.pgn` works, but an unbalanced book such as
  `UHO_Lichess_4852_v1.epd` (from the [Stockfish books](https://github.com/official-stockfish/books))
  resolves SPRT tests notably faster. EPD books are detected by their extension.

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
/sprt tc=8+0.08 bounds=0,5 minutes=60
```

Only users with write access can start a test and pull requests from forks are not supported.
For stacked changes, open each pull request against the branch it's based on - then every
`/sprt` tests exactly that change.
