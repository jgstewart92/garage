#!/usr/bin/env python3
"""pack.py OUT.apk LINKED.apk CLASSES.dex LIBDIR: one unsigned APK whose bytes depend on its contents only.

Entries in name order, one fixed time, no extra fields; native libraries and the resource table stored, the rest deflated."""
from pathlib import Path
import sys
import zipfile

out, linked, dex, libs = map(Path, sys.argv[1:])
files = {}
with zipfile.ZipFile(linked) as z:
    for i in z.infolist():
        files[i.filename] = z.read(i)
files["classes.dex"] = dex.read_bytes()
for p in libs.rglob("*.so"):
    files["lib/" + p.relative_to(libs).as_posix()] = p.read_bytes()
with zipfile.ZipFile(out, "w") as z:
    for name in sorted(files, key=lambda n: (n != "AndroidManifest.xml", n)):
        i = zipfile.ZipInfo(name, (1981, 1, 1, 1, 1, 2))
        i.create_system = 0
        stored = name.endswith((".so", ".arsc", ".png"))
        z.writestr(i, files[name], zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED, 9)
