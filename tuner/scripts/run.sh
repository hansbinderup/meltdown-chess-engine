#!/bin/bash

# tunes the evaluation through the engine of a tuning build with meltune (in the nix dev shell)
# arguments are passed on to meltune: run.sh [book] [options] - see 'meltune tune --help'

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CURRENT_DIR="$(pwd)"
SCRIPT_PARENT="$(dirname "$SCRIPT_DIR")"
SCRIPT_GRANDPARENT="$(dirname "$SCRIPT_PARENT")"

BUILD_DIR="$SCRIPT_GRANDPARENT/.build-tuning"
GENERATED_FILE="$SCRIPT_GRANDPARENT/src/evaluation/generated/tuned_terms.h"

if ! command -v meltune >/dev/null; then
    echo "meltune not found - run this from the nix dev shell (nix develop)"
    exit 1
fi

source "$SCRIPT_DIR/build.sh"

cleanup() {
    clang-format -i "$GENERATED_FILE"
}

trap cleanup EXIT

meltune tune --engine "$BUILD_DIR/meltdown-chess-engine" "$@"
