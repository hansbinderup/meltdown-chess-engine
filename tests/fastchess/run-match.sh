#!/bin/bash

set -eo pipefail

# usage: ./run-match.sh [options] [<base> [dev]]
#
# Runs a fastchess match between two versions of the engine - an SPRT or a fixed number of games,
# depending on the config:
#
#   ./run-match.sh main                                  # SPRT: the working tree against main
#   ./run-match.sh -c release-ltc v1.9 main -d           # 1000 games at LTC: main against v1.9
#
# The versions are git refs (branches, tags or commits) or paths to engine binaries. dev defaults
# to the working tree (uncommitted changes included). Refs are built from temporary git worktrees,
# so the current checkout is never touched. Leave out both to reuse the previously built engines.
# Results are from dev's view.
#
# Other engines (eg. downloaded releases) are played with --base-engine / --dev-engine instead:
#
#   ./run-match.sh --base-engine ~/engines/stash         # the working tree against another engine
#   ./run-match.sh --base-engine stash v1.9              # meltdown v1.9 against another engine
#
# They're run where they are (files next to them, eg. networks, are found) and the remaining meltdown
# side is the one version given, the working tree if left out.
#
# options:
#   -c, --config <config>    a config from configs/ (sprt, release-stc, release-ltc) or a path to one (default: sprt)
#   -d, --dashboard          show the match in the live dashboard (meltdown-match)
#   -g, --games <n>          number of games (the maximum for an SPRT)
#   -t, --threads <n>        search threads per engine
#       --hash <mb>          hash size per engine
#       --tc <tc>            time control, eg. 8+0.08
#       --book <file>        opening book, .epd or .pgn
#       --concurrency <n>    games played at the same time - "auto" is the number of cores / threads
#       --base-engine <exe>  play another engine as base - a path or a command on PATH
#       --dev-engine <exe>   play another engine as dev - a path or a command on PATH
#
# The options override the config. The fastchess binary is taken from $FASTCHESS or from PATH.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(git -C "$SCRIPT_DIR" rev-parse --show-toplevel)"
FASTCHESS="${FASTCHESS:-fastchess}"

usage() {
    sed -n '5,38p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    exit 1
}

CONFIG="sprt"
DASHBOARD=false
GAMES=""
THREADS=""
HASH=""
TIME_CONTROL=""
BOOK=""
CONCURRENCY=""
BASE_ENGINE=""
DEV_ENGINE=""
VERSIONS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        -c|--config) CONFIG="$2"; shift ;;
        -d|--dashboard) DASHBOARD=true ;;
        -g|--games) GAMES="$2"; shift ;;
        -t|--threads) THREADS="$2"; shift ;;
        --hash) HASH="$2"; shift ;;
        --tc) TIME_CONTROL="$2"; shift ;;
        --book) BOOK="$(realpath "$2")"; shift ;;
        --concurrency) CONCURRENCY="$2"; shift ;;
        --base-engine) BASE_ENGINE="$2"; shift ;;
        --dev-engine) DEV_ENGINE="$2"; shift ;;
        -h|--help) usage ;;
        -*) echo "Unknown option: $1" && usage ;;
        *) VERSIONS+=("$1") ;;
    esac
    shift
done

