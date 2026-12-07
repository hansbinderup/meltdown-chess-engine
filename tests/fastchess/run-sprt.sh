#!/bin/bash

set -eo pipefail

# usage: ./run-sprt.sh [base-ref]
#
# Runs a fastchess match (SPRT by default) between meltdown-dev and meltdown-base
# based on config.json (falls back to config.json.example).
# If a base ref is provided, the working tree is built as dev and the ref as base.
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

if [ "$1" ]; then
    echo "Building engines..."

    # output is redirected as it's very noisy..
    # remove for debugging etc.
    "$SCRIPT_DIR/build-engines.sh" "$1" > /dev/null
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

echo "Running $(basename "$CONFIG_FILE"): meltdown-dev VS meltdown-base - SPRT enabled: $SPRT_ENABLED"
echo "Rounds: $ROUNDS, Opening book: $OPENING_BOOK, Time control: $TIME_CONTROL, Concurrency: $CONCURRENCY"
echo "Follow using:"
echo "tail -f $RESULT_OUTPUT"
echo "<ctrl-c> will stop tests early"

# output is written to the results file - in CI it's also printed so it can be followed in the log
# tee ignores interrupts (-i) so the final results are still written when fastchess is interrupted
output() {
    if [[ -n "$CI" ]]; then
        tee -i "$RESULT_OUTPUT"
    else
        cat > "$RESULT_OUTPUT"
    fi
}

"$FASTCHESS" \
    -engine cmd="$SCRIPT_DIR/meltdown-dev" name=meltdown-dev "${DEV_OPTIONS[@]}" \
    -engine cmd="$SCRIPT_DIR/meltdown-base" name=meltdown-base "${BASE_OPTIONS[@]}" \
    -each proto=uci tc="$TIME_CONTROL" "${EACH_OPTIONS[@]}" \
    -rounds "$ROUNDS" -games 2 -repeat -recover \
    -concurrency "$CONCURRENCY" \
    "${OPENING_STRING[@]}" \
    -resign movecount="$(cfg '.adjudication.resign_move_count')" score="$(cfg '.adjudication.resign_score')" \
    -draw movenumber="$(cfg '.adjudication.draw_move_number')" movecount="$(cfg '.adjudication.draw_move_count')" score="$(cfg '.adjudication.draw_score')" \
    "${SPRT_STRING[@]}" \
    -ratinginterval 10 \
    -pgnout file="$PGN_OUTPUT" \
    | output

echo "Match finished!"
echo "Results saved in $RESULT_OUTPUT"
echo "Games saved in $PGN_OUTPUT"
