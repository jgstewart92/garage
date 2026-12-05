#!/usr/bin/env python3
"""apk_check.py APK...: what the APK may do, read from the APK itself.

Exactly the recorder's permissions and the alarms' two, no exported component but the launcher, no backup, no clear text, no adb import; and every piece of
network-capable code, and of code that reads the microphone or the location, named with why it is there (KNOWN): a hit that is not in the table fails.
--controls LIB.so BAD.apk...: the known-bad inputs, each of which must fail (see ../check.sh)."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zipfile

SDK = Path(os.environ.get("ANDROID_HOME") or sys.exit("set ANDROID_HOME to an Android SDK"))
TOOLS = SDK / "build-tools/37.0.0"
NM = next((SDK / "ndk/30.0.16248370/toolchains/llvm/prebuilt").glob("*/bin/llvm-nm"))

# Written down here a second time on purpose: the build takes them from android/AndroidManifest.xml.
PERMISSIONS = {"android.permission." + n for n in (
    "RECORD_AUDIO", "ACCESS_FINE_LOCATION", "ACCESS_COARSE_LOCATION", "POST_NOTIFICATIONS",   # asked for, each by its own switch
    "WAKE_LOCK", "FOREGROUND_SERVICE", "FOREGROUND_SERVICE_MICROPHONE", "FOREGROUND_SERVICE_LOCATION", "FOREGROUND_SERVICE_SPECIAL_USE")}
# The alarms', from Garage's own manifest: exact alarms (the person can refuse them) and the start of the phone, to arm them again.
ALARMS = {"android.permission.SCHEDULE_EXACT_ALARM", "android.permission.RECEIVE_BOOT_COMPLETED"}
PERMISSIONS |= ALARMS
# What can talk to something outside, by class prefix (Java), C function (native) and name (web).
JAVA = re.compile(r"L(java/net/|javax/net/|java/nio/channels/|org/apache/http|android/net/|android/webkit/|android/bluetooth/|android/telephony/|"
                  r"android/nfc/|android/app/DownloadManager|android/location/|android/hardware/Camera|android/hardware/camera2|"
                  r"android/media/AudioRecord|java/lang/Runtime;|java/lang/ProcessBuilder|dalvik/system/)[\w/$]*;")
NATIVE = re.compile(r"^(socket|socketpair|connect|bind|listen|accept4?|send(to|msg|mmsg|file)?|recv(from|msg|mmsg)?|getaddrinfo|gethostby\w+|"
                    r"res_\w+|android_(get|set|net)\w*network\w*|ANetwork\w*|popen|system|exec\w+|posix_spawn\w*|fork|syscall|dlopen)$")
WEB = re.compile(r"\b(fetch\(|XMLHttpRequest|WebSocket|EventSource|sendBeacon|RTCPeerConnection|serviceWorker|importScripts|window\.open)")
KNOWN = [
    ("java", r"android/net/Uri(\$Builder)?;", "a file's address from the system picker, the app's own page names, and the content: names of a shared recording; not a connection"),
    ("java", r"android/webkit/", "Android's WebView, the garage's screen. Its engine can use a network; it is told not to (setBlockNetworkLoads) "
                                 "and everything but the app's own files is answered 404"),
    ("java", r"android/bluetooth/", "SDL's game controller code (HIDDevice*); it needs BLUETOOTH permissions, which this app does not have"),
    ("java", r"android/media/AudioRecord", "the recorder's microphone source, only with the Voice switch on and the microphone allowed. SDL has recording "
                                           "code too; the viewer never opens a recording device"),
    ("java", r"android/location/", "the recorder's GPS source, only with the Location switch on and the location allowed; the phone's own receiver, not a service"),
    ("libSDL3.so", r"dlopen", "SDL opens Android's own graphics and sound libraries"),
    ("libSDL3.so", r"syscall", "SDL reads its thread's number (gettid)"),
    ("web", r"store\.js: fetch\(", "sharing a garage between computers, in the calendar app the page comes from; no control leads to it here, and the WebView refuses it"),
    ("web", r"app\.js: fetch\(", "a desktop's restore of a SQLite file through a local host; not used in this app"),
    ("web", r"app\.js: serviceWorker", "a browser's offline copy; skipped in this app"),
]


def run(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True, text=True, errors="replace").stdout


def components(apk):
    """Every component: kind, name, exported (its own word, or None), has an intent filter, is the launcher."""
    out, stack, name_attr = [], [], re.compile(r'android:(\w+)\(0x[0-9a-f]+\)=(?:"([^"]*)"|(\S+))')
    for line in run(TOOLS / "aapt2", "dump", "xmltree", "--file", "AndroidManifest.xml", apk).splitlines():
        depth = len(line) - len(line.lstrip())
        if m := re.match(r"\s*E: ([\w-]+)", line):
            while stack and stack[-1][0] >= depth:
                stack.pop()
            item = {"kind": m[1], "attrs": {}, "filter": False, "words": []}
            stack.append((depth, item))
            if m[1] in ("activity", "activity-alias", "service", "receiver", "provider"):
                out.append(item)
            if m[1] == "intent-filter":
                for _, up in stack[:-1]:
                    up["filter"] = True
            if m[1] == "application":
                out.append(item)
        elif m := name_attr.search(line):
            stack[-1][1]["attrs"][m[1]] = m[2] if m[2] is not None else m[3]
            for _, up in stack[:-1]:
                up["words"].append(m[2] or "")
    return out


def check(apk):
    rows = []

    def ok(name, value):
        rows.append((name, bool(value)))

    perms = [line for line in run(TOOLS / "aapt2", "dump", "permissions", apk).splitlines() if not line.startswith("package:")]
    plain = [m[1] if (m := re.fullmatch(r"uses-permission: name='([\w.]+)'", line)) else line for line in perms]
    extra, short = sorted(set(plain) - PERMISSIONS), sorted(PERMISSIONS - set(plain))
    ok(f"exactly the recorder's {len(PERMISSIONS - ALARMS)} permissions and the alarms' {len(ALARMS)}, no INTERNET" + (": also " + ", ".join(extra) if extra else "") +
       (": missing " + ", ".join(short) if short else ""), len(plain) == len(PERMISSIONS) and not extra and not short)
    parts = components(apk)
    app = next(p for p in parts if p["kind"] == "application")["attrs"]
    parts = [p for p in parts if p["kind"] != "application"]
    open_ = [p for p in parts if p["attrs"].get("exported") == "true" or (p["filter"] and "exported" not in p["attrs"])]
    names = [p["attrs"]["name"] for p in open_]
    ok(f"of {len(parts)} components, the only exported one is the launcher: {', '.join(names) or 'none'}",
       len(open_) == 1 and "android.intent.category.LAUNCHER" in open_[0]["words"])
    ok("allowBackup false, extraction rules and backup rules set, no clear text",
       app.get("allowBackup") == "false" and "dataExtractionRules" in app and "fullBackupContent" in app and
       app.get("usesCleartextTraffic") == "false" and "networkSecurityConfig" in app)
    ok("not debuggable", app.get("debuggable") != "true")
    hits = {}
    with tempfile.TemporaryDirectory(prefix="garage-apk-") as t, zipfile.ZipFile(apk) as z:
        z.extractall(t)
        files = z.namelist()
        for dex in Path(t).glob("*.dex"):
            text = run(TOOLS / "dexdump", "-d", dex)
            for m in JAVA.finditer(text):
                hits.setdefault(("java", m[0][1:]), 0)
                hits["java", m[0][1:]] += 1
            ok("no local socket", "LocalServerSocket" not in text and "LocalSocket" not in text)
        for so in Path(t).rglob("*.so"):
            for s in run(NM, "-D", "--undefined-only", so).split():
                if NATIVE.match(s.split("@")[0]):
                    hits[so.name, s.split("@")[0]] = hits.get((so.name, s.split("@")[0]), 0) + 1
        for js in Path(t).glob("assets/web/*"):
            if js.suffix in (".js", ".html", ".css"):
                for m in WEB.finditer(js.read_text()):
                    key = ("web", js.name + ": " + m[1])
                    hits[key] = hits.get(key, 0) + 1
        rules = run(TOOLS / "aapt2", "dump", "xmltree", "--file", next(f for f in files if f.endswith("extraction_none.xml")), apk) \
            if any(f.endswith("extraction_none.xml") for f in files) else ""
    ok("the extraction rules exclude all nine kinds of data, for the cloud and for a new phone", rules.count("E: exclude") == 18 and "E: include" not in rules)
    ok("no database, tree or logger file ships inside", not [f for f in files if re.search(r"\.(db|sqlite3?|tree|vbo|dlog)$", f)])
    unknown, why = [], {}
    for (where, what), n in sorted(hits.items()):
        for k, (w, pat, reason) in enumerate(KNOWN):
            if w == where and re.match(pat, what):
                why.setdefault(k, []).append((what, n))
                break
        else:
            unknown.append(f"{where}: {what}")
    ok(f"network-capable code: {len(hits)} names, each explained" + ("; NOT EXPLAINED: " + ", ".join(unknown[:8]) if unknown else ""), not unknown)
    return rows, [(KNOWN[k], v) for k, v in sorted(why.items())]


def main(args):
    if args[:1] == ["--controls"]:
        missed = 0
        lib, bad = args[1], args[2:]
        seen = [s.split("@")[0] for s in run(NM, "-D", "--undefined-only", lib).split() if NATIVE.match(s.split("@")[0])]
        print(("caught" if {"socket", "connect"} <= set(seen) else "MISSED") + f" a native library that opens a connection: {', '.join(seen)}")
        missed += not {"socket", "connect"} <= set(seen)
        for item in bad:
            apk, want = item.split("=", 1)
            hit = [n for n, good in check(apk)[0] if not good and re.search(want, n)]
            print(f"caught {Path(apk).name}: FAIL {hit[0]}" if hit else f"MISSED {Path(apk).name}: nothing failed on {want}")
            missed += not hit
        print(f"apk_check controls: {1 + len(bad) - missed} of {1 + len(bad)} known-bad inputs caught")
        return 1 if missed else 0
    bad = 0
    for apk in args:
        rows, why = check(apk)
        for name, good in rows:
            print(("PASS " if good else "FAIL ") + name)
            bad += not good
        for (where, _, reason), found in why:
            print(f"  {where}: {len(found)} name{'s' * (len(found) > 1)} ({', '.join(w for w, _ in found[:3])}{', ...' if len(found) > 3 else ''}): {reason}")
        print(f"apk_check {Path(apk).name}: {sum(g for _, g in rows)} PASS, {sum(not g for _, g in rows)} FAIL")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]) if len(sys.argv) > 1 else __doc__)
