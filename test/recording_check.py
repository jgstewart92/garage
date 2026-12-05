#!/usr/bin/env python3
"""What the app does with the recorder's files, on this computer: the app's own Java (RecordingLog, RecordingFiles) on logs the
recorder wrote (../recorder/build/out, from `make -C ../recorder check`) and on two made-up ones, judged by a second reading
of the same files in Python. --mutants: each planted fault in the Java must fail its check.

data(FOLDER) gives garage_check.py the files and the Java's own answers, so the page is judged with them."""
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import wave

ROOT = Path(__file__).resolve().parents[1]
RECORDER = ROOT / "recorder"
JDK = Path(os.environ.get("JAVA_HOME") or "/nonexistent")
LIMIT = 4 << 20
MARKS = [12.5, 600.015, 600.02, 1999.995, 3599.0]


def java(name):
    return str(JDK / "bin" / name) if (JDK / "bin" / name).exists() else name


def build(out, change=None):
    src = out / "src"
    shutil.rmtree(out, ignore_errors=True)
    src.mkdir(parents=True)
    for p in (*(ROOT / "android/java/org/jste/garage" / n for n in ("RecordingLog.java", "RecordingFiles.java")), ROOT / "test/java/RecordingTest.java"):
        text = p.read_text()
        if change and change[0] == p.name:
            if text.count(change[1]) != 1:
                raise SystemExit(f"mutant does not apply to {p.name}: {change[1]}")
            text = text.replace(change[1], change[2])
        (src / p.name).write_text(text)
    subprocess.run([java("javac"), "--release", "8", "-Xlint:-options", "-nowarn", "-d", str(out / "classes"), *map(str, src.glob("*.java"))], check=True,
                   capture_output=True)
    return out / "classes"


def call(classes, *args):
    p = subprocess.run([java("java"), "-Xmx32m", "-cp", str(classes), "org.jste.garage.RecordingTest", *map(str, args)], capture_output=True, text=True, timeout=120)
    return p.stdout.strip() if p.returncode == 0 else "stopped: " + (p.stderr.strip().splitlines() or ["?"])[0]


def rows(text):
    """Header names and rows of a dlog, read the plain way; a last line without its end is not a row."""
    lines = text.split("\n")[:-1]
    body = [line for line in lines if line and not line.startswith("#")]
    return [line for line in lines if line.startswith("#")], body[0].split(","), [line.split(",") for line in body[1:]]


def facts(text):
    head, cols, data = rows(text)
    col = lambda n: next((k for k, c in enumerate(cols) if c.startswith(n + " [")), None)
    v, s, lost = col("voice_onset"), col("speed"), col("samples_lost")
    speeds = [float(r[s]) for r in data if r[s]] if s is not None else []
    losses = [float(r[lost]) for r in data if r[lost]]
    return {"markers": [float(r[0]) for r in data if v is not None and r[v] and float(r[v])], "rows": len(data), "top_speed_ms": max(speeds) if speeds else None,
            "lost": losses[-1] if losses else 0, "last_s": float(data[-1][0]) if data else 0, "ended": "# end" in head}


def report(path):
    """The recorder's report, NAME.rec.tsv: its lines of one name and one value, as text."""
    return dict(line.split("\t") for line in path.read_text().split("\n") if line.count("\t") == 1)


def start(text):
    """A dlog's own start time, from its "# start:" line."""
    return next(h[len("# start: "):] for h in rows(text)[0] if h.startswith("# start: "))


