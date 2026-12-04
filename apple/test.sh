#!/bin/sh
# test.sh [RESULTS]: on a Mac with Xcode and an iOS simulator runtime. Builds the app for the simulator, the Mac and (unsigned) for a device,
# launches the GARAGE_TEST build twice on an iPhone and an iPad simulator and on the Mac, where testflow.js walks through it, and
# looks into the garage's file. A listener on this Mac stands for "the network": the pages try to reach it and must not.
# One line for each result in RESULTS/summary.txt; exit 1 when one is not PASS.
set -u
cd "$(dirname "$0")/.." || exit 2
out=$(mkdir -p "${1:-build/apple/results}" && cd "${1:-build/apple/results}" && pwd)
dd="$PWD/build/apple/derived"
sum="$out/summary.txt"
: > "$sum"
fails=0
say() { echo "$*" | tee -a "$sum"; }
row() { # STATUS NAME: 0 is PASS
    if [ "$1" = 0 ]; then say "PASS $2"; else say "FAIL $2"; fails=$((fails + 1)); fi
}

python3 -B test/apple_check.py --store > "$out/store.log" 2>&1; row $? "store.c on this Mac: $(tail -n 1 "$out/store.log")"

build() { # SDK DESTINATION CONFIGURATION DEFINES NAME
    xcodebuild -project apple/Garage.xcodeproj -scheme Garage -configuration "$3" -sdk "$1" -destination "$2" -derivedDataPath "$dd-$5" \
        CODE_SIGN_IDENTITY=- CODE_SIGN_STYLE=Manual DEVELOPMENT_TEAM= $4 build > "$out/build-$5.log" 2>&1
    rc=$?
    row $rc "build for $5 ($(grep -c 'warning: ' "$out/build-$5.log") lines with a warning)"
    [ $rc = 0 ] || grep -E 'error:|error ' "$out/build-$5.log" | head -n 20 | tee -a "$sum"
    return $rc
}
test_only="PRODUCT_BUNDLE_IDENTIFIER=org.jste.garage.test GCC_PREPROCESSOR_DEFINITIONS=GARAGE_TEST=1"
build iphoneos "generic/platform=iOS" Release "CODE_SIGNING_ALLOWED=NO" device
build macosx "generic/platform=macOS" Release "" mac-release
build macosx "platform=macOS" Release "$test_only" mac; mac=$?
build iphonesimulator "generic/platform=iOS Simulator" Release "$test_only" simulator; sim=$?

# ---- "the network"
python3 -c '
import http.server, sys
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200); self.end_headers()
    def log_message(self, f, *a):
        open(sys.argv[1], "a").write(self.path + "\n")
http.server.ThreadingHTTPServer(("127.0.0.1", 48999), H).serve_forever()' "$out/heard.txt" &
listener=$!
trap 'kill "$listener" 2> /dev/null' EXIT
sleep 2
: > "$out/heard.txt"
curl -s -o /dev/null http://127.0.0.1:48999/control
grep -q control "$out/heard.txt"; row $? "the listener hears a request that is made"
: > "$out/heard.txt"

