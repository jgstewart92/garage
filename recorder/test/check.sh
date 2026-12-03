#!/bin/sh
# The recorder on synthetic signals: test_rec.c with ASan and UBSan, its threads under TSan, a really full disk (needs unprivileged
# user namespaces; skipped with a note without them), and each planted fault (REC_FAULT) must fail its test.
set -u
cd "$(dirname -- "$0")/.." || exit 2
rm -rf -- build/out && mkdir -p build/out/tsan build/out/fault build/out/full || exit 2
make -s all || { echo "FAIL recorder: build"; exit 1; }
pass=0 fail=0 caught=0 missed=0
ok() { pass=$((pass + 1)); echo "PASS recorder: $*"; }
no() { fail=$((fail + 1)); echo "FAIL recorder: $*"; }
tests="example gap wavgap gapclick silence late threads kill killwav fulllog fullwav refuse stamp"
timeout -k 10 120 build/test-san build/out $tests > build/out/san.log 2>&1; rc=$?
sed 's/^\(PASS\|FAIL\) /&recorder: /' build/out/san.log
pass=$((pass + $(grep -c '^PASS' build/out/san.log))) fail=$((fail + $(grep -c '^FAIL' build/out/san.log)))
if [ "$rc" = 0 ] && [ "$(grep -c '^PASS' build/out/san.log)" = "$(echo $tests | wc -w)" ]; then ok "ASan, UBSan and the leak check are quiet"; else no "sanitizers, exit $rc"; fi
if timeout -k 10 120 build/test-tsan build/out/tsan threads > build/out/tsan.log 2>&1 && ! grep -q WARNING build/out/tsan.log; then ok "no data race"
else tail -20 build/out/tsan.log; no "threads"; fi
full() { unshare -rm sh -c 'mount -t tmpfs -o size=300k t build/out/full && exec timeout -k 10 60 "$1" build/out/full enospc' sh "$1" 2>&1; }
faults="1:example 1:gap 2:gap 3:threads 3:example 4:fulllog 5:late 6:silence 7:wavgap 8:kill 9:fulllog 10:gapclick 11:killwav"
if unshare -rm sh -c 'mount -t tmpfs t build/out/full' 2> /dev/null; then
    full build/test-san > build/out/full.log
    if grep -q '^PASS enospc' build/out/full.log; then ok "a full 300 kB disk: stopped with its reason, the log reads"; else cat build/out/full.log; no "a full disk"; fi
    faults="$faults 4:enospc"
else echo "SKIP recorder: the full disk (no user namespaces here)"; fi
for p in $faults; do
    f=${p%%:*} t=${p#*:}
    make -s "build/test-f$f" || { no "build of fault $f"; continue; }
    if [ "$t" = enospc ]; then full "build/test-f$f" > build/out/fault.log
    else rm -rf -- build/out/fault && mkdir build/out/fault; timeout -k 10 120 "build/test-f$f" build/out/fault "$t" > build/out/fault.log 2>&1; fi
    if grep -q "^FAIL $t" build/out/fault.log; then caught=$((caught + 1)); echo "caught fault $f: $(head -n 1 build/out/fault.log)"
    else missed=$((missed + 1)); echo "MISSED fault $f by $t"; fi
done
echo "recorder: $pass PASS, $fail FAIL; planted faults caught $caught of $((caught + missed))"
[ "$fail" = 0 ] && [ "$missed" = 0 ]
