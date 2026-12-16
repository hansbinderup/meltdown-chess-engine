#!/bin/bash

# downloads the opening book for SPSA: unbalanced (UHO) openings from lichess, so fewer games are drawn

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_DIR="$(dirname "$SCRIPT_DIR")/training-data"
mkdir -p "$TARGET_DIR"

URL="https://github.com/official-stockfish/books/raw/master/UHO_Lichess_4852_v1.epd.zip"

echo "Downloading to $TARGET_DIR..."
wget --continue -P "$TARGET_DIR" "$URL"

pushd "$TARGET_DIR" >/dev/null
echo "Unpacking the book.."
python3 -m zipfile -e UHO_Lichess_4852_v1.epd.zip .
rm UHO_Lichess_4852_v1.epd.zip
popd >/dev/null