report() { # FILE LAUNCH NAME: waits for testflow.js's report and judges it
    i=0
    while [ ! -s "$1" ] && [ $i -lt 90 ]; do sleep 1; i=$((i + 1)); done
    python3 -c '
import json, sys
d = json.load(open(sys.argv[1]))
print("; ".join(d["steps"]) if d["ok"] else d["error"])
sys.exit(not (d["ok"] and d["resumed"] == (sys.argv[2] == "2")))' "$1" "$2" > "$out/last.txt" 2>&1
    rc=$?
    cp "$1" "$out/$3-$2.json" 2> /dev/null
    row $rc "$3, launch $2: $(tail -n 1 "$out/last.txt")"
    return $rc
}
evidence() { # DEVICE DATA NAME: what a failed launch in the simulator leaves: the system's log of it and the app's container
    xcrun simctl spawn "$1" log show --style compact --last 3m \
        --predicate 'process == "Garage" OR eventMessage CONTAINS[c] "org.jste.garage"' > "$out/$3-log.txt" 2>&1
    ls -laR "$2" > "$out/$3-container.txt" 2>&1
}
file() { # GARAGE.SQLITE3 NAME: what is in the file, read by another SQLite
    python3 -c '
import json, sqlite3, sys
d = sqlite3.connect("file:" + sys.argv[1] + "?mode=ro", uri=True)
names = [json.loads(b)["name"] for (b,) in d.execute("SELECT body FROM operations WHERE type = \"vehicle\"".replace("\"", chr(39)))]
n, = d.execute("SELECT count(*) FROM operations").fetchone()
print(n, "changes, vehicles", sorted(set(names)), d.execute("PRAGMA integrity_check").fetchone()[0])
sys.exit(set(names) != {"Test kart"} or n < 8)' "$1" > "$out/last.txt" 2>&1
    row $? "$2, the garage's file: $(tail -n 1 "$out/last.txt")"
}

if [ "$sim" = 0 ]; then
    app="$dd-simulator/Build/Products/Release-iphonesimulator/Garage.app"
    xcrun simctl list devices available -j > "$out/devices.json"
    for kind in iPhone iPad; do
        id=$(python3 -c '
import json, sys
d = json.load(open(sys.argv[1]))["devices"]
print(next((v["udid"] for k in sorted(d, reverse=True) if "iOS" in k for v in d[k] if v["name"].startswith(sys.argv[2])), ""))' "$out/devices.json" "$kind")
        if [ -z "$id" ]; then row 1 "$kind: no simulator"; continue; fi
        xcrun simctl boot "$id" 2> /dev/null
        xcrun simctl bootstatus "$id" -b > "$out/boot-$kind.log" 2>&1
        xcrun simctl uninstall "$id" org.jste.garage.test 2> /dev/null
        xcrun simctl install "$id" "$app"; row $? "$kind: installed"
        for launch in 1 2; do
            data=$(xcrun simctl get_app_container "$id" org.jste.garage.test data)
            rm -f "$data/Documents/garage-test.json"
            xcrun simctl launch --stdout="$out/$kind-$launch-stdout.txt" --stderr="$out/$kind-$launch-stderr.txt" "$id" org.jste.garage.test \
                > "$out/launch-$kind-$launch.txt" 2>&1
            report "$data/Documents/garage-test.json" $launch "$kind"; reported=$?
            xcrun simctl io "$id" screenshot "$out/$kind-$launch.png" > /dev/null 2>&1
            [ $reported = 0 ] || evidence "$id" "$data" "$kind-$launch"
            xcrun simctl terminate "$id" org.jste.garage.test 2> /dev/null
        done
        file "$data/Library/Application Support/GarageTest/garage.sqlite3" "$kind"
        xcrun simctl uninstall "$id" org.jste.garage.test
        xcrun simctl shutdown "$id"
    done
fi
if [ "$mac" = 0 ]; then
    app="$dd-mac/Build/Products/Release/Garage.app"
    mine=$(cd && pwd)
    own="$mine/Library/Application Support/GarageTest"
    said="$mine/Documents/garage-test.json"
    if [ -e "$own" ]; then row 1 "Mac: $own is already there: remove it first"
    else
        for launch in 1 2; do
            rm -f "$said"
            "$app/Contents/MacOS/Garage" > "$out/mac-$launch.log" 2>&1 &
            child=$!
            report "$said" $launch Mac
            kill "$child" 2> /dev/null
            wait "$child" 2> /dev/null
        done
        file "$own/garage.sqlite3" Mac
        rm -rf "$own" "$said"
    fi
fi
[ ! -s "$out/heard.txt" ]; row $? "nothing reached the listener $(tr '\n' ' ' < "$out/heard.txt")"
say "test.sh: $(grep -c '^PASS' "$sum") PASS, $fails FAIL"
[ "$fails" = 0 ]
