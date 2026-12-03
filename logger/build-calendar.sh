#!/bin/sh
# build-calendar.sh [OUT.js]: calendar-core.c as WebAssembly in ../web/date-engine.js. The app's build takes that file as it is.
set -eu
cd "$(dirname "$0")"
cc=${WASM_CC:-"${ANDROID_NDK_HOME:-"${ANDROID_HOME:?set ANDROID_HOME or WASM_CC}/ndk/30.0.16248370"}/toolchains/llvm/prebuilt/linux-x86_64/bin/clang"}
out=${1:-../web/date-engine.js}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$cc" --target=wasm32 -std=c2x -ffp-contract=off -Oz -nostdlib -Wall -Wextra -Werror \
  -Wl,--no-entry -Wl,--strip-all -Wl,--export=schedule_next_date calendar-core.c -o "$work/calendar.wasm"
python3 - "$work/calendar.wasm" "$out" <<'PY'
import base64,pathlib,sys
payload=base64.b64encode(pathlib.Path(sys.argv[1]).read_bytes()).decode("ascii")
s='''/* Generated from calendar-core.c with build-calendar.sh. */
"use strict";
window.scheduleCalendarReady = WebAssembly.instantiate(
  Uint8Array.from(atob("%s"), byte => byte.charCodeAt(0))
).then(module => { window.scheduleNextDate = module.instance.exports.schedule_next_date; });
''' % payload
pathlib.Path(sys.argv[2]).write_text(s)
PY
