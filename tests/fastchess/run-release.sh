#!/bin/bash

set -eo pipefail

# usage: ./run-release.sh [options] <new> <old> <time-control>
#
# Plays a fixed number of games (no SPRT) between two versions of the engine to measure the Elo
# difference, eg. before a release:
#
#   ./run-release.sh --dashboard main v1.9 40+0.4
#
# <new> and <old> are git refs (branches, tags or commits) or paths to engine binaries. Refs are built
# from temporary git worktrees, so the current checkout is never touched. Results are from <new>'s view.
#
# options:
#   -d, --dashboard          show the match in the live dashboard (meltdown-match)
#   -g, --games <n>          number of games (default: 1000)
#   -c, --concurrency <n>    games played at the same time (default: number of cores / threads)
#   -t, --threads <n>        search threads per engine (default: 1)
#       --hash <mb>          hash size for both engines (default: 128)
#       --book <file>        opening book, .epd or .pgn (default: tests/books/Pohl.epd, downloaded if missing)
#
# Adjudication is taken from config.json (falls back to config.json.example).
# The fastchess binary is taken from $FASTCHESS or from PATH.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(git -C "$SCRIPT_DIR" rev-parse --show-toplevel)"
FASTCHESS="${FASTCHESS:-fastchess}"

POHL_BOOK="$ROOT/tests/books/Pohl.epd"
POHL_URL="https://raw.githubusercontent.com/AndyGrant/openbench-books/master/Pohl.epd.zip"

usage() {
    sed -n '5,24p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    exit 1
}

DASHBOARD=false
GAMES=1000
CONCURRENCY=""
THREADS=1
HASH=128
BOOK="$POHL_BOOK"
POSITIONAL=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        -d|--dashboard) DASHBOARD=true ;;
        -g|--games) GAMES="$2"; shift ;;
        -c|--concurrency) CONCURRENCY="$2"; shift ;;
        -t|--threads) THREADS="$2"; shift ;;
        --hash) HASH="$2"; shift ;;
        --book) BOOK="$(realpath "$2")"; shift ;;
        -h|--help) usage ;;
        -*) echo "Unknown option: $1" && usage ;;
        *) POSITIONAL+=("$1") ;;
    esac
    shift
done

