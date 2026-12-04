#!/usr/bin/env python3
"""Assemble the offline web distribution or the local, source-only Xcode kit."""
import argparse
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

ROOT = Path(__file__).resolve().parent
WEB = """index.html garage.css app.js store.js model.js can-log.js native-bridge.js
date-engine.js logger-engine.js logger.js manifest.webmanifest sw.js icon-192.png icon-512.png vehicle-template.csv""".split()
APPLE = """schema.sql embed.py store.c store.h backup.c server.c
can/capture.c can/capture.h can/capture_os.h can/frame.c can/frame.h
apple/Schedule.m apple/build.sh apple/verify.sh apple/testflow.js apple/README.md""".split()

def package(target):
    entries = {("web/" if target == "apple" else "")+name: "web/"+name for name in WEB}
    if target == "apple":
        entries.update({name:name for name in APPLE})
    dest = ROOT/"build"/target/("Schedule-Apple-source.zip" if target == "apple" else "Schedule-Web.zip")
    dest.parent.mkdir(parents=True, exist_ok=True)
    pending = dest.with_suffix(".partial")
    with ZipFile(pending,"w",compression=ZIP_DEFLATED) as archive:
        for arc,local in sorted(entries.items()):
            src = ROOT/local
            if not src.is_file(): raise ValueError(f"Missing source file {local}")
            record = ZipInfo(arc,(2026,1,1,0,0,0))
            record.external_attr = (0o100755 if arc.endswith(".sh") else 0o100644)<<16
            archive.writestr(record,src.read_bytes(),compress_type=ZIP_DEFLATED)
    with ZipFile(pending) as archive:
        if set(archive.namelist()) != set(entries) or archive.testzip(): raise ValueError("Incomplete archive")
    pending.replace(dest)
    print(dest)

if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target",choices=["web"]+(["apple"] if (ROOT/"apple").is_dir() else []))
    package(parser.parse_args().target)
