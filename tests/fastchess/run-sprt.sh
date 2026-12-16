#!/bin/bash

set -eo pipefail

# usage: ./run-sprt.sh [-d|--dashboard] [base-ref]
#
# Runs a fastchess match (SPRT by default) between meltdown-dev and meltdown-base
# based on config.json (falls back to config.json.example).
# If a base ref is provided, the working tree is built as dev and the ref as base.
# With --dashboard the match is shown in the live dashboard (meltdown-match) instead of the plain output.
#
# The fastchess binary is taken from $FASTCHESS or from PATH.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(git -C "$SCRIPT_DIR" rev-parse --show-toplevel)"
FASTCHESS="${FASTCHESS:-fastchess}"

if ! command -v "$FASTCHESS" > /dev/null; then
    echo "fastchess not found - install it or set FASTCHESS=/path/to/fastchess"
    echo "see: https://github.com/Disservin/fastchess"
    exit 1
fi

DASHBOARD=false
BASE_REF=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        -d|--dashboard) DASHBOARD=true ;;
        -*) echo "Unknown option: $1" && exit 1 ;;
        *) BASE_REF="$1" ;;
    esac
    shift
done

# the dashboard: installed (nix dev shell or pip install -e tests/fastchess/dashboard) or run from source with rich
if $DASHBOARD; then
    if command -v meltdown-match > /dev/null; then
        DASHBOARD_CMD=(meltdown-match)
    elif python3 -c "import rich" 2> /dev/null; then
        DASHBOARD_CMD=(env "PYTHONPATH=$SCRIPT_DIR/dashboard" python3 -m meltdown_match)
    else
        echo "meltdown-match not found - use the nix dev shell or: pip install -e tests/fastchess/dashboard"
        exit 1
    fi
fi

if [ "$BASE_REF" ]; then
    echo "Building engines..."

    # output is redirected as it's very noisy..
    # remove for debugging etc.
    "$SCRIPT_DIR/build-engines.sh" "$BASE_REF" > /dev/null
fi

# the engines are named after the branch / ref they were built from (see build-engines.sh)
# fastchess names can't have spaces etc. - "hans/foo bar" -> "hans/foo-bar"
engine_name() {
    local name=""
    if [ -f "$SCRIPT_DIR/$1.ref" ]; then
        name="$(sed -n 1p "$SCRIPT_DIR/$1.ref" | sed 's/[^A-Za-z0-9._\/+-]/-/g')"
    fi
    echo "${name:-$1}"
}

engine_info() {
    local commit=""
    if [ -f "$SCRIPT_DIR/$1.ref" ]; then
        commit="$(sed -n 2p "$SCRIPT_DIR/$1.ref") · "
    fi
    echo "${commit}bench $("$SCRIPT_DIR/$1" bench | tail -n1 | cut -d' ' -f1)"
}

DEV_NAME="$(engine_name meltdown-dev)"
BASE_NAME="$(engine_name meltdown-base)"
if [[ "$DEV_NAME" == "$BASE_NAME" ]]; then
    DEV_NAME="$DEV_NAME-dev"
    BASE_NAME="$BASE_NAME-base"
fi

CONFIG_FILE="$SCRIPT_DIR/config.json"
if [ ! -f "$CONFIG_FILE" ]; then
    CONFIG_FILE="$SCRIPT_DIR/config.json.example"
fi

cfg() {
    jq -r "$1" "$CONFIG_FILE"
}

# Output files
OUTPUT_DIR="$SCRIPT_DIR/outputs"
mkdir -p "$OUTPUT_DIR"
FILENAME_SUFFIX="$(date +"%d%m%Y-%H%M%S")"
RESULT_OUTPUT="$OUTPUT_DIR/results_$FILENAME_SUFFIX.txt"
PGN_OUTPUT="$OUTPUT_DIR/games_$FILENAME_SUFFIX.pgn"

# engine settings
DEV_OPTIONS=()
for option in $(cfg '.dev_engine.options[]'); do
    DEV_OPTIONS+=("option.$option")
done

BASE_OPTIONS=()
for option in $(cfg '.base_engine.options[]'); do
    BASE_OPTIONS+=("option.$option")
