#!/bin/sh
# gen.sh: build pages/*.md and INDEX.md from garage-guide.tree (the one source). Run from anywhere.
set -eu
D=$(cd "$(dirname "$0")" && pwd)
B=$(mktemp -d)
trap 'rm -rf "$B"' EXIT
"${CC:-cc}" -std=c2x -O2 -Wall -Wextra -ffp-contract=off -I"$D/../viewer" -o "$B/garage" "$D/garage.c"
"$B/garage" gen "$D/garage-guide.tree" "$B/out"
rm -rf "$D/pages"
cp -r "$B/out/pages" "$D/pages"
cp "$B/out/INDEX.md" "$D/INDEX.md"
echo "gen.sh: $(ls "$D/pages" | wc -l) pages"
