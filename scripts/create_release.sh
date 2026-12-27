#!/bin/bash

set -e

# This script expects these env variables to be set:
#   VERSION (release prefix)

BUILD_DIR=".build-release"
RELEASE_DIR=".release"

# List of elements that we cross compile.
# They refer to the .txt files in our 'targets' folder
ARCHS=(
    "linux-x86-64-v2"
    "linux-x86-64-v3"
    "windows-x86-64-v2"
    "windows-x86-64-v3"
)

# Ensure that we always have an empty release folder
rm -rf "$RELEASE_DIR" || true
mkdir -p "$RELEASE_DIR"

# PGO: record one profile with bench on a linux build with profiling - all release builds use it.
# it's built with the system clang, as llvm-mingw's clang (first in PATH) has no linux profiling runtime
PGO_DIR=".build-pgo"
rm -rf "$PGO_DIR"
(
    export PATH="/usr/bin:$PATH"
    meson setup "$PGO_DIR" --cross-file targets/linux-x86-64-v3.txt --buildtype=release -Db_pgo=generate
    meson compile -C "$PGO_DIR"
    LLVM_PROFILE_FILE="$PGO_DIR/pgo.profraw" "$PGO_DIR/meltdown-chess-engine" bench
    llvm-profdata merge -o "$PGO_DIR/default.profdata" "$PGO_DIR/pgo.profraw"
)

for ARCH in "${ARCHS[@]}"; do
    echo "Building for $ARCH..."

    # Clean build directory for each architecture
    rm -rf "$BUILD_DIR"
    meson setup "$BUILD_DIR" --cross-file targets/$ARCH.txt --wipe --buildtype=release -Dmeltdown-version="$VERSION" -Db_pgo=use
    cp "$PGO_DIR/default.profdata" "$BUILD_DIR/"

    meson compile -C "$BUILD_DIR"

    # Rename the binary with architecture and version info 
    if [[ -f "$BUILD_DIR/meltdown-chess-engine" ]]; then
        cp "$BUILD_DIR/meltdown-chess-engine" "$RELEASE_DIR/meltdown-$VERSION-$ARCH"
    elif [[ -f "$BUILD_DIR/meltdown-chess-engine.exe" ]]; then
        cp "$BUILD_DIR/meltdown-chess-engine.exe" "$RELEASE_DIR/meltdown-$VERSION-$ARCH.exe"
    fi

    echo "Finished building for $ARCH."
done

# Create a tarball with all builds
pushd "$RELEASE_DIR"
tar -czvf "meltdown-$VERSION.tar.gz" *
popd

echo "All builds completed successfully!"
