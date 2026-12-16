#!/bin/bash

# tunes the search parameters with meltune spsa (in the nix dev shell)
#
#   spsa.sh [--params FILE] [meltune spsa options]
#
# without --params the pruning parameters are tuned (see PARAMS below). the state and the current values are kept
# in .spsa/ - an interrupted run continues where it stopped, delete .spsa/ to start over. later options override
# the defaults below, eg. spsa.sh --tc 8+0.08 --iterations 2000

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$(dirname "$SCRIPT_DIR")")"
RUN_DIR="$ROOT/.spsa"
BOOK="$ROOT/tuner/training-data/UHO_Lichess_4852_v1.epd"

# the parameters tuned by default: search pruning, extensions and aspiration windows
PARAMS='^(rfp|nmp|razor|lmp|fp|seeQuiet|seeNoisy|seMargin|aspiration)[A-Za-z]*, int'

if ! command -v meltune >/dev/null; then
    echo "meltune not found - run this from the nix dev shell (nix develop)"
    exit 1
fi

if [ ! -f "$BOOK" ]; then
    echo "missing the opening book - run tuner/scripts/download-spsa-book.sh"
    exit 1
fi

cd "$ROOT"
scripts/build.sh --release --spsa >/dev/null
mkdir -p "$RUN_DIR"
cp .build-spsa/meltdown-chess-engine "$RUN_DIR/engine"

ARGS=()
if [[ ! " $* " =~ " --params " ]]; then
    printf 'spsa\nquit\n' | "$RUN_DIR/engine" | grep -E "$PARAMS" > "$RUN_DIR/params.txt"
    ARGS+=(--params "$RUN_DIR/params.txt")
fi

cd "$RUN_DIR"
meltune spsa --engine ./engine "${ARGS[@]}" \
    --book "$BOOK" \
    --tc 5+0.05 \
    --option Hash=16 \
    --fastchess-args "-resign movecount=3 score=600 -draw movenumber=40 movecount=8 score=10" \
    "$@"
