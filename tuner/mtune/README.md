# mtune

A Texel style tuner for hand crafted evaluations that any engine can plug into.

* **Zero cost for the engine.** The engine only includes `mtune/trace.h`. Its trace macros expand to nothing unless `MTUNE_TRACING` is defined, so the evaluation of a normal build is untouched (for Meltdown the `.text` section of the engine is byte for byte identical with and without mtune).
* **Engine agnostic.** The engine writes its traces to a `.mtd` file once. The `mtune` binary tunes that file, with no engine code involved. Engines in other languages only need to write the (simple) file format below.
* **Fast.** Positions are stored as sparse coefficients in one contiguous array and tuned with mini-batches on all cores.
* **Modern optimisation.** Adam, AdamW or NAdam, step or cosine learning rate schedules with warmup, MSE or cross entropy loss, a fitted K, blending of game results with search scores, a validation set with early stopping, and the best validation parameters are kept.
* **Numbers for the humans.** A live dashboard while tuning, plus per term standard errors, coverage and a per table report: which terms the data actually determines, which are noise, and how far the tune moved from the engine's current values.

Header only, C++20, no dependencies (OpenMP is optional).

## Plugging an engine in

### 1. Declare the terms once

Most HCE engines already have an X-macro list of their terms. mtune uses it to generate the trace:

```cpp
#include "mtune/trace.h"

#define MY_TERMS(X)      \
    X(pieceValues, 6)    \
    X(psqtKnights, 64)   \
    X(knightMobility, 9)

struct Weights { /* the engine's own tables, eg. std::array<Score, 6> pieceValues; ... */ };

MTUNE_DECLARE_TRACE(Trace, MY_TERMS)                      // struct Trace { std::array<int16_t, 6> pieceValues; ... }
constexpr auto s_termInfos = MTUNE_TERM_INFOS(MY_TERMS);  // names + sizes for the tuner
MTUNE_TRACE(inline Trace g_trace {};)                     // only exists in tracing builds
```

### 2. Trace where the terms are applied

```cpp
score += weights.knightMobility[moves];
MTUNE_TRACE(g_trace.knightMobility[moves] += us == White ? 1 : -1;)
```

Wrapping this in the engine's own `ADD_SCORE` style macro keeps the evaluation readable (see `src/evaluation/term_methods.h` in Meltdown). Anything inside `MTUNE_TRACE(...)` disappears completely in normal builds.

### 3. Export the traces (tracing build only)

```cpp
#include "mtune/dataset.h"

auto layout = mtune::Layout::fromInfos(s_termInfos);
for (size_t i = 0; i < layout.parameters(); i++)
    layout.setCurrent(i, currentMg(i), currentEg(i)); // the values the engine uses now

mtune::TraceWriter writer("traces.mtd", layout);

for (each position in the book) {
    g_trace = {};
    const int eval = evaluate(position); // fills g_trace

    writer.add({
        .result = result,          // 1.0 / 0.5 / 0.0 from white's point of view
        .score = searchScore,      // optional: white's pov, used with --lambda
        .mgFactor = phase / 24.0,  // everything the engine multiplies the mg sum with
        .egFactor = (24 - phase) / 24.0 * egScale,
        .offset = 0.0f,            // untraced (or non linear) part of the eval, white's pov
        .staticEval = whitePovEval,
    }, mtune::flatTrace(g_trace));
}
```

The tuner reproduces the evaluation as `mgFactor * Σ w·mg + egFactor * Σ w·eg + offset`. Put every scaling the evaluation does (phase, endgame scale factors, fifty move scaling) into the two factors, and everything the tuner should not touch into `offset`.

### 4. Check and tune

```
mtune info traces.mtd
mtune tune traces.mtd --json results.json
```

`info` replays every position with the engine's current values and compares it to the static evaluation. A deviation of a few points (integer rounding) means the traces are right. A larger one means a term isn't traced, or a scaling is missing from the factors.

Write the tuned values back into the engine from `results.json`, or link the library and write your own source file directly from `mtune::Result` (Meltdown writes its `tuned_terms.h` this way, see `tuner/src`).

## Building

```
g++ -O3 -std=c++20 -fopenmp -Iinclude src/main.cpp -o mtune
```

or as part of the Meltdown meson build with `-Dtuning=true` (`tuner/mtune/mtune` and `tuner/mtune/mtune-selftest`).

## Options

```
--epochs N            passes over the training data (default 100)
--batch N             positions per step, 0 = full batch (default 16384)
--optimizer NAME      adam | adamw | nadam (default adam)
--weight-decay X      adamw weight decay (default 0)
--bias-correction     textbook adam bias correction (default off - larger first steps)
--lr X                learning rate in eval units (default 1.0)
--schedule NAME       step | cosine | constant (default step)
--drop-every N        step: epochs between lr drops (default 25)
--drop-rate X         step: lr multiplier per drop (default 0.3)
--warmup N            epochs of linear lr warmup (default 0)
--min-lr X            cosine: final lr relative to the initial (default 0.01)
--loss NAME           mse | bce (default mse)
--k X                 fixed K (default: fitted to the engine's static eval)
--lambda X            target = lambda * result + (1 - lambda) * score (default 1.0, needs scores)
--init NAME           zero | current (default zero)
--validation X        fraction kept for validation (default 0.1)
--patience N          stop after N epochs without validation improvement (default 0 = off)
--checkpoint N        epochs between checkpoints / results (default 10)
--positions N         max positions to load
--threads N           threads (default all)
--seed N              shuffle seed
--json FILE           write the results with statistics as json
--log FILE            write progress as json lines
--plain               plain output instead of the live dashboard
```

## What the numbers mean

* **K** maps the evaluation to a win probability, `sigmoid(K * eval / 400)`. mtune fits K to the engine's static evaluation (golden section search). A fitted K far from the K you tune with means the evaluation is on a different scale. Changing K rescales every tuned value, so search margins may need retuning.
* **Validation loss** is measured on positions that are never trained on. If it stops improving while the training loss keeps dropping, the terms overfit. The parameters with the best validation loss are returned.
* **Rounded** is the validation loss with every value rounded to an integer, as the engine uses them.
* **Engine eval** is the loss of the engine's current static evaluation on the validation set, the baseline to beat.
* **Standard error (± se)** is a Gauss-Newton estimate of how precisely the data determines a value. It ignores correlations between terms (eg. piece values vs. PSQT), so it underestimates the uncertainty of strongly correlated terms.
* **t = |value| / se**. Below 2 the value is mostly noise: the term is hardly used, or it overlaps with other terms. Such terms are candidates to merge, shrink or remove.
* **Coverage** is the number of training positions that use a term. Terms used in very few positions can't be tuned reliably.

## File format (.mtd)

Little endian. A header, followed by one record per position until the end of the file.

```
header:
  char[8]   "MTUNEDS1"
  u32       number of tables
  per table: u16 name length, name bytes, u32 size
  f64[2*P]  current values: mg[0..P) then eg[0..P)    (P = sum of all table sizes, max 65536)

position:
  f32       result        (1.0 / 0.5 / 0.0, white's pov)
  f32       score         (search score, white's pov, NaN if unknown)
  f32       mg factor
  f32       eg factor
  f32       offset        (white's pov)
  f32       static eval   (white's pov)
  u16       n
  n x { u16 parameter index, i16 weight }
```

## Library

`#include "mtune/mtune.h"` for everything. `mtune::Tuner` runs the training loop and reports to an `mtune::Observer` (`Dashboard`, `JsonlLogger` or your own). See `src/main.cpp` for the standalone binary and `tests/selftest.cpp` for a minimal example that tunes a synthetic evaluation.
