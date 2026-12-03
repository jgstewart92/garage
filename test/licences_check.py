#!/usr/bin/env python3
"""licences_check.py: the texts the app shows under Licences (third_party/licences) are those of the code it has from others: in
third_party/, and for the C library in web/logger-engine.js in the installed packages wasi-libc and wasi-compiler-rt (skipped without them)."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
HERE = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "third_party/licences"
SDL, SQLITE, SYSTEM = ROOT / "third_party/SDL3-3.4.18", ROOT / "third_party/sqlite-3.54.1", Path("/usr/share/licenses")


def comment(path, start, end="*/"):
    """The first comment of a C file that holds START, without its frame."""
    t = path.read_text()
    a = t.rindex("/*", 0, t.index(start))
    lines = [line for line in t[a + 2:t.index(end, a)].split("\n")]
    stars = next((k for k, line in enumerate(lines) if k > 2 and line.startswith("*****")), len(lines))
    lines = [line.strip().lstrip("*").strip() if line.strip().startswith("*") else line.strip() for line in lines[:stars]]
    return "\n".join(line.strip("=* ") if set(line) <= set("=* ") else line for line in lines).strip() + "\n"


FROM = {
    "mpl-2.0.txt": (ROOT / "LICENSE", None),
    "sdl.txt": (SDL / "LICENSE.txt", None),
    "sdl-hidapi.txt": (SDL / "src/hidapi/LICENSE-bsd.txt", None),
    "sdl-yuv2rgb.txt": (SDL / "src/video/yuv2rgb/LICENSE", None),
    "sdl-libm.txt": (SDL / "src/libm/e_exp.c", "Sun Microsystems"),
    "sdl-imkstoucs.txt": (SDL / "src/events/imKStoUCS.c", "Permission is hereby granted"),
    "sqlite.txt": (SQLITE / "sqlite3.h", "The author disclaims copyright"),   # up to its line of stars: after it the file speaks of itself
    "adwaita-mono.txt": (ROOT / "third_party/adwaita-fonts/LICENSE", None),
    "wasi-libc.txt": (SYSTEM / "wasi-libc/LICENSE", None),
    "wasi-libc-mit.txt": (SYSTEM / "wasi-libc/LICENSE-MIT", None),
    "wasi-libc-apache.txt": (SYSTEM / "wasi-libc/LICENSE-APACHE", None),
    "wasi-libc-apache-llvm.txt": (SYSTEM / "wasi-libc/LICENSE-APACHE-LLVM", None),
    "compiler-rt.txt": (SYSTEM / "wasi-compiler-rt/LICENSE", None),
}


def main():
    named = [line.split("\t")[0] for line in (HERE / "list.tsv").read_text().split("\n") if line and not line.startswith("#")]
    bad = sorted(set(named) ^ set(FROM)) + sorted({p.name for p in HERE.glob("*.txt")} ^ set(named))
    same = 0
    for name, (path, start) in FROM.items():
        if not path.exists():
            print(f"SKIP {name}: {path} is not on this computer")
            continue
        if (HERE / name).read_text() == (comment(path, start) if start else path.read_text()):
            same += 1
        else:
            bad.append(name)
    print(f"licences: {same} of {len(FROM)} texts as in their sources" + ("; WRONG: " + ", ".join(bad) if bad else ""))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
