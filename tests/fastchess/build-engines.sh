#!/bin/bash

set -e # Exit on any error

# usage: ./build-engines.sh <base-ref>
#
# Builds two engines:
#   meltdown-dev:  the current working tree (uncommitted changes included)
#   meltdown-base: the provided git ref (branch, tag or commit)
#
# The base engine is built from a temporary git worktree, so there's no need to
# stash or commit local changes and the current checkout is never touched.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(git -C "$SCRIPT_DIR" rev-parse --show-toplevel)"
NATIVE_TARGET=$("$ROOT/scripts/get-native-target.sh")

if [ -z "$1" ]; then
    echo "Usage: $0 <base-ref>"
    exit 1
fi

BASE_REF="$1"
BASE_WORKTREE="$SCRIPT_DIR/.base-worktree"

# builds the meson project in $1 and copies the binary to $2
build_engine() {
    local source_dir="$1"
    local output="$2"
    local build_dir="$source_dir/.build-fastchess"

    meson setup "$build_dir" "$source_dir" --wipe --cross-file "$ROOT/targets/$NATIVE_TARGET" --buildtype=release
    meson compile -C "$build_dir"
    cp "$build_dir/meltdown-chess-engine" "$output"
    "$output" bench | tail -n1
}

# describes the build in $1.ref for the match: the name (branch or ref) and the commit
describe_engine() {
    local output="$1"
    local name="$2"
    local commit="$3"
    printf '%s\n%s\n' "$name" "$commit" > "$output.ref"
}

cleanup() {
    git -C "$ROOT" worktree remove --force "$BASE_WORKTREE" 2>/dev/null || true
}

trap cleanup EXIT

echo "Building base [$BASE_REF]"
cleanup
git -C "$ROOT" worktree add --detach "$BASE_WORKTREE" "$BASE_REF"
build_engine "$BASE_WORKTREE" "$SCRIPT_DIR/meltdown-base"
describe_engine "$SCRIPT_DIR/meltdown-base" "${BASE_REF#origin/}" "$(git -C "$ROOT" rev-parse --short "$BASE_REF^{commit}")"

echo "Building dev [working tree]"
build_engine "$ROOT" "$SCRIPT_DIR/meltdown-dev"
DEV_COMMIT="$(git -C "$ROOT" rev-parse --short HEAD)"
if ! git -C "$ROOT" diff --quiet HEAD; then
    DEV_COMMIT+=" + uncommitted changes"
fi
describe_engine "$SCRIPT_DIR/meltdown-dev" "$(git -C "$ROOT" branch --show-current || true)" "$DEV_COMMIT"
rm -rf "$ROOT/.build-fastchess"

echo "Done"