done

EACH_OPTIONS=()
for option in $(cfg '.each.options[]'); do
    EACH_OPTIONS+=("option.$option")
done

# tournament settings
ROUNDS=$(cfg '.tournament.rounds')
CONCURRENCY=$(cfg '.tournament.concurrency')
TIME_CONTROL=$(cfg '.tournament.time_control')

# opening book is relative to repository root - format is derived from the extension
OPENING_BOOK="$ROOT/$(cfg '.tournament.opening_book')"
OPENING_BOOK_PLIES=$(cfg '.tournament.opening_book_plies')
OPENING_FORMAT="${OPENING_BOOK##*.}"
OPENING_STRING=(-openings "file=$OPENING_BOOK" "format=$OPENING_FORMAT" order=random)
if [[ "$OPENING_FORMAT" == "pgn" ]]; then
    OPENING_STRING+=("plies=$OPENING_BOOK_PLIES")
fi

# sprt settings
SPRT_STRING=()
SPRT_ENABLED=$(cfg '.sprt.enabled')
if [[ "$SPRT_ENABLED" == "true" ]]; then
    SPRT_STRING=(-sprt
        "elo0=$(cfg '.sprt.elo0')"
        "elo1=$(cfg '.sprt.elo1')"
        "alpha=$(cfg '.sprt.alpha')"
        "beta=$(cfg '.sprt.beta')"
        "model=$(cfg '.sprt.model')")
fi

echo "Running $(basename "$CONFIG_FILE"): $DEV_NAME VS $BASE_NAME - SPRT enabled: $SPRT_ENABLED"
echo "Rounds: $ROUNDS, Opening book: $OPENING_BOOK, Time control: $TIME_CONTROL, Concurrency: $CONCURRENCY"
if ! $DASHBOARD; then
    echo "Follow using:"
    echo "tail -f $RESULT_OUTPUT"
    echo "meltdown-match $RESULT_OUTPUT (live dashboard)"
fi
echo "<ctrl-c> will stop tests early"

# output is written to the results file - in CI it's also printed so it can be followed in the log
# tee ignores interrupts (-i) so the final results are still written when fastchess is interrupted
# the dashboard leaves the first ctrl-c to fastchess as well and shows the final results when it exits
output() {
    if $DASHBOARD; then
        tee -i "$RESULT_OUTPUT" | "${DASHBOARD_CMD[@]}" --label "$RESULT_OUTPUT" -
    elif [[ -n "$CI" ]]; then
        tee -i "$RESULT_OUTPUT"
    else
        cat > "$RESULT_OUTPUT"
    fi
}

# details of the run for the dashboard - written before the fastchess output
info() {
    echo "Info Dev: $DEV_NAME · $(engine_info meltdown-dev)"
    echo "Info Base: $BASE_NAME · $(engine_info meltdown-base)"
    echo "Info Run: up to $((ROUNDS * 2)) games · concurrency $CONCURRENCY · book $(basename "$OPENING_BOOK")"
}

{ info; "$FASTCHESS" \
    -engine cmd="$SCRIPT_DIR/meltdown-dev" name="$DEV_NAME" "${DEV_OPTIONS[@]}" \
    -engine cmd="$SCRIPT_DIR/meltdown-base" name="$BASE_NAME" "${BASE_OPTIONS[@]}" \
    -each proto=uci tc="$TIME_CONTROL" "${EACH_OPTIONS[@]}" \
    -rounds "$ROUNDS" -games 2 -repeat -recover \
    -concurrency "$CONCURRENCY" \
    "${OPENING_STRING[@]}" \
    -resign movecount="$(cfg '.adjudication.resign_move_count')" score="$(cfg '.adjudication.resign_score')" \
    -draw movenumber="$(cfg '.adjudication.draw_move_number')" movecount="$(cfg '.adjudication.draw_move_count')" score="$(cfg '.adjudication.draw_score')" \
    "${SPRT_STRING[@]}" \
    -ratinginterval 10 \
    -pgnout file="$PGN_OUTPUT"; } \
    | output

echo "Match finished!"
echo "Results saved in $RESULT_OUTPUT"
echo "Games saved in $PGN_OUTPUT"
