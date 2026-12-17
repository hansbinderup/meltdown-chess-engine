#!/bin/bash

# tunes the search parameters with meltune spsa (in the nix dev shell)
#
#   spsa.sh [--new] [--params FILE] [meltune spsa options]
#
# without --params the pruning parameters are tuned (see PARAMS below). the state and the current values are kept
# in .spsa/ - ctrl-c pauses (the started steps are finished first) and running spsa.sh again continues with the
# same engine and parameters, even if the code changed meanwhile. --new starts over with a fresh build. later options
# override the defaults below, eg. spsa.sh --tc 8+0.08 --iterations 2000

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

if [[ "$1" == "--new" ]]; then
    rm -rf "$RUN_DIR"
    shift
fi

cd "$ROOT"
mkdir -p "$RUN_DIR"
if [ -f "$RUN_DIR/spsa-state.txt" ] && [ -x "$RUN_DIR/engine" ]; then
    # a paused tuning continues with the engine and parameters it started with
    echo "continuing the tuning in $RUN_DIR (spsa.sh --new starts over)"
else
    scripts/build.sh --release --spsa >/dev/null
    cp .build-spsa/meltdown-chess-engine "$RUN_DIR/engine"
    rm -f "$RUN_DIR/params.txt"
fi

ARGS=()
if [[ ! " $* " =~ " --params " ]]; then
    if [ ! -f "$RUN_DIR/params.txt" ]; then
        printf 'spsa\nquit\n' | "$RUN_DIR/engine" | grep -E "$PARAMS" > "$RUN_DIR/params.txt"
    fi
    ARGS+=(--params "$RUN_DIR/params.txt")
fi

cd "$RUN_DIR"
meltune spsa --engine ./engine "${ARGS[@]}" \
    --book "$BOOK" \
    --tc 5+0.05 \
    --option Hash=16 \
    --fastchess-args "-resign movecount=3 score=600 -draw movenumber=40 movecount=8 score=10" \
    "$@"
