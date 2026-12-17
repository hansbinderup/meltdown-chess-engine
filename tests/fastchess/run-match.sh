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
# options:
#   -c, --config <config>    a config from configs/ (sprt, release-stc, release-ltc) or a path to one (default: sprt)
#   -d, --dashboard          show the match in the live dashboard (meltdown-match)
#   -r, --resume [results]   continue a paused match - the newest one, or the one of the given results file
#   -g, --games <n>          number of games (the maximum for an SPRT)
#   -t, --threads <n>        search threads per engine
#       --hash <mb>          hash size per engine
#       --tc <tc>            time control, eg. 8+0.08
#       --book <file>        opening book, .epd or .pgn
#       --concurrency <n>    games played at the same time - "auto" is the number of cores / threads
#
# The options override the config. The fastchess binary is taken from $FASTCHESS or from PATH.
#
# ctrl-c pauses the match: the running game pairs are finished, then fastchess stops and saves the match,
# so it can be continued later with --resume (the same engines, settings and openings). A second ctrl-c
# stops at once - the running games are dropped, the match can still be resumed. Pausing needs the
# patched fastchess of the nix dev shell (patches/fastchess-pause.patch) - other builds stop at once.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(git -C "$SCRIPT_DIR" rev-parse --show-toplevel)"
FASTCHESS="${FASTCHESS:-fastchess}"

usage() {
    sed -n '5,35p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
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
RESUME=false
RESUME_RESULTS=""
VERSIONS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        -c|--config) CONFIG="$2"; shift ;;
        -d|--dashboard) DASHBOARD=true ;;
        -r|--resume)
            RESUME=true
            if [[ -n "$2" && "$2" != -* ]]; then
                RESUME_RESULTS="$(realpath "$2")"
                shift
            fi
            ;;
        -g|--games) GAMES="$2"; shift ;;
        -t|--threads) THREADS="$2"; shift ;;
        --hash) HASH="$2"; shift ;;
        --tc) TIME_CONTROL="$2"; shift ;;
        --book) BOOK="$(realpath "$2")"; shift ;;
        --concurrency) CONCURRENCY="$2"; shift ;;
        -h|--help) usage ;;
        -*) echo "Unknown option: $1" && usage ;;
        *) VERSIONS+=("$1") ;;
    esac
    shift
done

