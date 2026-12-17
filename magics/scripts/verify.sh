#!/bin/bash

# builds and runs the generator and checks that its output matches the magics in src/magics/hashing.h

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(dirname "$(dirname "$SCRIPT_DIR")")"

"$SCRIPT_DIR/build.sh"

GENERATED=$("$ROOT_DIR/.build-magics/magics/magics" | grep -oE '0x[0-9a-f]+ULL')
CURRENT=$(grep -oE '0x[0-9a-f]+ULL' "$ROOT_DIR/src/magics/hashing.h")

if [ "$GENERATED" != "$CURRENT" ]; then
    echo "::error title=verify-magics::Generated magics differ from src/magics/hashing.h"
    diff <(echo "$CURRENT") <(echo "$GENERATED") || true
    exit 1
fi

echo "Generated magics match src/magics/hashing.h"