def long_log(path):
    """An hour at 200 Hz, acceleration and rotation, a fix a second with one 0.4 s off, the markers of MARKS and losses: 70 MB."""
    with open(path, "w") as o:
        o.write(f"# dlog 1.0.0\n# source: recorder 0.1.0 (made up)\n# state: SIMULATED\n# start: 2028-02-01T10:00:00.000-05:00\n# audio: {path.name[:-9]}.wav\n"
                "# audio_start: 0\n# rates: acceleration_x 200 Hz, acceleration_y 200 Hz, acceleration_z 200 Hz, rotation_x 200 Hz, rotation_y 200 Hz, "
                "rotation_z 200 Hz, latitude 1 Hz, longitude 1 Hz, speed 1 Hz\n"
                "time [s],acceleration_x [m/s^2],acceleration_y [m/s^2],acceleration_z [m/s^2],rotation_x [rad/s],rotation_y [rad/s],rotation_z [rad/s],"
                "latitude [deg],longitude [deg],speed [m/s],voice_onset [],samples_lost []\n")
        marks = {round(m * 200) for m in MARKS}
        out = []
        for i in range(3600 * 200):
            t = i / 200
            fix = f"{10 + t * 1e-5:.9g},-30.1234567,{20 + 15 * math.sin(t / 37):.9g}" if i % 200 == 0 else ",,"
            lost = str(i // 200000) if i % 200000 == 100 and i > 200000 else ""
            out.append(f"{t:.6f},{2 * math.sin(t):.9g},{2 * math.cos(t * 1.1):.9g},{9.80665 + 0.01 * math.sin(60 * t):.9g},,,,{fix},{1 if i in marks else ''},{lost}\n")
            out.append(f"{t + 0.0025:.6f},,,,{math.sin(3 * t):.9g},{math.cos(3 * t):.9g},0.0001234,,,,,\n")
            if len(out) > 20000:
                o.writelines(out)
                out.clear()
        o.writelines(out)
        o.write("# end\n")
    Path(str(path)[:-9] + ".rec.tsv").write_text(f"state\tstopped\nelapsed_s\t3600.000\nrows\t1440000\nlost\t3\nmarkers\t{len(MARKS)}\n")


def short_log(path):
    """40 s at 200 Hz with a fix a second, a 0.5 s gap in the sound and three markers, as the recorder writes them."""
    marks = {402, 3001, 7403}   # not on whole seconds
    with open(path, "w") as o:
        o.write(f"# dlog 1.0.0\n# source: recorder 0.1.0 (made up)\n# subject: test\n# state: SIMULATED\n# start: 2027-02-01T12:30:00.000-05:00\n# audio: {path.name[:-9]}.wav\n"
                "# audio_start: 0\n# rates: acceleration_x 200 Hz, acceleration_y 200 Hz, acceleration_z 200 Hz, latitude 1 Hz, longitude 1 Hz, speed 1 Hz\n"
                "time [s],acceleration_x [m/s^2],acceleration_y [m/s^2],acceleration_z [m/s^2],latitude [deg],longitude [deg],speed [m/s],voice_onset [],samples_lost []\n")
        for i in range(8001):
            t = i / 200
            o.write(f"{t:.6f},{0.1 * math.sin(t):.9g},{0.1 * math.cos(t):.9g},9.80665,,,,{1 if i in marks else ''},\n")
            if i % 200 == 100:
                o.write(f"{t + 0.001:.6f},,,,{10 + t * 1e-5:.9g},-30.123456789,{11 + 0.1 * math.sin(t):.9g},,\n")
        o.write("# end\n")
    base = str(path)[:-9]
    with wave.open(base + ".wav", "wb") as w:
        w.setnchannels(1), w.setsampwidth(2), w.setframerate(16000), w.writeframes(bytes(2 * 16000 * 40))
    Path(base + ".rec.tsv").write_text("state\tstopped\nelapsed_s\t40.012\nrows\t8041\nlost\t0\nmarkers\t3\naudio_s\t39.500\naudio_gaps\t1\naudio_gap_s\t0.500\n")


def data(folder):
    """The recordings of a phone: FOLDER/recordings, made once. example, gap and kill are the recorder's own output."""
    d = folder / "recordings"
    if d.exists():
        return d
    d.mkdir(parents=True)
    for src, name in ((RECORDER / "build/out", n) for n in ("example", "gap", "kill")):
        if not (src / (name + ".dlog.csv")).exists():
            raise SystemExit(f"recording_check: {src}/{name}.dlog.csv is missing: run make -C recorder check")
        for end in (".dlog.csv", ".wav", ".rec.tsv"):
            if (src / (name + end)).exists():
                shutil.copy(src / (name + end), d / (name + end))
    with open(d / "kill.dlog.csv", "a") as o:   # cut off inside a row, as a power loss leaves it
        o.write("9.005000,1.2,3")
    short_log(d / "synthetic.dlog.csv")
    long_log(d / "long.dlog.csv")
    return d


def check(classes, d, tmp):
    out = []

    def ok(name, value, detail=""):
        out.append((name, bool(value), detail))

    answers = {}
    for name in ("synthetic", "example", "gap", "kill", "long"):
        log, to = d / (name + ".dlog.csv"), tmp / (name + ".text")
        before = hashlib.sha256(log.read_bytes()).hexdigest()
        said = call(classes, "read", log, to)
        try:
            got = json.loads(said)
        except ValueError:
            ok(f"{name}: the log is read", False, said[:150])
            continue
        raw = log.read_text()
        answers[name] = (got, to.read_text(), raw)
        want = facts(raw)
        diff = [k for k in want if got[k] != want[k] and not (isinstance(want[k], float) and got[k] is not None and abs(got[k] - want[k]) < 1e-12)]
        ok(f"{name}: markers, length, top speed, losses and the end as a second reading finds them", not diff,
           f"{len(got['markers'])} markers, {got['rows']} rows, {got['last_s']} s" if not diff else ", ".join(f"{k} {got[k]} not {want[k]}" for k in diff)[:200])
        ok(f"{name}: the recording is not changed by it", hashlib.sha256(log.read_bytes()).hexdigest() == before)
    for name in ("synthetic", "example", "gap", "kill"):
        if name in answers:
            got, text, raw = answers[name]
            ok(f"{name}: a log under the limit goes in as it is" + (", without its cut-off row" if name == "kill" else ""),
               got["step_s"] == 0 and text == raw[:raw.rfind("\n") + 1] and len(text) <= LIMIT, f"{len(text)} bytes")
    if "long" in answers:
        got, text, raw = answers["long"]
        step = got["step_s"]
        head, cols, data_ = rows(text)
        head0, cols0, all_ = rows(raw)
        ok("long: over the limit it is thinned to fit", 0 < step <= 1 and LIMIT / 4 < len(text) <= LIMIT and cols == cols0, f"{len(raw)} bytes to {len(text)}, means over {step} s")
        ok("long: the planted markers are all in the thinned log, at their own times", facts(text)["markers"] == got["markers"] == MARKS)
        ok("long: the running count of losses is kept", [(r[0], r[11]) for r in data_ if r[11]] == [(r[0], r[11]) for r in all_ if r[11]] and got["lost"] == 3)
        ok("long: every fix is kept as it stands", [(r[0], r[7:10]) for r in data_ if r[7]] == [(r[0], r[7:10]) for r in all_ if r[7]])
        t = [float(r[0]) for r in data_]
        ok("long: whole rows, time never backwards, from start to end", all(len(r) == len(cols) for r in data_) and all(b >= a for a, b in zip(t, t[1:])) and
           t[0] < 1 and t[-1] > 3599 and text.startswith("# dlog 1.0.0\n") and text.endswith("\n# end\n"))
        bins = {}
        for r in all_:
            b = bins.setdefault(math.floor(float(r[0]) / step), [[] for _ in range(7)])
            if r[1] or r[4]:
                b[0].append(float(r[0]))
            for k in range(1, 7):
                if r[k]:
                    b[k].append(float(r[k]))
        means = [r for r in data_ if r[1] or r[4]]
        worst = 0.0
        for r, b in zip(means, (bins[k] for k in sorted(bins))):
            worst = max([worst, abs(float(r[0]) - sum(b[0]) / len(b[0])) / 10] + [abs(float(r[k]) - sum(b[k]) / len(b[k])) for k in range(1, 7)])
        ok("long: each motion value is the mean over its step, at the mean time", len(means) == len(bins) and worst < 2e-6, f"{len(means)} steps, worst {worst:.1e}")
        ok("long: the log says what was done to it, and its new rates", any(h.startswith("# note: thinned for the run from 1440000 rows") and "keeps every sample" in h for h in head) and
           any(h.startswith("# rates: ") and f"acceleration_x {1 / step:g} Hz" in h and "latitude 1 Hz" in h for h in head))
    for what, text, want in (("no dlog", "time,a\n1,2\n", "not a dlog"), ("time going backwards", "# dlog 1.0.0\ntime [s],a [m]\n1.0,2\n0.5,2\n", "backwards at row 2"),
                             ("a short row", "# dlog 1.0.0\ntime [s],a [m]\n1.0\n", "1 cells, not 2"), ("a word for a number", "# dlog 1.0.0\ntime [s],speed [m/s]\n1.0,x\n", "no number")):
        (tmp / "bad.csv").write_text(text)
        said = call(classes, "read", tmp / "bad.csv", tmp / "bad.out")
        ok(f"{what} is refused with its reason", said.startswith("refused: ") and want in said, said[:90])

    # the files
    f = tmp / "files"
    shutil.rmtree(f, ignore_errors=True)
    f.mkdir()
    for name in ("synthetic", "gap", "kill"):
        for p in d.glob(name + ".*"):
            shutil.copy(p, f / p.name)
    shutil.copy(d / "gap.wav", f / "gap.2.wav")
    (f / "half.dlog.csv.new").write_text("x")
    listed = {r["name"]: r for r in json.loads(call(classes, "list", f, "gap"))}
    s, k, rep = listed.get("synthetic", {}), listed.get("kill", {}), report(d / "synthetic.rec.tsv")
    ok("the list: names, lengths, markers, the one cut off; the running one is not in it", sorted(listed) == ["gap.2", "kill", "synthetic"] and
       (s["elapsed_s"], s["markers"], s["lost"], s["state"]) == (40.012, 3, 0, "stopped") and (k["state"], k["elapsed_s"], k["markers"]) == (None, round(((f / "kill.wav").stat().st_size - 44) / 32000, 3), None) and
       s["start"].startswith("2027-02-01T12:30:00.000") and s["log"] == (d / "synthetic.dlog.csv").stat().st_size and not (f / "half.dlog.csv.new").exists())
    whole = (f / "synthetic.dlog.csv").read_bytes()
    said = call(classes, "rename", f, "synthetic", "Run-3")
    new = (f / "Run-3.dlog.csv").read_bytes() if (f / "Run-3.dlog.csv").exists() else b""
    ok("rename takes all three files, and the log names its sound file", said == "ok" and not list(f.glob("synthetic.*")) and (f / "Run-3.wav").exists() and
       (f / "Run-3.rec.tsv").exists() and new == whole.replace(b"# audio: synthetic.wav\n", b"# audio: Run-3.wav\n") and new != whole, said)
    bad = [call(classes, "rename", f, *a) for a in (("Run-3", "kill", ""), ("Run-3", "../up", ""), ("Run-3", "", "x"), ("gone", "other", ""), ("gap", "other", "gap"))]
    ok("rename refuses a taken name, a path, no name, a missing recording and the running one", all(b.startswith("refused: ") for b in bad) and
       len(list(f.glob("kill.*"))) == 2 and (f / "gap.wav").exists() and not (tmp / "up.wav").exists(), " / ".join(bad)[:160])
    before = sorted(p.name for p in f.iterdir())
    bad = [call(classes, "remove", f, "gap", "gap"), call(classes, "remove", f, "../files/kill", "")]
    kept = sorted(p.name for p in f.iterdir()) == before
    said = call(classes, "remove", f, "gap", "")
    ok("delete takes one recording's files only, never the running one, never a path", all(b.startswith("refused: ") for b in bad) and kept and said == "ok" and
       sorted(set(before) - {p.name for p in f.iterdir()}) == ["gap.dlog.csv", "gap.rec.tsv", "gap.wav"])
    return out, answers


MUTANTS = [
    ("markers thinned away", "RecordingLog.java", "if (event(k)) keep = true;", "if (event(k)) keep = kept[k] < 0 && (kept[k] = 1) > 0;", "long: the planted markers"),
    ("markers counted in the thinned log", "RecordingLog.java", "number(b, from, to) != 0) markers.add(t);", "number(b, from, to) != 0) markers.add(Math.floor(t));", "synthetic: markers"),
    ("the limit not kept", "RecordingLog.java", "if (whole <= limit) {", "if (whole <= 100 * limit) {", "long:"),
    ("one sample for a mean", "RecordingLog.java", "sum[k] += number(b, at[k], at[k + 1] - 1);\n                    count[k]++;",
     "sum[k] = number(b, at[k], at[k + 1] - 1);\n                    count[k] = 1;", "long: each motion value"),
    ("a cut-off row kept", "RecordingLog.java", "r.text = new byte[(int) whole];", "r.text = new byte[(int) r.bytes];", "kill: a log under"),
    ("the old sound file named", "RecordingFiles.java", "out.write(is);", "out.write(was);", "rename takes all three"),
    ("the running one deleted", "RecordingFiles.java", "if (name.equals(live)) throw", "if (name == null) throw", "delete takes one"),
]


def main(args):
    bad = 0
    with tempfile.TemporaryDirectory(prefix="garage-rec-") as t:
        t = Path(t)
        d = data(t)
        results, _ = check(build(t / "build"), d, t)
        for name, good, detail in results:
            print(("PASS " if good else "FAIL ") + name + (f" ({detail})" if detail else ""), flush=True)
            bad += not good
        print(f"recording checks: {len(results) - bad} PASS, {bad} FAIL")
        if "--mutants" in args:
            caught = 0
            for name, file, old, new, want in MUTANTS:
                try:
                    broke = [n for n, good, _ in check(build(t / "mutant", (file, old, new)), d, t)[0] if not good]
                except (ValueError, KeyError, OSError) as e:
                    broke = [want + " (stopped: " + str(e)[:80] + ")"]
                hit = [b for b in broke if b.startswith(want)]
                caught += bool(hit)
                print(f"caught {name}: {hit[0]}" if hit else f"SURVIVED {name} (broke: {broke})", flush=True)
            print(f"recording mutants: {caught} of {len(MUTANTS)} caught")
            bad += len(MUTANTS) - caught
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
