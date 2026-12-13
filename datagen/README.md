# Meltdown datagen

Generates our own training data for the [tuner](../tuner/README.md) by letting Meltdown play itself.

The engine does the heavy lifting (`meltdown-chess-engine datagen ...`). This tool runs one engine process per core, shows live stats while they generate and merges the results into a single file for the tuner.

## Setup

```
./scripts/build.sh --release       # builds .build/meltdown-chess-engine (a dev build is much slower)
```

With the nix dev shell (`nix develop`), `meltdown-datagen` is already on the PATH. It is built from `datagen/`, so re-enter the shell after changing the tool, or run it from source with `cd datagen && python -m meltdown_datagen ...` (rich is included in the shell).

Without nix:

```
pip install -e datagen             # installs the 'meltdown-datagen' command (requires python 3.10+)
```

Or without installing: `cd datagen && python -m meltdown_datagen ...` (requires `pip install rich`).

Run it from the repository (or pass `--engine`): the default engine is `.build/meltdown-chess-engine` and runs are written to `datagen/data/`.

## Usage

```
# generate 5M positions on all cores but one - stop any time with ctrl+c
meltdown-datagen run -n 5000000

# merge the worker files: drop duplicates and invalid lines, shuffle
meltdown-datagen merge datagen/data/<run> -o datagen/data/meltdown-5m.book

# inspect a data set - optionally compared to another one
meltdown-datagen stats datagen/data/meltdown-5m.book --reference tuner/training-data/lichess-big3-resolved.book
```

Useful `run` options:

```
-j, --workers            engine processes (default: cores - 1)
-n, --positions          stop after this many positions
--min-nodes/--max-nodes  soft node limit per move - picked randomly per game (default: 3000-10000)
--nodes                  fixed node limit per move
--positions-per-game     max positions kept per game (default: 10)
--frc                    percent of games starting from a random Chess960 position (default: 0)
--dfrc                   percent of those where black gets another setup than white (default: 0)
--draw-keep              percent of the kept positions written for drawn games, 0-100 (default: 75)
--phase-balance          strength of the game phase balancing of the kept positions, 0-100 (default: 100)
--syzygy                 syzygy path - endgames are ended with the exact tablebase result
--seed                   base seed - worker i uses seed + i (runs are reproducible)
```

Each run is written to its own directory with the worker files (`worker_XX.book`), the run config (`run.json`), the final stats (`stats.json`) and the engine's stderr (`worker_XX.log`).

## How the data is generated

For each game the engine:

1. Plays 6-10 random moves from the start position - the standard one, or with `--frc` a random Chess960 position (optionally a different one for black with `--dfrc`). The opening is discarded if the position is too unbalanced.
2. Plays the game with a soft node limit per move.
3. Records the quiet positions: not in check, the best move is not a capture or promotion, and the game is not already decided.
4. Ends the game by checkmate, stalemate, repetition, the fifty move rule, insufficient material, syzygy or adjudication (decisive or drawn scores for several moves).
5. Keeps a sample of the recorded positions, balanced by game phase (see [Phase balancing](#phase-balancing)), and labels them with the game result. Drawn games keep fewer positions (see [Draw rate](#draw-rate)).

The output uses the tuner's format with the search score (white's view, engine units) as an extra field for blended labels later:

```
<fen> [<result>] <score>
```

FENs use X-FEN castling rights: `KQkq` for standard chess and for the outermost Chess960 rooks, file letters for inner rooks (the FEN parser reads both).

### Phase balancing

Games pass through the middle game phases quickly, as trades remove 2-8 phase points at once (a queen trade alone is 8). A uniform sample of the recorded positions therefore has few middle game positions (eg. ~4% in phase 15-17) and many positions with all pieces on the board. The kept positions are sampled with weight `(1 / frequency of their phase) ^ strength`, where the frequency is counted over all positions recorded so far by the worker. With the default strength (`--phase-balance 100`) the phase distribution is close to lichess-big3-resolved's. `--phase-balance 0` keeps a uniform sample. It costs no speed - the same games are played, only other positions are kept.

### Draw rate

Self-play between equal engines from balanced openings draws a lot: ~36% of the games, where lichess-big3-resolved has ~20% drawn positions. A wider opening limit, longer or stricter draw adjudication and a different node limit for each side all left it at 36-41% (320 games each). Drawn games therefore keep fewer positions: `--draw-keep 75` (the default) writes 75% of the usual sample for a drawn game, which gives ~31% drawn positions. It costs ~10% of the positions per second. The dashboard's result shares count positions, the game count is shown beside them.

## Is the data any good?

The dashboard and `stats` show the distributions that most often reveal biased data:

* **Results**: a high draw rate usually means too few nodes or too much draw adjudication.
* **Game phase**: compare with the reference - long games produce many endgame positions.
* **Side to move** should be close to 50%.
* **Duplicates**: a high rate means the openings are not random enough. Chess960 starts (`--frc`) help here.

The real test is a tuning run on the data followed by an SPRT against the terms tuned on lichess-big3-resolved.
