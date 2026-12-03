#!/bin/sh
# build-logger.sh [OUT.js]: vbo2dlog.c as WebAssembly (WASI), embedded as text in ../web/logger-engine.js, so that the page loads it
# without a request. The app's build does not run this: it takes the file as it is in web/. Run it to see that the file comes from this source.
# WASM_CC: the NDK's clang (30.0.16248370). WASI_ROOT: wasi-libc's sysroot (git 2e6fb9d8). WASI_RT: compiler-rt 23.1.5's wasm32 builtins.
set -eu
cd "$(dirname "$0")"
cc=${WASM_CC:-"${ANDROID_NDK_HOME:-"${ANDROID_HOME:?set ANDROID_HOME or WASM_CC}/ndk/30.0.16248370"}/toolchains/llvm/prebuilt/linux-x86_64/bin/clang"}
sysroot=${WASI_ROOT:-/usr/share/wasi-sysroot}
rt=${WASI_RT:-$(ls /usr/lib/clang/*/lib/wasm32-unknown-wasip1/libclang_rt.builtins.a | head -n 1)}
out=${1:-../web/logger-engine.js}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$cc" --target=wasm32-wasip1 --sysroot="$sysroot" -std=c2x -D_GNU_SOURCE -O2 -ffp-contract=off -Wall -Wextra -Werror -I. \
  -nostartfiles -nodefaultlibs -Wl,-z,stack-size=1048576 -Wl,--strip-all -mexec-model=reactor \
  "$sysroot/lib/wasm32-wasip1/crt1-reactor.o" logger-core.c -lc "$rt" -o "$work/logger.wasm"
python3 - "$work/logger.wasm" "${out}" <<'PY'
import base64,hashlib,pathlib,re,sys
wasm=pathlib.Path(sys.argv[1]).read_bytes()
version=re.search(r'#define V2D_VERSION "([^"]+)"',pathlib.Path("vbo2dlog.h").read_text()).group(1)
payload=base64.b64encode(wasm).decode("ascii")
s='''/* Generated from logger-core.c and vbo2dlog/ (vbo2dlog %s) with build-logger.sh; wasm sha256 %s. */
"use strict";
window.scheduleLogger = (() => {
  const enc = new TextEncoder(), dec = new TextDecoder();
  let x = null;
  const mem = () => new DataView(x.memory.buffer);
  const wasi = {
    fd_write(fd, iovs, n, written) {
      let total = 0;
      for (let i = 0; i < n; i++) total += mem().getUint32(iovs + i * 8 + 4, true);
      mem().setUint32(written, total, true);
      return 0;
    },
    fd_seek() { return 8; },
    fd_close() { return 8; },
    clock_time_get(id, precision, out) {
      mem().setBigUint64(out, BigInt(Date.now()) * 1000000n, true);
      return 0;
    },
  };
  const ready = WebAssembly.instantiate(
    Uint8Array.from(atob("%s"), (c) => c.charCodeAt(0)),
    { wasi_snapshot_preview1: wasi },
  ).then((m) => {
    x = m.instance.exports;
    if (x._initialize) x._initialize();
  }, (e) => {
    // wasi-libc uses reference types and multi-value: Chromium 96+, Safari 15+, Firefox 79+.
    throw Error("this device's web engine cannot run the logger reader (" + e.message + ")");
  });
  ready.catch(() => {});
  const text = (p, n) => n ? dec.decode(new Uint8Array(x.memory.buffer, p, n).slice()) : "";
  function put(bytes) {
    const p = x.logger_alloc(bytes.length);
    if (!p) throw Error("Not enough memory to read the logger file.");
    new Uint8Array(x.memory.buffer).set(bytes, p);
    return p;
  }
  async function convert(name, data) {
    await ready;
    const safe = (String(name).split(/[\\\\/]/).pop() || "logger").replace(/[^\\x20-\\x7e]/g, "_").slice(0, 200);
    const np = put(enc.encode(safe + "\\0")), dp = put(data);
    try {
      const rc = x.logger_convert(np, dp, data.length);
      const err = text(x.logger_err(), x.logger_err_len()).trim();
      if (rc) {
        const prefix = "vbo2dlog: " + safe + ": ";
        throw Error((err.startsWith(prefix) ? err.slice(prefix.length) : err) || "The logger file could not be read.");
      }
      return text(x.logger_out(), x.logger_out_len());
    } finally {
      x.logger_free(np);
      x.logger_free(dp);
    }
  }
  return { ready, convert, version: "%s" };
})();
''' % (version, hashlib.sha256(wasm).hexdigest(), payload, version)
pathlib.Path(sys.argv[2]).write_text(s)
PY
