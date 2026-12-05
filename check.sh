#!/bin/bash
# check.sh [--quick]: every check that needs no phone and no Mac. Needs what build.sh needs, and gcc, make and Firefox.
# Builds the app, reads the APK, builds it again in another folder and compares, and runs the tests of each part. Without --quick
# it also plants faults in the sources, and each must be caught (about 10 minutes on a fast desktop). Logs: build/check/.
set -u
root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
cd "$root" || exit 2
mutants=--mutants
[ "${1:-}" = --quick ] && mutants=
out="$root/build/check"
mkdir -p "$out"
fails=0
step() { printf '\n== %s\n' "$1"; }
row() { # STATUS NAME
    if [ "$1" = 0 ]; then echo "PASS $2"; else echo "FAIL $2"; fails=$((fails + 1)); fi
}
part() { # NAME COMMAND...: its log, its failures and its totals
    local name=$1 rc
    shift
    "$@" > "$out/$name.log" 2>&1
    rc=$?
    grep -E '^(FAIL|MISSED|SURVIVED|SKIP|Traceback|[A-Za-z]*Error)|: [0-9]+ PASS|[0-9]+ of [0-9]+ caught|^PASS [0-9]+ ' "$out/$name.log" | grep -v 'as required on planted fault'
    row $rc "$name (build/check/$name.log)"
}

step "the build"
sh build.sh sign > "$out/build.log" 2>&1 || { tail -n 20 "$out/build.log"; echo "FAIL the build"; exit 1; }
b="$root/build"
(cd build && sha256sum garage-unsigned.apk)

step "the APK"
python3 -B test/apk_check.py build/garage.apk | tee "$out/apk.log"
row "${PIPESTATUS[0]}" "the APK asks for nothing more and has no unexplained code"
python3 -B test/apk_compare.py build/garage.apk build/garage-unsigned.apk > "$out/compare.log"; row $? "the signed APK without its signature is the unsigned one"
# known-bad: INTERNET added, a permission gone, the viewer open to other apps, backup allowed, a library that connects
m=android/AndroidManifest.xml
sed 's|^    <uses-sdk |    <uses-permission android:name="android.permission.INTERNET" />\n&|' $m > "$out/internet.xml"
sed '/ViewerActivity"/,/\/>/s/exported="false"/exported="true"/' $m > "$out/exported.xml"
sed 's/allowBackup="false"/allowBackup="true"/' $m > "$out/backup.xml"
grep -v 'permission.WAKE_LOCK' $m > "$out/fewer.xml"
for kind in internet exported backup fewer; do
    cmp -s $m "$out/$kind.xml" && row 1 "the $kind control changed nothing"
    MANIFEST="$out/$kind.xml" APK="control-$kind" sh build.sh > "$out/$kind.log" 2>&1 || row 1 "the $kind control did not build"
done
printf '#include <sys/socket.h>\nint call(const struct sockaddr *a) { return connect(socket(AF_INET, SOCK_STREAM, 0), a, sizeof *a); }\n' > "$out/connects.c"
"${ANDROID_NDK_HOME:-$ANDROID_HOME/ndk/30.0.16248370}"/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang -shared -fPIC "$out/connects.c" -o "$out/libconnects.so"
python3 -B test/apk_check.py --controls "$out/libconnects.so" "$b/control-internet-unsigned.apk=also android.permission.INTERNET" \
    "$b/control-fewer-unsigned.apk=missing android.permission.WAKE_LOCK" "$b/control-exported-unsigned.apk=only exported" "$b/control-backup-unsigned.apk=allowBackup"
row $? "each known-bad APK is caught"
rm -f "$b"/control-*-unsigned.apk

step "the same bytes from another folder"
copy=$(mktemp -d)
trap 'rm -rf -- "${copy:?}"' EXIT
mkdir "$copy/elsewhere"
tar -cf - --exclude=./build --exclude='./*/build' --exclude=./.git . | tar -xf - -C "$copy/elsewhere"
if sh "$copy/elsewhere/build.sh" > "$out/again.log" 2>&1; then
    cmp -s "$b/garage-unsigned.apk" "$copy/elsewhere/build/garage-unsigned.apk"; row $? "the unsigned APK is the same from two folders"
    printf '\n' >> "$copy/elsewhere/web/garage-app.css"
    sh "$copy/elsewhere/build.sh" >> "$out/again.log" 2>&1
    if cmp -s "$b/garage-unsigned.apk" "$copy/elsewhere/build/garage-unsigned.apk"; then row 1 "one byte more in a file gave the same APK"
    else echo "caught one byte more in a file: another APK"; fi
else tail -n 20 "$out/again.log"; row 1 "the second build"; fi

step "the parts"
part recorder make -C recorder check
part logger make -C logger check
part logger-by-hand python3 -I logger/handcheck.py
part guide sh guide/check.sh
part licences python3 -B test/licences_check.py
cp -r third_party/licences "$out/licences-bad" && printf x >> "$out/licences-bad/sdl.txt"
if python3 -B test/licences_check.py "$out/licences-bad" > "$out/licences-bad.log"; then row 1 "a changed licence text was not seen"; else echo "caught $(tail -n 1 "$out/licences-bad.log")"; fi
rm -rf "$out/licences-bad"
if [ -e "${WASI_ROOT:-/usr/share/wasi-sysroot}" ]; then
    sh logger/build-logger.sh "$out/logger-engine.js" && cmp "$out/logger-engine.js" web/logger-engine.js; row $? "web/logger-engine.js is logger/vbo2dlog.c, compiled"
else echo "SKIP web/logger-engine.js compiled again (no wasi-libc here)"; fi
sh logger/build-calendar.sh "$out/date-engine.js" && cmp "$out/date-engine.js" web/date-engine.js; row $? "web/date-engine.js is logger/calendar-core.c, compiled"
part recordings python3 -B test/recording_check.py $mutants
part alarms python3 -B test/alarm_check.py $mutants
part reader-in-the-page python3 -B test/logger_check.py $mutants
part pages python3 -B test/garage_check.py $mutants
part apple python3 -B test/apple_check.py $mutants

echo
if [ "$fails" = 0 ]; then echo "check.sh: PASS"; else echo "check.sh: $fails FAILED"; exit 1; fi