if [[ ${#POSITIONAL[@]} -ne 3 ]]; then
    usage
fi
NEW="${POSITIONAL[0]}"
OLD="${POSITIONAL[1]}"
TIME_CONTROL="${POSITIONAL[2]}"

if [[ ! "$GAMES" =~ ^[0-9]+$ ]] || (( GAMES < 2 || GAMES % 2 )); then
    echo "--games must be an even number - each opening is played from both sides"
    exit 1
fi

if [[ ! "$THREADS" =~ ^[0-9]+$ ]] || (( THREADS < 1 )); then
    echo "--threads must be a positive number"
    exit 1
fi

# each game runs two engines, but only one of them searches at a time (no pondering)
if [ -z "$CONCURRENCY" ]; then
    CONCURRENCY=$(( $(nproc) / THREADS ))
    (( CONCURRENCY >= 1 )) || CONCURRENCY=1
fi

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

# the Pohl book is the one OpenBench uses: balanced openings by Stefan Pohl
if [[ "$BOOK" == "$POHL_BOOK" && ! -f "$BOOK" ]]; then
    echo "Downloading the Pohl opening book..."
    DOWNLOAD_DIR="$(mktemp -d)"
    curl -fsSL -o "$DOWNLOAD_DIR/Pohl.epd.zip" "$POHL_URL"
    python3 -m zipfile -e "$DOWNLOAD_DIR/Pohl.epd.zip" "$DOWNLOAD_DIR"
    mv "$DOWNLOAD_DIR/Pohl.epd" "$BOOK"
    rm -rf "$DOWNLOAD_DIR"
fi
if [ ! -f "$BOOK" ]; then
    echo "Opening book not found: $BOOK"
    exit 1
fi

ENGINE_DIR="$SCRIPT_DIR/release"
mkdir -p "$ENGINE_DIR"
NATIVE_TARGET=$("$ROOT/scripts/get-native-target.sh")

# a name fastchess can use (no spaces etc.): "hans/foo bar" -> "hans/foo-bar"
engine_name() {
    echo "$1" | sed 's/[^A-Za-z0-9._\/+-]/-/g'
}

# builds the git ref $1 to the binary $2
build_ref() {
    local ref="$1"
    local output="$2"
    local worktree="$SCRIPT_DIR/.release-worktree"
    local build_dir="$worktree/.build-fastchess"

    git -C "$ROOT" worktree remove --force "$worktree" 2> /dev/null || true
    git -C "$ROOT" worktree add --quiet --detach "$worktree" "$ref"

    # output is redirected as it's very noisy - see the log on failure
    local log="$ENGINE_DIR/build.log"
    if ! { meson setup "$build_dir" "$worktree" --wipe --cross-file "$ROOT/targets/$NATIVE_TARGET" --buildtype=release \
            && meson compile -C "$build_dir"; } > "$log" 2>&1; then
        echo "Building $ref failed - see $log"
        git -C "$ROOT" worktree remove --force "$worktree"
        exit 1
    fi

    cp "$build_dir/meltdown-chess-engine" "$output"
    git -C "$ROOT" worktree remove --force "$worktree"
}

# resolves a version (binary or git ref) to a binary - sets ENGINE_CMD, ENGINE_NAME and ENGINE_INFO
resolve_engine() {
    local version="$1"
    if [[ -f "$version" && -x "$version" ]]; then
        ENGINE_CMD="$(realpath "$version")"
        ENGINE_NAME="$(engine_name "$(basename "$version")")"
        ENGINE_INFO="${ENGINE_CMD#"$ROOT"/}"
        echo "Using binary $ENGINE_CMD"
    elif git -C "$ROOT" rev-parse --verify --quiet "$version^{commit}" > /dev/null; then
        local commit
        commit="$(git -C "$ROOT" rev-parse --short "$version^{commit}")"
        ENGINE_NAME="$(engine_name "$version")"
        ENGINE_CMD="$ENGINE_DIR/meltdown-${ENGINE_NAME//\//-}"
        ENGINE_INFO="$commit"
        echo "Building $version ($commit)..."
        build_ref "$version" "$ENGINE_CMD"
    else
        echo "Not a binary or a git ref: $version"
        exit 1
    fi
    local bench
    bench="$("$ENGINE_CMD" bench | tail -n1)"
    ENGINE_INFO+=" · bench $(echo "$bench" | cut -d' ' -f1)"
    echo "$bench"
}

resolve_engine "$NEW"
NEW_CMD="$ENGINE_CMD"
NEW_NAME="$ENGINE_NAME"
NEW_INFO="$ENGINE_INFO"

resolve_engine "$OLD"
OLD_CMD="$ENGINE_CMD"
OLD_NAME="$ENGINE_NAME"
OLD_INFO="$ENGINE_INFO"

# fastchess needs different names - eg. the same ref under two names
if [[ "$NEW_NAME" == "$OLD_NAME" ]]; then
    NEW_NAME="$NEW_NAME-new"
    OLD_NAME="$OLD_NAME-old"
fi

CONFIG_FILE="$SCRIPT_DIR/config.json"
if [ ! -f "$CONFIG_FILE" ]; then
    CONFIG_FILE="$SCRIPT_DIR/config.json.example"
fi

cfg() {
    jq -r "$1" "$CONFIG_FILE"
}

# opening book - format is derived from the extension
BOOK_FORMAT="${BOOK##*.}"
OPENING_STRING=(-openings "file=$BOOK" "format=$BOOK_FORMAT" order=random)
if [[ "$BOOK_FORMAT" == "pgn" ]]; then
    OPENING_STRING+=("plies=$(cfg '.tournament.opening_book_plies')")
fi

# Output files
OUTPUT_DIR="$SCRIPT_DIR/outputs"
mkdir -p "$OUTPUT_DIR"
FILENAME_SUFFIX="$(date +"%d%m%Y-%H%M%S")"
RESULT_OUTPUT="$OUTPUT_DIR/results_release_$FILENAME_SUFFIX.txt"
PGN_OUTPUT="$OUTPUT_DIR/games_release_$FILENAME_SUFFIX.pgn"

echo "Running release test: $NEW_NAME VS $OLD_NAME"
echo "Games: $GAMES, Time control: $TIME_CONTROL, Hash: $HASH MB, Threads: $THREADS, Opening book: $BOOK, Concurrency: $CONCURRENCY"
if ! $DASHBOARD; then
    echo "Follow using:"
    echo "tail -f $RESULT_OUTPUT"
    echo "meltdown-match $RESULT_OUTPUT (live dashboard)"
fi
echo "<ctrl-c> will stop tests early"

# see run-sprt.sh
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
    echo "Info New: $NEW_NAME · $NEW_INFO"
    echo "Info Old: $OLD_NAME · $OLD_INFO"
    echo "Info Run: $GAMES games · concurrency $CONCURRENCY · book $(basename "$BOOK")"
}

{ info; "$FASTCHESS" \
    -engine cmd="$NEW_CMD" name="$NEW_NAME" \
    -engine cmd="$OLD_CMD" name="$OLD_NAME" \
    -each proto=uci tc="$TIME_CONTROL" option.Hash="$HASH" option.Threads="$THREADS" \
    -rounds "$((GAMES / 2))" -games 2 -repeat -recover \
    -concurrency "$CONCURRENCY" \
    "${OPENING_STRING[@]}" \
    -resign movecount="$(cfg '.adjudication.resign_move_count')" score="$(cfg '.adjudication.resign_score')" \
    -draw movenumber="$(cfg '.adjudication.draw_move_number')" movecount="$(cfg '.adjudication.draw_move_count')" score="$(cfg '.adjudication.draw_score')" \
    -ratinginterval 10 \
    -pgnout file="$PGN_OUTPUT"; } \
    | output

echo "Match finished!"
echo "Results saved in $RESULT_OUTPUT"
echo "Games saved in $PGN_OUTPUT"
