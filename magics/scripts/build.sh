#!/bin/bash

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPT_PARENT="$(dirname "$SCRIPT_DIR")"
SCRIPT_GRANDPARENT="$(dirname "$SCRIPT_PARENT")"

BUILD_DIR="$SCRIPT_GRANDPARENT/.build-magics"

if [ ! -d "$BUILD_DIR" ]; then
    echo "Setting up Meson..."
    meson setup "$BUILD_DIR" --buildtype=release -Dmagics=true
fi

meson compile -C "$BUILD_DIR"