# other engines: an executable path or a command on PATH, resolved to an absolute path
resolve_engine() {
    local exe="$1"
    if [[ "$exe" != */* ]] && command -v "$exe" > /dev/null; then
        exe="$(command -v "$exe")"
    fi
    if [[ ! -f "$exe" || ! -x "$exe" ]]; then
        echo "Engine not found or not executable: $1" >&2
        exit 1
    fi
    realpath "$exe"
}
[ -z "$BASE_ENGINE" ] || BASE_ENGINE="$(resolve_engine "$BASE_ENGINE")"
[ -z "$DEV_ENGINE" ] || DEV_ENGINE="$(resolve_engine "$DEV_ENGINE")"

# the versions left to build: <base> [dev], [dev] with another base engine, [base] with another dev engine
MAX_VERSIONS=2
[ -z "$BASE_ENGINE" ] || MAX_VERSIONS=$((MAX_VERSIONS - 1))
[ -z "$DEV_ENGINE" ] || MAX_VERSIONS=$((MAX_VERSIONS - 1))
if [[ ${#VERSIONS[@]} -gt $MAX_VERSIONS ]]; then
    usage
fi

if [ -f "$CONFIG" ]; then
    CONFIG_FILE="$(realpath "$CONFIG")"
elif [ -f "$SCRIPT_DIR/configs/$CONFIG.json" ]; then
    CONFIG_FILE="$SCRIPT_DIR/configs/$CONFIG.json"
else
    echo "Config not found: $CONFIG - available: $(cd "$SCRIPT_DIR/configs" && ls ./*.json | sed 's|^\./||; s|\.json$||' | xargs)"
    exit 1
fi
CONFIG_NAME="$(basename "$CONFIG_FILE" .json)"

cfg() {
    jq -r "$1" "$CONFIG_FILE"
}

if ! command -v "$FASTCHESS" > /dev/null; then
    echo "fastchess not found - install it or set FASTCHESS=/path/to/fastchess"
    echo "see: https://github.com/Disservin/fastchess"
    exit 1
fi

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

# engine options - "Hash=16" -> option.Hash=16 - the command line overrides the config
declare -A EACH
EACH_ORDER=()
while read -r option; do
    [ -n "$option" ] || continue
    [[ -v "EACH[${option%%=*}]" ]] || EACH_ORDER+=("${option%%=*}")
    EACH[${option%%=*}]="${option#*=}"
done < <(cfg '.each.options[]')
for override in "Hash=$HASH" "Threads=$THREADS"; do
    if [ -n "${override#*=}" ]; then
        [[ -v "EACH[${override%%=*}]" ]] || EACH_ORDER+=("${override%%=*}")
        EACH[${override%%=*}]="${override#*=}"
    fi
done
EACH_OPTIONS=()
for name in "${EACH_ORDER[@]}"; do
    EACH_OPTIONS+=("option.$name=${EACH[$name]}")
done

DEV_OPTIONS=()
for option in $(cfg '.dev_engine.options[]'); do
    DEV_OPTIONS+=("option.$option")
done

BASE_OPTIONS=()
for option in $(cfg '.base_engine.options[]'); do
    BASE_OPTIONS+=("option.$option")
done

# tournament settings
GAMES="${GAMES:-$(cfg '.tournament.games')}"
if [[ ! "$GAMES" =~ ^[0-9]+$ ]] || (( GAMES < 2 || GAMES % 2 )); then
    echo "The number of games must be even - each opening is played from both sides"
    exit 1
fi
TIME_CONTROL="${TIME_CONTROL:-$(cfg '.tournament.time_control')}"

# each game runs two engines, but only one of them searches at a time (no pondering)
CONCURRENCY="${CONCURRENCY:-$(cfg '.tournament.concurrency')}"
if [[ "$CONCURRENCY" == "auto" ]]; then
    CONCURRENCY=$(( $(nproc) / ${EACH[Threads]:-1} ))
    (( CONCURRENCY >= 1 )) || CONCURRENCY=1
fi

# opening book is relative to repository root - format is derived from the extension
# a book from the config is downloaded if it's missing and the config has a url for it
if [ -z "$BOOK" ]; then
    BOOK="$ROOT/$(cfg '.tournament.opening_book')"
    BOOK_URL="$(cfg '.tournament.opening_book_url // empty')"
    if [[ ! -f "$BOOK" && -n "$BOOK_URL" ]]; then
        echo "Downloading the opening book $(basename "$BOOK")..."
        DOWNLOAD_DIR="$(mktemp -d)"
        curl -fsSL -o "$DOWNLOAD_DIR/$(basename "$BOOK_URL")" "$BOOK_URL"
        if [[ "$BOOK_URL" == *.zip ]]; then
            python3 -m zipfile -e "$DOWNLOAD_DIR/$(basename "$BOOK_URL")" "$DOWNLOAD_DIR"
        fi
        mv "$DOWNLOAD_DIR/$(basename "$BOOK")" "$BOOK"
        rm -rf "$DOWNLOAD_DIR"
    fi
fi
if [ ! -f "$BOOK" ]; then
    echo "Opening book not found: $BOOK"
    exit 1
fi
BOOK_FORMAT="${BOOK##*.}"
OPENING_STRING=(-openings "file=$BOOK" "format=$BOOK_FORMAT" order=random)
if [[ "$BOOK_FORMAT" == "pgn" ]]; then
    OPENING_STRING+=("plies=$(cfg '.tournament.opening_book_plies // 16')")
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

# the meltdown engines to build - with another engine on one side, the other side is the one version
# given (the working tree if left out). Without other engines, leaving out both reuses the last build
BUILD_ARGS=()
if [[ -n "$BASE_ENGINE" && -n "$DEV_ENGINE" ]]; then
    :
elif [ -n "$BASE_ENGINE" ]; then
    BUILD_ARGS=(--skip-base "${VERSIONS[0]}")
elif [ -n "$DEV_ENGINE" ]; then
    BUILD_ARGS=(--skip-dev "${VERSIONS[0]}")
elif [[ ${#VERSIONS[@]} -gt 0 ]]; then
    BUILD_ARGS=("${VERSIONS[@]}")
fi

if [[ ${#BUILD_ARGS[@]} -gt 0 ]]; then
    echo "Building engines..."

    # output is redirected as it's very noisy - see the log on failure
    BUILD_LOG="$SCRIPT_DIR/build.log"
    if ! "$SCRIPT_DIR/build-engines.sh" "${BUILD_ARGS[@]}" > "$BUILD_LOG" 2>&1; then
        echo "Building the engines failed - see $BUILD_LOG"
        exit 1
    fi
fi

# the command of each side: another engine or a built meltdown
BASE_CMD="${BASE_ENGINE:-$SCRIPT_DIR/meltdown-base}"
DEV_CMD="${DEV_ENGINE:-$SCRIPT_DIR/meltdown-dev}"
for engine in "$DEV_CMD" "$BASE_CMD"; do
    if [ ! -x "$engine" ]; then
        echo "$(basename "$engine") not found - pass the versions to build"
        exit 1
    fi
done

# meltdown engines are named after the branch / ref they were built from (see build-engines.sh),
# other engines after their file. fastchess names can't have spaces etc. - "hans/foo bar" -> "hans/foo-bar"
engine_name() {
    local name=""
    if [[ "$1" != "$SCRIPT_DIR"/meltdown-* ]]; then
        name="$(basename "$1")"
    elif [ -f "$1.ref" ]; then
        name="$(sed -n 1p "$1.ref")"
    fi
    name="${name:-$(basename "$1")}"
    echo "$name" | sed 's/[^A-Za-z0-9._\/+-]/-/g'
}

# other engines don't get a bench - it's meltdown specific (others may wait for uci input instead)
engine_info() {
    if [[ "$1" != "$SCRIPT_DIR"/meltdown-* ]]; then
        echo "$1"
        return
    fi
    local commit=""
    if [ -f "$1.ref" ]; then
        commit="$(sed -n 2p "$1.ref") · "
    fi
    echo "${commit}bench $("$1" bench | tail -n1 | cut -d' ' -f1)"
}

DEV_NAME="$(engine_name "$DEV_CMD")"
BASE_NAME="$(engine_name "$BASE_CMD")"
if [[ "$DEV_NAME" == "$BASE_NAME" ]]; then
    DEV_NAME="$DEV_NAME-dev"
    BASE_NAME="$BASE_NAME-base"
fi

# Output files
OUTPUT_DIR="$SCRIPT_DIR/outputs"
mkdir -p "$OUTPUT_DIR"
FILENAME_SUFFIX="${CONFIG_NAME}_$(date +"%d%m%Y-%H%M%S")"
RESULT_OUTPUT="$OUTPUT_DIR/results_$FILENAME_SUFFIX.txt"
PGN_OUTPUT="$OUTPUT_DIR/games_$FILENAME_SUFFIX.pgn"

echo "Running $CONFIG_NAME: $DEV_NAME VS $BASE_NAME - SPRT enabled: $SPRT_ENABLED"
echo "Games: $GAMES, Time control: $TIME_CONTROL, Options: ${EACH_OPTIONS[*]}, Opening book: $BOOK, Concurrency: $CONCURRENCY"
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
    echo "Info Dev: $DEV_NAME · $(engine_info "$DEV_CMD")"
    echo "Info Base: $BASE_NAME · $(engine_info "$BASE_CMD")"
    local games="$GAMES games"
    [[ "$SPRT_ENABLED" == "true" ]] && games="up to $games"
    echo "Info Run: $CONFIG_NAME · $games · concurrency $CONCURRENCY · book $(basename "$BOOK")"
}

{ info; "$FASTCHESS" \
    -engine cmd="$DEV_CMD" dir="$(dirname "$DEV_CMD")" name="$DEV_NAME" "${DEV_OPTIONS[@]}" \
    -engine cmd="$BASE_CMD" dir="$(dirname "$BASE_CMD")" name="$BASE_NAME" "${BASE_OPTIONS[@]}" \
    -each proto=uci tc="$TIME_CONTROL" "${EACH_OPTIONS[@]}" \
    -rounds "$((GAMES / 2))" -games 2 -repeat -recover \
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
