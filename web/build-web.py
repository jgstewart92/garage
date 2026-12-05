#!/usr/bin/env python3
"""build-web.py OUT: the app's pages, as they go into the APK: the files of this folder after downlevel.py, with the guide's
pages (../guide/pages) in guide-data.js, the licence texts (../third_party/licences) in licences.js and the version (../VERSION) in index.html."""
import json
from pathlib import Path
import sys

sys.dont_write_bytecode = True
import downlevel

HERE = Path(__file__).resolve().parent
NAMES = ["native-bridge.js", "date-engine.js", "model.js", "store.js", "can-log.js", "logger-engine.js", "logger.js", "app.js", "garage.css",
         "enginecheck.js", "compat.js", "guide.js", "record.js", "today.js", "tables.js", "garage.js", "garage-app.css", "index.html"]


def main(out):
    out.mkdir(parents=True)
    version = (HERE.parent / "VERSION").read_text().strip()
    pages = [{"file": p.name, "md": p.read_text()} for p in sorted((HERE.parent / "guide/pages").glob("*.md"))]
    if not pages:
        raise SystemExit("build-web: no guide pages")
    files = {n: (HERE / n).read_text() for n in NAMES}
    files["index.html"] = files["index.html"].replace("@VERSION@", version)
    texts = HERE.parent / "third_party/licences"
    rows = [line.split("\t") for line in (texts / "list.tsv").read_text().split("\n") if line and not line.startswith("#")]
    files["licences.js"] = '"use strict";\nwindow.garageLicences = ' + json.dumps(
        [{"name": n, "use": u, "text": (texts / f).read_text()} for f, n, u in rows], ensure_ascii=True, indent=0) + ";\n"
    files["guide-data.js"] = '"use strict";\nwindow.garageGuide = ' + json.dumps({"pages": pages}, ensure_ascii=True, indent=0) + ";\n"
    for name, text in files.items():
        if name.endswith(".js") and name not in ("guide-data.js", "licences.js"):
            downlevel.count[0] = 0
            text = downlevel.convert(text)
            if left := downlevel.leftovers(text):
                raise SystemExit(f"build-web: {name} still has newer syntax: {left[:5]}")
        (out / name).write_text(text)
    print(f"build-web: {len(files)} files, {len(pages)} guide pages")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    main(Path(sys.argv[1]))
