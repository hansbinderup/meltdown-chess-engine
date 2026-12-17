#!/bin/bash

set -e # Exit on any error

# usage: ./build-engines.sh <base> [dev]
#        ./build-engines.sh --skip-base [dev]
#        ./build-engines.sh --skip-dev [base]
#
# Builds two engines:
#   meltdown-dev:  the dev version - the current working tree (uncommitted changes included) if left out
#   meltdown-base: the base version
#
# A version is a git ref (branch, tag or commit) or the path to an engine binary. Refs are built
# from a temporary git worktree, so there's no need to stash or commit local changes and the
# current checkout is never touched.
#
# --skip-base / --skip-dev only build the other engine (the working tree if left out) - for matches
# against other engines.
#
# The name (branch or ref) and the commit of each engine are written to meltdown-<dev|base>.ref
# for the match.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(git -C "$SCRIPT_DIR" rev-parse --show-toplevel)"
NATIVE_TARGET=$("$ROOT/scripts/get-native-target.sh")

BUILD_BASE=true
BUILD_DEV=true
case "$1" in
    --skip-base) BUILD_BASE=false; DEV_VERSION="$2" ;;
    --skip-dev) BUILD_DEV=false; BASE_VERSION="$2" ;;
    "") echo "Usage: $0 <base> [dev] | --skip-base [dev] | --skip-dev [base]"; exit 1 ;;
    *) BASE_VERSION="$1"; DEV_VERSION="$2" ;;
esac

WORKTREE="$SCRIPT_DIR/.base-worktree"

# builds the meson project in $1 and copies the binary to $2
build_engine() {
    local source_dir="$1"
    local output="$2"
    local build_dir="$source_dir/.build-fastchess"

    meson setup "$build_dir" "$source_dir" --wipe --cross-file "$ROOT/targets/$NATIVE_TARGET" --buildtype=release
    meson compile -C "$build_dir"
    cp "$build_dir/meltdown-chess-engine" "$output"
}

cleanup() {
    git -C "$ROOT" worktree remove --force "$WORKTREE" 2>/dev/null || true
}

trap cleanup EXIT

# a name for the current checkout: the branch - or for a detached HEAD (eg. a worktree for a test)
# a tag or a remote branch pointing at it, else the commit
checkout_name() {
    local name
    name="$(git -C "$ROOT" branch --show-current)"
    [ -n "$name" ] || name="$(git -C "$ROOT" tag --points-at HEAD | head -n1)"
    [ -n "$name" ] || name="$(git -C "$ROOT" branch -r --points-at HEAD --format='%(refname:lstrip=3)' | grep -vx HEAD | head -n1)"
    [ -n "$name" ] || name="$(git -C "$ROOT" rev-parse --short HEAD)"
    echo "$name"
}

# builds or copies the version $1 to the binary $2 and describes it in $2.ref: name and commit
prepare_engine() {
    local version="$1"
    local output="$2"
    local name commit

    if [ -z "$version" ]; then
        echo "Building [working tree]"
        build_engine "$ROOT" "$output"
        rm -rf "$ROOT/.build-fastchess"
        name="$(checkout_name)"
        commit="$(git -C "$ROOT" rev-parse --short HEAD)"
        if ! git -C "$ROOT" diff --quiet HEAD; then
            commit+=" + uncommitted changes"
        fi
    elif [[ -f "$version" && -x "$version" ]]; then
        echo "Using binary [$version]"
        cp "$version" "$output"
        name="$(basename "$version")"
        commit="$(realpath "$version")"
    else
        echo "Building [$version]"
        cleanup
        git -C "$ROOT" worktree add --detach "$WORKTREE" "$version"
        build_engine "$WORKTREE" "$output"
        cleanup
        # CI passes remote branches
        name="${version#origin/}"
        commit="$(git -C "$ROOT" rev-parse --short "$version^{commit}")"
    fi

    printf '%s\n%s\n' "$name" "$commit" > "$output.ref"
    "$output" bench | tail -n1
}

if $BUILD_BASE; then
    prepare_engine "$BASE_VERSION" "$SCRIPT_DIR/meltdown-base"
fi
if $BUILD_DEV; then
    prepare_engine "$DEV_VERSION" "$SCRIPT_DIR/meltdown-dev"
fi

echo "Done"
