#!/bin/sh
# check.sh: garage-guide.tree has a note on every line, SOURCED and a known source beside every number, and known keys and fields;
# the pages are what gen.sh makes of it. Also proves that each check fires on bad.tree (planted faults) and that one changed
# byte in a page is caught. Exit 0 only when all hold.
set -u
D=$(cd "$(dirname "$0")" && pwd)
B=$(mktemp -d)
trap 'rm -rf "$B"' EXIT
"${CC:-cc}" -std=c2x -O2 -Wall -Wextra -Werror -ffp-contract=off -I"$D/../viewer" -o "$B/garage" "$D/garage.c" || { echo "guide: FAIL build"; exit 1; }
bad=0
if "$B/garage" check "$D/garage-guide.tree" > "$B/real.txt"; then echo "PASS guide: $(tail -n 1 "$B/real.txt")"
else grep '^FAIL' "$B/real.txt" | head -20; echo "FAIL guide: the tree"; bad=1; fi
if "$B/garage" check "$D/bad.tree" > "$B/bad.txt"; then echo "FAIL guide: bad.tree passed"; bad=1; fi
for code in P0 NONOTE UNLABELED NOSRC SRCMISSING FILLSUNKNOWN FEWTOPICS FEWNODES; do
	if grep -q "^FAIL $code " "$B/bad.txt"; then echo "caught a planted $code"; else echo "MISSED a planted $code"; bad=1; fi
done
"$B/garage" gen "$D/garage-guide.tree" "$B/regen" || bad=1
if diff -r "$B/regen/pages" "$D/pages" > /dev/null && cmp -s "$B/regen/INDEX.md" "$D/INDEX.md"; then
	echo "PASS guide: $(ls "$B/regen/pages" | wc -l) pages and INDEX.md are the tree's"
else echo "FAIL guide: pages/ or INDEX.md differs from the tree (run gen.sh)"; bad=1; fi
f=$(ls "$B/regen/pages" | head -n 1)
printf 'x' >> "$B/regen/pages/$f"
if diff -r "$B/regen/pages" "$D/pages" > /dev/null; then echo "MISSED a changed byte in a page"; bad=1; else echo "caught a changed byte in a page"; fi
exit $bad
