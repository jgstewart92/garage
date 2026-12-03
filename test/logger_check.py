#!/usr/bin/env python3
"""GPS-logger import in headless Firefox: the WebAssembly reader against the same source built for this computer (`make -C ../logger`) on
the fixtures, refusals with their reason, the CAN offset and the run export. --mutants proves each check fails on its mutant."""
import base64
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from browser import Firefox

ROOT = Path(__file__).resolve().parents[1]
WEB = ROOT / "web"
V2D = ROOT / "logger"
CLI = V2D / "build/vbo2dlog"
ENGINE = (WEB / "logger-engine.js").read_text()
LOGGER = (WEB / "logger.js").read_text()
G0, MPH, FT = 9.80665, 1 / 0.44704, 1 / 0.3048
LAT = ["lateral_accel", "lateral_acc", "gforcey"]
LONG = ["longitudinal_accel", "longitudinal_acc", "gforcex"]


def cli(path, tmp):
    out = Path(tmp) / (path.name + ".dlog.csv")
    p = subprocess.run([str(CLI), str(path), str(out)], capture_output=True, text=True, timeout=30)
    if p.returncode:
        prefix = "vbo2dlog: " + str(path) + ": "
        err = p.stderr.strip()
        return None, err[len(prefix):] if err.startswith(prefix) else err
    return out.read_text(), None


def summary(text):
    """Independent of the app: mph, ft and G straight from the CLI's dlog."""
    rows = [l for l in text.split("\n") if l and not l.startswith("#")]
    head = [h.rsplit(" [", 1) for h in rows[0].split(",")]
    cols = {n: (i, u.rstrip("]")) for i, (n, u) in enumerate(head)}
    data = [r.split(",") for r in rows[1:]]
    def col(names, unit):
        for n in names:
            if n in cols and cols[n][1] == unit:
                return [float(r[cols[n][0]]) for r in data if r[cols[n][0]] != ""]
        return None
    t, dist, speed = col(["time"], "s"), col(["distance"], "m"), col(["speed"], "m/s")
    peak = lambda v: max(map(abs, v)) if v else None
    lat, lon = col(LAT, "m/s^2"), col(LONG, "m/s^2")
    return {"duration": t[-1] - t[0], "ft": dist[-1] * FT if dist else None, "mph": max(speed) * MPH if speed else None,
            "lat": peak(lat) / G0 if lat else None, "long": peak(lon) / G0 if lon else None}


def close(a, b):
    return (a is None and b is None) or (a is not None and b is not None and abs(a - b) <= 1e-9 * max(1, abs(b)))


CHECKS = r"""
const L=GarageLogger,out=[],ok=(n,v)=>out.push([n,!!v]),files=__files;
const sums=[],texts=[],refusals=[];
for(const f of files){
  const bytes=Uint8Array.from(atob(f.b64),c=>c.charCodeAt(0));
  try{const g=await L.load(f.name,bytes);texts.push([f.name,g.text]);
    const s=g.summary;sums.push([f.name,{duration:s.duration_s,ft:L.show.ft(s.distance_m),mph:L.show.mph(s.top_speed_ms),lat:L.show.g(s.peak_lat_ms2),long:L.show.g(s.peak_long_ms2)}]);}
  catch(e){refusals.push([f.name,String(e.message)]);}
}
let big=null;try{await L.load('huge.vbo',new Uint8Array(20*1024*1024+1),{convert:async()=>{throw Error('reader must not run')}});}catch(e){big=e.message;}
ok('a file over the 20 MB cap is refused with its size',big!==null&&/^Refused: huge\.vbo is 20\.0 MB; the limit is 20 MB\.$/.test(big));
ok('offset from GPS UTC vs the capture wall clock (planted 2.37 s)',L.autoOffset('2028-01-01T00:00:00.000+00:00','2028-01-01T00:00:02.370Z')===2.37&&
  L.autoOffset('','2028-01-01T00:00:02.370Z')===null&&L.autoOffset('2028-01-01T00:00:05.000+00:00','2028-01-01T00:00:02.370Z')===-2.63);
const dl='# dlog 1.0.0\n# start: 2028-01-01T00:00:00.000+00:00\ntime [s],distance [m],speed [m/s]\n'+
  Array.from({length:10},(_,i)=>i+','+(i*10)+','+(i===6?'':'10')).join('\n')+'\n# end\n';
const fr=(d,id)=>({ts:String(1800000000+Math.floor(d))+'.'+String(Math.round((d-Math.floor(d))*1e9)).padStart(9,'0'),clock:'kernel',id,ext:false,fd:false,rtr:false,err:false,flags:0,dlc:0,len:0,data:''});
const frames=[fr(0,0x100),fr(0.2,0x7ff),fr(0.5,0x100),fr(0.999999999,0x100),{ts:'1800000001.200000000',kind:'dropped',count:1},fr(1.6,0x100)];
const own=L.exportRun('# dlog 1.0.0\ntime [s],voice_onset []\n1,\n2,1\n# end\n',[],0,[1.5]).split('\n');
ok('a log with its own voice_onset gets no second one on export',own[own.length-5]==='time [s],voice_onset []'&&own[own.length-3]==='2,1');
const exported=L.exportRun(dl,frames,2.37,[5.2],'planted');
return {out,sums,texts,refusals,exported};
"""

