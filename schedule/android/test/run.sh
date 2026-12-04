#!/bin/sh
# Use the installed image and a private, disposable AVD data directory.
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
if ! test -x "$root/schedule-host" || ! test -f "$root/build/android/schedule-test.apk" || ! test -f "$root/build/android/schedule.apk"; then
    echo 'Build schedule-host and the signed release/debug Android APKs first.' >&2
    exit 2
fi
sdk=${SCHEDULE_EMULATOR_SDK:-}
avd_spec=${SCHEDULE_AVD_CONFIG:-}
emulator="$sdk/emulator/emulator"
if ! test -x "$emulator" || ! test -r "$avd_spec"; then
    echo 'Set SCHEDULE_EMULATOR_SDK and SCHEDULE_AVD_CONFIG to the installed API 30 image.' >&2
    exit 2
fi
out=${1:-$root/build/android-acceptance}
mkdir -p "$out"
out=$(cd "$out" && pwd)
state=$(mktemp -d "$out/avd.XXXXXXXX")
emu_pid=''
ports=$(python3 - <<'PY'
import socket
def vacant(ports):
    used=[]
    try:
        for p in ports:
            s=socket.socket()
            used.append(s)
            s.bind(("127.0.0.1",p))
        return True
    except OSError:
        return False
    finally:
        for s in used:s.close()
adb=next(i for i in range(5090,5150) if vacant([i]))
emu=next(i for i in range(5570,5616,2) if vacant([i,i+1]))
print(adb,emu)
PY
)
set -- $ports
adb_port=$1
console_port=$2
serial=emulator-$console_port
# These ports were unbound before this run. Stop only the emulator this script
# launched and its own ADB server. Never reset or launch any USB-connected app.
cleanup() {
    if test -n "$emu_pid"; then
        if adb -P "$adb_port" -s "$serial" emu avd name 2>/dev/null | rg -qx 'schedule-api30'; then
            adb -P "$adb_port" -s "$serial" emu kill >/dev/null 2>&1 || true
        fi
        kill "$emu_pid" 2>/dev/null || true
        wait "$emu_pid" 2>/dev/null || true
    fi
    adb -P "$adb_port" kill-server >/dev/null 2>&1 || true
    rm -rf "$state"
}
trap cleanup EXIT
trap 'exit 130' INT TERM
export ANDROID_SDK_ROOT="$sdk" ANDROID_AVD_HOME="$state/avd" ANDROID_EMULATOR_HOME="$state/user"
export ANDROID_ADB_SERVER_PORT="$adb_port" ADB_SERVER_SOCKET="tcp:localhost:$adb_port" QT_QPA_PLATFORM=offscreen
mkdir -p "$ANDROID_AVD_HOME/schedule-api30.avd" "$ANDROID_EMULATOR_HOME"
python3 - "$avd_spec" "$ANDROID_AVD_HOME" <<'PY'
import re,sys
from pathlib import Path
spec=Path(sys.argv[1])
base=Path(sys.argv[2])
folder=base/"schedule-api30.avd"
config=re.sub(r"(?m)^AvdId\s*=.*$","AvdId = schedule-api30",spec.read_text())
config=re.sub(r"(?m)^disk.dataPartition.size\s*=.*$","disk.dataPartition.size = 3221225472",config)
(folder/"config.ini").write_text(config)
(base/"schedule-api30.ini").write_text(f"avd.ini.encoding=UTF-8\npath={folder}\ntarget=android-30\n")
PY
adb -P "$adb_port" --one-device schedule-test-emulator-only start-server
"$emulator" -avd schedule-api30 -no-window -no-audio -no-snapshot -no-boot-anim \
    -accel on -gpu swiftshader -memory 1536 -cores 2 -ports "$console_port,$((console_port+1))" \
    -no-metrics -camera-back none -camera-front none >"$out/emulator.log" 2>&1 &
emu_pid=$!
tries=0
until test "$(adb -P "$adb_port" -s "$serial" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1; do
    tries=$((tries+1))
    if ! kill -0 "$emu_pid" 2>/dev/null || test "$tries" -gt 100; then
        echo 'Disposable emulator failed to boot in 100 seconds' >&2
        exit 1
    fi
    sleep 1
done
adb -P "$adb_port" -s "$serial" install -r "$root/build/android/schedule-test.apk"
PYTHONDONTWRITEBYTECODE=1 python3 -u "$root/android/test/acceptance.py" \
    --adb-port "$adb_port" --serial "$serial" --evidence "$out"
PYTHONDONTWRITEBYTECODE=1 python3 -u "$root/android/test/release_smoke.py" \
    --adb-port "$adb_port" --serial "$serial" --apk "$root/build/android/schedule.apk" --evidence "$out"
