"use strict";
// GPS-logger files on a run: logger-engine.js (vbo2dlog as WebAssembly) converts VBO/CSV to dlog;
// this reads that dlog for a run summary, finds the CAN offset and writes the run's combined dlog. Values stay SI.
window.GarageLogger = (() => {
  const G0 = 9.80665; // standard gravity, m/s^2
  const MPH_PER_MS = 1 / 0.44704, FT_PER_M = 1 / 0.3048;
  const CAP_BYTES = 20 * 1024 * 1024; // 20 MB a file: the whole file is held in memory
  const CHUNK_CHARS = 256 * 1024; // stored in pieces: Android's cursor window holds 2 MB a row
  const LAT = ["lateral_accel", "lateral_acc", "gforcey"], LONG = ["longitudinal_accel", "longitudinal_acc", "gforcex"];

  function parse(text) {
    const lines = String(text).split("\n"), head = [];
    if (!/^# dlog 1\./.test(lines[0] || "")) throw Error("Not a dlog file.");
    let i = 1;
    for (; i < lines.length && lines[i].startsWith("#"); i++) {
      const m = /^# ([a-z_]+): (.*)$/.exec(lines[i]);
      if (m) head.push([m[1], m[2]]);
    }
    const cols = (lines[i++] || "").split(",").map((h) => {
      const m = /^(.*) \[(.*)\]$/.exec(h);
      return m ? { name: m[1], unit: m[2] } : { name: h, unit: "" };
    });
    if (cols[0]?.name !== "time" || cols[0].unit !== "s") throw Error("A dlog file starts with time [s].");
    const raw = [], values = cols.map(() => []);
    for (; i < lines.length; i++) {
      const line = lines[i];
      if (!line || line.startsWith("#")) continue;
      const cells = line.split(",");
      if (cells.length !== cols.length) throw Error("dlog row " + (raw.length + 1) + " has the wrong column count.");
      cells.forEach((c, k) => values[k].push(c === "" ? null : Number(c)));
      raw.push(line);
    }
    const t = values[0];
    for (let k = 1; k < t.length; k++) {
      if (t[k] === null || t[k] < t[k - 1]) throw Error("dlog time goes backwards at row " + (k + 1) + ".");
    }
    const first = (key) => head.find(([k]) => k === key)?.[1] ?? null;
    return { head, cols, values, raw, start: first("start"), source: first("source") };
  }
  const column = (d, names, unit) => {
    for (const n of names) {
      const k = d.cols.findIndex((c) => c.name === n && c.unit === unit);
      if (k >= 0) return d.values[k];
    }
    return null;
  };
  const peak = (v) => {
    const xs = (v || []).filter((x) => x !== null && Number.isFinite(x));
    return xs.length ? Math.max(...xs.map(Math.abs)) : null;
  };
  // Run summary in SI: s, m, m/s, m/s^2. A channel the logger lacks stays null.
  function summary(d) {
    const t = d.values[0], dist = column(d, ["distance"], "m"), speed = column(d, ["speed"], "m/s");
    const lastDist = dist ? [...dist].reverse().find((x) => x !== null) ?? null : null;
    const tops = (speed || []).filter((x) => x !== null);
    return {
      rows: t.length,
      duration_s: t.length ? t[t.length - 1] - t[0] : null,
      distance_m: lastDist,
      top_speed_ms: tops.length ? Math.max(...tops) : null,
      peak_lat_ms2: peak(column(d, LAT, "m/s^2")),
      peak_long_ms2: peak(column(d, LONG, "m/s^2")),
      start: d.start,
    };
  }
  const show = {
    mph: (ms) => ms === null || ms === undefined ? null : ms * MPH_PER_MS,
    ft: (m) => m === null || m === undefined ? null : m * FT_PER_M,
    g: (a) => a === null || a === undefined ? null : a / G0,
  };
  function refuseSize(name, size) {
    if (size > CAP_BYTES) {
      throw Error("Refused: " + name + " is " + (size / 1048576).toFixed(1) + " MB; the limit is 20 MB.");
    }
  }
  // Refuses with the reason: over the cap, or what the reader said.
  async function load(name, bytes, engine = window.scheduleLogger) {
    refuseSize(name, bytes.length);
    let text;
    try {
      text = await engine.convert(name, bytes);
    } catch (e) {
      throw Error("Refused: " + e.message);
    }
    const d = parse(text);
    return { text, dlog: d, summary: summary(d) };
  }
  // Seconds to add to a CAN frame's time since the capture's first frame to put it on the logger's clock
  // (time 0 = the logger's first sample). null when either wall time is unknown.
  function autoOffset(loggerStart, captureStarted) {
    const a = Date.parse(loggerStart || ""), b = Date.parse(captureStarted || "");
    if (!Number.isFinite(a) || !Number.isFinite(b)) return null;
    return Math.round(b - a) / 1000;
  }
  const ns = (ts) => {
    const [s, f = ""] = String(ts).split(".");
    const neg = s.startsWith("-");
    const v = BigInt(s) * 1000000000n + (neg ? -1n : 1n) * BigInt((f + "000000000").slice(0, 9));
    return v;
  };
  // One dlog for the run: the logger's rows and channels, plus CAN frames counted per id per row (frames from this
  // row's time to the next row's), empty outside the capture's span, plus voice_onset when the run has markers and the
  // log does not carry the channel itself (a recording from the Garage app does).
  function exportRun(text, frames = [], offset = 0, markers = [], captureName = "") {
    const d = parse(text), t = d.values[0];
    const cf = frames.filter((f) => !Object.hasOwn(f, "kind") && typeof f.ts === "string");
    const extra = [], cells = t.map(() => []);
    let dropped = 0;
    const rowOf = (x) => {
      if (!t.length || x < t[0] || x > t[t.length - 1]) return -1;
      let lo = 0, hi = t.length - 1;
      while (lo < hi) {
        const mid = (lo + hi + 1) >> 1;
        if (t[mid] <= x) lo = mid;
        else hi = mid - 1;
      }
      return lo;
    };
    if (cf.length) {
      const t0 = ns(cf[0].ts), at = cf.map((f) => Number(ns(f.ts) - t0) / 1e9 + offset);
      const lo = Math.min(...at), hi = Math.max(...at);
      const ids = [...new Set(cf.map((f) => f.id))].sort((a, b) => a - b);
      const counts = new Map(ids.map((id) => [id, t.map(() => 0)]));
      cf.forEach((f, k) => {
        const r = rowOf(at[k]);
        if (r < 0) dropped++;
        else counts.get(f.id)[r]++;
      });
      for (const id of ids) {
        extra.push("can_frames_id_" + id.toString(16) + " []");
        counts.get(id).forEach((n, r) => {
          const next = r + 1 < t.length ? t[r + 1] : t[r];
          cells[r].push(next >= lo && t[r] <= hi ? String(n) : "");
        });
      }
    }
    if (markers.length && !d.cols.some((c) => c.name === "voice_onset")) {
      extra.push("voice_onset []");
      const on = new Set(markers.map(rowOf).filter((r) => r >= 0));
      t.forEach((_, r) => cells[r].push(on.has(r) ? "1" : ""));
    }
    const head = ["# dlog 1.0.0", ...d.head.map(([k, v]) => "# " + k + ": " + v)];
    if (cf.length) {
      head.push(
        "# note: CAN capture " + (captureName || "") + " placed on the logger's clock with offset " + offset.toFixed(3) +
          " s (frame time since the capture's first frame + offset); can_frames_id_* count frames from a row to the next" +
          "; empty = outside the capture" + (dropped ? "; " + dropped + " frames fall outside the logger's rows" : ""),
      );
    }
    head.push("# note: run export");
    const header = [d.cols.map((c) => c.name + " [" + c.unit + "]").join(","), ...extra].join(",");
    const body = d.raw.map((line, r) => [line, ...cells[r]].join(","));
    return [...head, header, ...body, "# end", ""].join("\n");
  }
  function chunks(text) {
    const out = [];
    for (let i = 0; i < text.length; i += CHUNK_CHARS) out.push(text.slice(i, i + CHUNK_CHARS));
    return out.length ? out : [""];
  }
  return { G0, CAP_BYTES, CHUNK_CHARS, parse, summary, show, refuseSize, load, autoOffset, exportRun, chunks };
})();