MUTANTS = {
    "voice_onset twice": (' && !d.cols.some((c) => c.name === "voice_onset")', "", "second one on export"),
    "offset sign flipped": ("Math.round(b - a)", "Math.round(a - b)", "offset"),
    "summary using km/h": ("MPH_PER_MS = 1 / 0.44704", "MPH_PER_MS = 3.6", "summary"),
    "refusal swallowed": ('throw Error("Refused: " + e.message);', "return null;", "refused"),
    "CAN not shifted": ("/ 1e9 + offset)", "/ 1e9)", "export"),
}


def evaluate(f, logger, inputs, tmp, verbose):
    f.js("delete window.GarageLogger;delete window.scheduleLogger;" + ENGINE + ";" + logger + ";await window.scheduleLogger.ready")
    r = f.js("const __files=" + json.dumps(inputs) + ";" + CHECKS)
    results = list(r["out"])
    sums, texts, refusals = dict(r["sums"]), dict(r["texts"]), dict(r["refusals"])
    same_text, same_sum, same_refusal, detail = True, True, True, []
    for item in inputs:
        want_text, want_err = cli(Path(item["path"]), tmp)
        name = item["name"]
        if want_err is None:
            if texts.get(name) != want_text:
                same_text = False; detail.append("text " + name)
            got, want = sums.get(name), summary(want_text)
            if not got or not all(close(got[k], want[k]) for k in want):
                same_sum = False; detail.append(f"summary {name}: {got} vs {want}")
            elif verbose:
                print(f"  {name}: {want['duration']:.2f} s, {want['ft'] if want['ft'] is None else round(want['ft'])} ft, "
                      f"{want['mph'] if want['mph'] is None else round(want['mph'], 1)} mph (app = CLI)")
        elif refusals.get(name) != "Refused: " + want_err:
            same_refusal = False; detail.append(f"refusal {name}: {refusals.get(name)!r} vs {want_err!r}")
    results.append(["WebAssembly reader writes the same dlog as vbo2dlog's CLI on every accepted file", same_text])
    results.append(["run summary (mph, ft, G) matches the CLI's dlog on the fixtures", same_sum])
    results.append(["refused files show the reader's reason", same_refusal and len(refusals) > 0])
    lines = r["exported"].split("\n")
    body = [l for l in lines if l and not l.startswith("#")]
    head = body[0].split(",")
    rows = [x.split(",") for x in body[1:]]
    t = [float(x[0]) for x in rows]
    k100, k7ff, kv, ks = head.index("can_frames_id_100 []"), head.index("can_frames_id_7ff []"), head.index("voice_onset []"), head.index("speed [m/s]")
    want100 = ["", "", "2", "2", "", "", "", "", "", ""]
    results.append(["exported dlog parses: time [s] first, time non-decreasing, empty = missing, CAN shifted by the offset",
                    lines[0] == "# dlog 1.0.0" and head[0] == "time [s]" and all(b >= a for a, b in zip(t, t[1:]))
                    and all(len(x) == len(head) for x in rows) and [x[k100] for x in rows] == want100
                    and [x[k7ff] for x in rows] == ["", "", "1", "0", "", "", "", "", "", ""]
                    and rows[6][ks] == "" and [x[kv] for x in rows] == [""] * 5 + ["1"] + [""] * 4])
    if detail and verbose:
        print("  " + "\n  ".join(detail))
    return results


def main():
    names = sorted((V2D / "fixtures").iterdir())
    inputs = [{"name": p.name, "path": str(p), "b64": base64.b64encode(p.read_bytes()).decode()} for p in names]
    with tempfile.TemporaryDirectory(prefix="garage-logger-") as tmp:
        (Path(tmp) / "profile").mkdir()
        f = Firefox(Path(tmp) / "profile")
        try:
            f.call("WebDriver:Navigate", {"url": "about:blank"})
            results = evaluate(f, LOGGER, inputs, tmp, True)
            for name, passed in results:
                print(("PASS " if passed else "FAIL ") + name, flush=True)
            if not all(p for _, p in results):
                return 1
            if "--mutants" in sys.argv:
                for mutant, (old, new, want) in MUTANTS.items():
                    if LOGGER.count(old) != 1:
                        print(f"mutant {mutant} changed nothing", file=sys.stderr)
                        return 1
                    try:
                        failed = [n for n, p in evaluate(f, LOGGER.replace(old, new), inputs, tmp, False) if not p]
                    except Exception as e:
                        failed = ["raised " + str(e)[:120]]
                    if not any(want in n for n in failed):
                        print(f"mutant {mutant} survived (failed: {failed})", file=sys.stderr)
                        return 1
                    print(f"caught {mutant}: FAIL {json.dumps(failed)}", flush=True)
            print(f"PASS {len(results)} logger checks on {len(inputs)} files" +
                  (f", {len(MUTANTS)} mutants caught" if "--mutants" in sys.argv else ""))
            return 0
        finally:
            f.stop()


if __name__ == "__main__":
    sys.exit(main())
