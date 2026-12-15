#!/bin/sh
# Build Airlock and its review cards (the page shows the cards, read from the code by the compiler).
set -e
cd "$(dirname "$0")"
VOWC="${VOWC:-vowc}"
"$VOWC" test main.vow
"$VOWC" build main.vow -o airlock --release
"$VOWC" review main.vow tools.vow mcp.vow > ui/cards.txt
echo "built ./airlock; connect it with: claude mcp add airlock -- $(pwd)/run.sh"
