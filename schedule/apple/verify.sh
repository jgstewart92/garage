#!/bin/sh
set -eu
root=$(cd "$(dirname "$0")/.." && pwd);cd "$root"
out=build/apple/results;mkdir -p "$out"
sh apple/build.sh macosx
sh apple/build.sh iphonesimulator
sh apple/build.sh iphoneos
sh apple/build.sh macosx test
sh apple/build.sh iphonesimulator test
check_report(){
  path=$1
  for i in $(seq 1 45); do
    if test -s "$path"; then python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d); assert d["ok"] and d["vehicles"]==4 and d["onHand"]==2 and d["nextDue"]=="2028-02-29"' "$path";return;fi
    sleep 1
  done; echo "Schedule did not produce an acceptance report" >&2;return 1
}
macapp=build/apple/macosx-test/Schedule.app
macreport="$HOME/Documents/Schedule Acceptance/schedule-test.json"
for pass in 1 2; do
 rm -f "$macreport"
 "$macapp/Contents/MacOS/Schedule" > "$out/mac-$pass.log" 2>&1 & child=$!
 if ! check_report "$macreport"; then kill "$child" 2>/dev/null || true; wait "$child" || true;exit 1;fi
 cp "$macreport" "$out/mac-$pass.json"
 kill "$child" 2>/dev/null || true;wait "$child" || true
done
ids=$(xcrun simctl list devices available -j | python3 -c 'import json,sys; d=[v for k,vs in json.load(sys.stdin)["devices"].items() if "iOS" in k for v in vs if v.get("isAvailable")]; print(" ".join(next(v["udid"] for v in d if v["name"].startswith(n)) for n in ("iPhone","iPad")))')
set -- $ids
test "$#" = 2
for id in "$@"; do
 xcrun simctl boot "$id" 2>/dev/null || true;xcrun simctl bootstatus "$id" -b
 xcrun simctl install "$id" build/apple/iphonesimulator-test/Schedule.app
 for pass in 1 2;do
  data=$(xcrun simctl get_app_container "$id" org.jste.schedule.test data);report="$data/Documents/schedule-test.json";rm -f "$report"
  xcrun simctl launch "$id" org.jste.schedule.test
  check_report "$report";cp "$report" "$out/$id-$pass.json"
  xcrun simctl io "$id" screenshot "$out/$id-$pass.png"
  xcrun simctl terminate "$id" org.jste.schedule.test || true
 done
 xcrun simctl shutdown "$id"
done
