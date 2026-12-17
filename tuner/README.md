# Meltdown Tuner

The tuner is based on the [paper](https://github.com/AndyGrant/Ethereal/blob/master/Tuning.pdf) published by Andy Grant.

Inspiration has been drawn by [Ethereal tuner](https://github.com/AndyGrant/Ethereal/blob/master/src/tuner.h) (tuner in general) and [Weiss tuner](https://github.com/TerjeKir/weiss/blob/95b0951bcca19e64f6b4dc81e3270f3a67b64f8f/src/tuner/tuner.h) (AdamW specifics).

Special thanks to [Sam Roelants](https://github.com/sroelants) / [Simbelmyne](https://github.com/sroelants/simbelmyne) for giving me reality checks, being a beautiful rubber duck and helping me point at potential issues while implementing the tuner.

## How to run the tuner

The tuner operates on the popular training data set [lichess-big3-resolved](https://archive.org/details/lichess-big3-resolved.7z), or any book in the common formats: `<fen> [<result>]`, `<fen> [<result>] <score>` (our own datagen), EPD with `c9 "1-0";` or `<fen> | <score> | <wdl>`.

1. Enter the nix dev shell (`nix develop`), which provides the `meltune` binary
2. Download training data by running `tuner/scripts/download-training-data.sh`
3. Run `tuner/scripts/run.sh` (arguments are passed on to `meltune tune`, see `meltune --help`)

The tuner will run from a baseline of 0 meaning that an absolute clean tuning will be performed.
This is done to avoid potential pitfalls where the training might get overly fitted / stuck on a certain evaluation parameters that might turn out to be destructive.
Use `--init current` to fine tune from the current values instead.

The results are automatically written to the file `tuned_terms.h` in the `evaluation/generated/` sub folder - at every checkpoint, so an interrupted tuning still leaves the best terms so far.

## meltune

The tuning itself is done by [meltune](https://github.com/hansbinderup/meltune), a standalone tuner that any engine can plug into. It is pulled in as a meson subproject (`subprojects/meltune.wrap`). Meltdown's part is small:

* `src/evaluation/term_tracer.h` declares the trace from `TERM_LIST` with the meltune macros (`thread_local`, as books are traced on all cores)
* the `ADD_SCORE` macros in `term_methods.h` trace each term with `MELTUNE_TRACE(...)` - this only exists in tuning builds, so the engine itself is unchanged
* `tuner/src` tells meltune how to trace one position (`tuner/src/tuner/traces.h`: the layout with the current values, the phase / scale factor / fifty move factors and the format of `tuned_terms.h`). `meltune::runTuner` does the rest: book reading, tracing on all cores, the dashboard and writing `tuned_terms.h`

```
meltdown-tuner [book|data.mlt] [options]   trace the book (or load a traced file), tune and write tuned_terms.h
meltdown-tuner export [book] <out.mlt>     only trace the book - tune the file later
meltdown-tuner info [book|data.mlt]        data set summary, trace check and fitted K
```

`--output FILE` writes the tuned terms somewhere else than `src/evaluation/generated/tuned_terms.h`.

`tuner/scripts/run.sh` tunes through the engine of a tuning build with the `meltune` binary from the dev shell. The engine answers `meltune export` in its UCI loop (`src/interface/uci_handler.h`), which traces the book and hands meltune the format of `tuned_terms.h` and Meltdown's defaults:

```
meltune tune --engine .build-tuning/meltdown-chess-engine [book] [options]
```

`meltdown-tuner` gives the same result. The tuner itself is shared in `tuner/src/tuner/engine_tuner.h`. The meltune version is pinned twice and must match: the flake input in `flake.nix` (the binary) and `subprojects/meltune.wrap` (the headers the engine is built with).

## SPSA

`tuner/scripts/spsa.sh` tunes the search parameters with `meltune spsa`. Download its opening book first with `tuner/scripts/download-spsa-book.sh`. By default it tunes the pruning parameters at 5+0.05 with resign and draw adjudication, on all threads. Options are passed on to `meltune spsa` and override the defaults (eg. `--tc 8+0.08 --iterations 2000`, or `--params FILE` for other parameters). The state and the current values are kept in `.spsa/`. `ctrl-c` pauses (the started steps are played to the end first, a second `ctrl-c` stops at once), and running `spsa.sh` again continues with the same engine and parameters, even if the code changed meanwhile - so a tuning can be spread over several days. `spsa.sh --new` starts over with a fresh build.

The options (optimizer, schedule, loss, K, epochs, ...) are the same as for meltune - see [meltune](https://github.com/hansbinderup/meltune). For Meltdown K defaults to 3.0, as search margins etc. depend on the scale of the evaluation.

## How the tuner works

First, please read the [paper](https://github.com/AndyGrant/Ethereal/blob/master/Tuning.pdf) provided from Andy Grant.

The provided training data contains a fen position and an evaluation for that given position. The evaluation can be:

```
0.0: lost position
0.5: drawn position
1.0: won position
```

### Terms

First we need to understand the concept of `Terms`. A term is a value, or range of values, that will be evaluated based on certain conditions.

The simplest term is probably `pieceValues`. This is a representation of the value of a piece. Traditionally the pieces are evaluated as:

```
pawn: 100
knight: 300
bishop: 300
rook: 500
queen: 900
```
This means that for each of given piece we can evaluate a score with a multiplier from the table above.

Eg: both players have all pieces; except one side is missing a rook: we have a score difference of 500.

## Traces

In terms of tuning, score difference is the important word here. We actually don't care much about how many pawns, etc. each player have. We care about the `difference`.

For a "normal static evaluation" we have to consider each piece, but for our training data we have a snapshot of a position. The position will never change during our entire training. 

For each position (7.2m~ with the given data set) we have 7.2m positions with 100s of terms. Iterating all (480 as we speak) terms for each position would take forever. And it wouldn't give us much information as many of the terms would result in 0s (32 pieces on eg 64 * 6 psqt values) etc.

So to speed up our computations we store a trace of each term. The trace is from White's point of view. So a positive values => in favor of white; negative value => favor of black.

An example could be:

```
White: 4 pawns, 2 bishops, 1 rook, 1 queen, 1 king
Black: 3 pawns, 1 knight, 1 rook, 1 queen, 1 king
```
The resulting trace would be:

```
trace { 1, -1, 2, 0, 0, 0 ... } where { pawns, knights, bishops, rooks, queens, king ...}
```
This list goes on and on with all 100s of terms. Notice the "0" values. This means that the evaluaton of given term is the same for both sides; ie it's not actually present in our position's scoring as they're cancelling eachother out.

## Linear evaluation

Using the trace list from above with a list of coefficients (our tuning) we can actually replicate the static evaluation - but as a simplified linear evaluation.

This linear evaluation will be so much faster to calculate. And remember, the trace does not change for a given position.

Now we have a data representation that can be evaluated fast and in a linear way. Exactly what we needed for computing a gradient descent.

Examples from above: 

```
trace { 1, -1, 2, 0, 0, 0 ... } where { pawns, knights, bishops, rooks, queens, king ...}
pawn: 100, knight: 300, bishop: 300, rook: 500, queen: 900

linearEval = 1 * 100 + -1 * 300 + 2 * 300 = 400
```

The linear evaluation is therefore 400 (in favor of White) which is the same as if we did a static evaluation from the same position (with piece values as our only term (for simplicity)).

## Generating tuning values

When we start the tuning all terms will be set to 0. An error is calculated based on our modified evaluation.
This is done with the help of the `sigmoid` function which maps our score from `[0.0, 1.0]`; for compatibility with the training set.

An error is computed and the gradient is based on that.

Next epoch the values will have changed, based on the above, and we repeat that step millions of times. Each position will provide some useful information about our evaluation and those are stored in the coefficients.

This means that each epoch would improve our evaluation - that is if our terms are actually useful and provide information about the given position. This is the job for us, humans :) (at least when not using NNUE..)

## Mirroring the static evaluation

The linear evaluation must compute the same score as the static evaluation - otherwise we tune a different function than the one the engine plays with.

Besides the game phase, the static evaluation scales the score in two ways:

```
eg scale factor: the eg score is scaled for drawish endgames (see 'computeEgScaleFactor')
fifty move rule: the score is scaled towards a draw as the halfmove clock increases
```

Both are stored per position in the mg and eg factors that meltune multiplies the mg/eg sums with (see `computeFactors` in `tuner/src/tuner/traces.h`).

NOTE: the eg scale factor depends on which side is winning, so it is computed with the current terms (from `tuned_terms.h`) when the book is traced.

Before tuning, meltune verifies this by replaying every position with the current terms and comparing it to the static evaluation (the `traces` line of the dashboard, or `meltune info traces.mlt`):

```
traces  linear vs static eval: avg deviation 0.704 | max 1.980  ok
```

The deviation should only be a few points from integer rounding in the engine. A larger deviation means that a term is not traced correctly (eg. a missing `ADD_SCORE`) or that the scaling differs.

## King safety

King safety is not linear: the `safety` terms are summed to a king danger score for each king, which is applied as:

```
mg: -clamp(danger, 0, 4000)^2 / 720
eg: -max(danger, 0) / 20
```

This is a meltune group (`kingSafety`): the safety inputs are traced for each king separately (`s_safetyTrace`, from the perspective of the player whose king is in danger) and added as one group instance per king, +1 for White's king and -1 for Black's. meltune computes the gradient through the formula.

NOTE: the gradient of `danger^2` is zero when there's no danger, so with `--init zero` meltune starts the group inputs from their current values in `tuned_terms.h` instead of 0.

## Complexity

The `complexity` terms are summed (eg values only) and adjust the eg score towards or away from a draw:

```
eg += sign(eg) * max(complexity, -|eg|)
```

The adjustment can at most bring the eg score to 0. This is meltune's complexity (`layout.complexity.eg`, no upper limit): the complexity inputs are traced separately (`s_complexityTrace`) and meltune computes the gradient through the clamp. The complexity terms start from 0 like the linear terms.

## Defaults

The defaults match the previous tuner: Adam (without bias correction) with mini-batches of 16384 positions for 100 epochs, the learning rate multiplied by 0.3 every 25 epochs, MSE loss and 10% of the positions kept for validation. See [meltune](https://github.com/hansbinderup/meltune) for what the dashboard and the final report show, and for the other optimizers, schedules and losses.