if [[ ${#VERSIONS[@]} -gt 2 ]]; then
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

OUTPUT_DIR="$SCRIPT_DIR/outputs"

# the patched fastchess (nix dev shell) pauses on SIGUSR1 - others would be killed by it
PAUSE_SUPPORTED=false
if grep -qa "finishing the running game pairs" "$(command -v "$FASTCHESS")" 2> /dev/null; then
    PAUSE_SUPPORTED=true
fi

# output is written (appended for a resumed match) to the results file - in CI it's also printed so it can be
# followed in the log. tee ignores interrupts (-i) so the last results are still written when fastchess stops
# $1: results file, $2: the results so far for the dashboard (resumed match)
output() {
    if $DASHBOARD; then
        local history=()
        [ -n "$2" ] && history=(--history "$2")
        tee -i -a "$1" | "${DASHBOARD_CMD[@]}" --label "$1" "${history[@]}" -
    elif [[ -n "$CI" ]]; then
        tee -i -a "$1"
    else
        tee -i -a "$1" > /dev/null
    fi
}

# the match ended without being paused or stopped
match_completed() {
    tail -n 20 "$1" | grep -q -E "SPRT .* completed|Tournament finished"
}

# runs fastchess - $1: results file, $2: results so far (resumed match), the rest: fastchess arguments
# fastchess (and the engines) run in a session of their own, so ctrl-c in the terminal doesn't reach them - it's
# forwarded instead: the first pauses the match (the running game pairs are finished), the second stops it.
# a function named 'prelude' is called first, its output goes to the results file before fastchess'
run_fastchess() {
    local results="$1" history="$2"
    shift 2

    local pid_file
    pid_file="$(mktemp)"
    local session=()
    command -v setsid > /dev/null && session=(setsid)

    ( prelude; echo "$BASHPID" > "$pid_file"; exec "${session[@]}" "$FASTCHESS" "$@" ) | output "$results" "$history" &
    local pipeline=$!

    local interrupts=0
    forward() {
        local fastchess_pid
        fastchess_pid="$(cat "$pid_file")"
        [ -n "$fastchess_pid" ] || return 0
        if [[ "$1" == "INT" ]]; then
            interrupts=$((interrupts + 1))
            if (( interrupts == 1 )) && $PAUSE_SUPPORTED; then
                $DASHBOARD || echo "Pausing - finishing the running game pairs (ctrl-c again to stop now)..."
                kill -USR1 "$fastchess_pid" 2> /dev/null || true
                return 0
            fi
            $DASHBOARD || echo "Stopping..."
        fi
        kill -"$1" "$fastchess_pid" 2> /dev/null || true
    }
    trap 'forward INT' INT
    trap 'forward TERM' TERM

    # wait returns early when a signal is trapped - wait again until the pipeline is done
    while kill -0 "$pipeline" 2> /dev/null; do
        wait "$pipeline" || true
    done
    trap - INT TERM
    rm -f "$pid_file"
}

# after a match: clean up a completed one, or tell how to continue a paused one
# $1: results file, $2: state file, $3: engines directory
finish_match() {
    if match_completed "$1"; then
        rm -rf "$3" "$2"
        echo "Match finished!"
    elif tail -n 20 "$1" | grep -q "Tournament was paused"; then
        echo "Match paused - continue with: $0 --resume $1"
    else
        echo "Match stopped (the running games were dropped) - continue with: $0 --resume $1"
    fi
    echo "Results saved in $1"
}

if $RESUME; then
    if [ -z "$RESUME_RESULTS" ]; then
        # the newest match that can be continued
        for results in $(ls -t "$OUTPUT_DIR"/results_*.txt 2> /dev/null); do
            name="$(basename "$results" .txt)"
            if [ -f "$OUTPUT_DIR/state_${name#results_}.json" ] && ! match_completed "$results"; then
                RESUME_RESULTS="$results"
                break
            fi
        done
        if [ -z "$RESUME_RESULTS" ]; then
            echo "No paused match found in $OUTPUT_DIR"
            exit 1
        fi
    fi

    NAME="$(basename "$RESUME_RESULTS" .txt)"
    NAME="${NAME#results_}"
    STATE="$(dirname "$RESUME_RESULTS")/state_$NAME.json"
    ENGINES="$(dirname "$RESUME_RESULTS")/engines_$NAME"
    if [ ! -f "$STATE" ] || [ ! -d "$ENGINES" ]; then
        echo "Can't resume $RESUME_RESULTS: the saved match ($STATE) or its engines ($ENGINES) are missing"
        exit 1
    fi
    if match_completed "$RESUME_RESULTS"; then
        echo "The match in $RESUME_RESULTS is already finished"
        exit 1
    fi

    echo "Resuming $NAME: $(jq -r '.stats | to_entries[0] | "\(.key) - \(.value.wins + .value.losses + .value.draws) games played"' "$STATE")"
    if ! $DASHBOARD; then
        echo "Follow using:"
        echo "meltdown-match $RESUME_RESULTS (live dashboard)"
    fi
    if $PAUSE_SUPPORTED; then
        echo "<ctrl-c> pauses the match, twice stops it at once"
    else
        echo "<ctrl-c> will stop tests early"
    fi

    # the dashboard reads the results so far from a copy - the file grows while it's read
    HISTORY=""
    if $DASHBOARD; then
        HISTORY="$(mktemp)"
        cp "$RESUME_RESULTS" "$HISTORY"
    fi

    prelude() { :; }
    run_fastchess "$RESUME_RESULTS" "$HISTORY" -config file="$STATE" outname="$STATE"
    [ -n "$HISTORY" ] && rm -f "$HISTORY"
    finish_match "$RESUME_RESULTS" "$STATE" "$ENGINES"
    exit 0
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

if [[ ${#VERSIONS[@]} -gt 0 ]]; then
    echo "Building engines..."

    # output is redirected as it's very noisy - see the log on failure
    BUILD_LOG="$SCRIPT_DIR/build.log"
    if ! "$SCRIPT_DIR/build-engines.sh" "${VERSIONS[@]}" > "$BUILD_LOG" 2>&1; then
        echo "Building the engines failed - see $BUILD_LOG"
        exit 1
    fi
fi
for engine in meltdown-dev meltdown-base; do
    if [ ! -x "$SCRIPT_DIR/$engine" ]; then
        echo "$engine not found - pass the versions to build"
        exit 1
    fi
done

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

# Output files
mkdir -p "$OUTPUT_DIR"
FILENAME_SUFFIX="${CONFIG_NAME}_$(date +"%d%m%Y-%H%M%S")"
RESULT_OUTPUT="$OUTPUT_DIR/results_$FILENAME_SUFFIX.txt"
PGN_OUTPUT="$OUTPUT_DIR/games_$FILENAME_SUFFIX.pgn"
# the saved match (fastchess -config) and the engines it plays with - kept until the match is finished, so a paused
# match is continued with the same engines, even if they're rebuilt for another match meanwhile
STATE="$OUTPUT_DIR/state_$FILENAME_SUFFIX.json"
ENGINES="$OUTPUT_DIR/engines_$FILENAME_SUFFIX"
mkdir -p "$ENGINES"
cp "$SCRIPT_DIR/meltdown-dev" "$SCRIPT_DIR/meltdown-base" "$ENGINES/"

echo "Running $CONFIG_NAME: $DEV_NAME VS $BASE_NAME - SPRT enabled: $SPRT_ENABLED"
echo "Games: $GAMES, Time control: $TIME_CONTROL, Options: ${EACH_OPTIONS[*]}, Opening book: $BOOK, Concurrency: $CONCURRENCY"
if ! $DASHBOARD; then
    echo "Follow using:"
    echo "tail -f $RESULT_OUTPUT"
    echo "meltdown-match $RESULT_OUTPUT (live dashboard)"
fi
if $PAUSE_SUPPORTED; then
    echo "<ctrl-c> pauses the match (continue it with --resume), twice stops it at once"
else
    echo "<ctrl-c> will stop tests early"
fi

# details of the run for the dashboard - written before the fastchess output
prelude() {
    echo "Info Dev: $DEV_NAME · $(engine_info meltdown-dev)"
    echo "Info Base: $BASE_NAME · $(engine_info meltdown-base)"
    local games="$GAMES games"
    [[ "$SPRT_ENABLED" == "true" ]] && games="up to $games"
    echo "Info Run: $CONFIG_NAME · $games · concurrency $CONCURRENCY · book $(basename "$BOOK")"
}

run_fastchess "$RESULT_OUTPUT" "" \
    -engine cmd="$ENGINES/meltdown-dev" name="$DEV_NAME" "${DEV_OPTIONS[@]}" \
    -engine cmd="$ENGINES/meltdown-base" name="$BASE_NAME" "${BASE_OPTIONS[@]}" \
    -each proto=uci tc="$TIME_CONTROL" "${EACH_OPTIONS[@]}" \
    -rounds "$((GAMES / 2))" -games 2 -repeat -recover \
    -concurrency "$CONCURRENCY" \
    "${OPENING_STRING[@]}" \
    -resign movecount="$(cfg '.adjudication.resign_move_count')" score="$(cfg '.adjudication.resign_score')" \
    -draw movenumber="$(cfg '.adjudication.draw_move_number')" movecount="$(cfg '.adjudication.draw_move_count')" score="$(cfg '.adjudication.draw_score')" \
    "${SPRT_STRING[@]}" \
    -ratinginterval 10 \
    -pgnout file="$PGN_OUTPUT" \
    -config outname="$STATE"

finish_match "$RESULT_OUTPUT" "$STATE" "$ENGINES"
echo "Games saved in $PGN_OUTPUT"
