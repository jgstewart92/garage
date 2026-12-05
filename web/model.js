"use strict";
// Written for WebViews from Chromium 83 on; downlevel.py takes it further back.
if (!Object.hasOwn) {
  Object.defineProperty(Object, "hasOwn", {
    value: (obj, key) => Object.prototype.hasOwnProperty.call(obj, key),
  });
}
if (typeof Element !== "undefined" && !Element.prototype.replaceChildren) {
  Element.prototype.replaceChildren = function (...nodes) {
    while (this.firstChild) this.removeChild(this.firstChild);
    this.append(...nodes);
  };
}
window.GarageModel = (() => {
  const types = new Set([
    "vehicle",
    "spec",
    "service",
    "task",
    "job",
    "part",
    "stock",
    "reading",
    "capture",
    "chunk",
    "note",
    "event",
    "setup",
    "tire_set",
    "logger",
    "logchunk",
  ]);
  const present = (value) => value !== null && value !== undefined && value !== "";
  const numeric = (value) => present(value) && Number.isFinite(Number(value));
  const day = (value) => {
    if (typeof value !== "string" || !/^\d{4}-\d{2}-\d{2}$/.test(value)) return false;
    const date = new Date(value + "T12:00:00Z");
    return Number.isFinite(date.getTime()) && date.toISOString().slice(0, 10) === value;
  };
  const today = () => {
    const d = new Date();
    return [d.getFullYear(), String(d.getMonth() + 1).padStart(2, "0"), String(d.getDate()).padStart(2, "0")]
      .join("-");
  };
  function addMonths(date, months) {
    if (!day(date) || !Number.isInteger(Number(months)) || Number(months) <= 0) return "";
    if (window.scheduleNextDate) {
      const stamp = window.scheduleNextDate(Number(date.split("-").join("")), Number(months));
      if (!stamp) return "";
      const value = String(stamp).padStart(8, "0");
      return value.slice(0, 4) + "-" + value.slice(4, 6) + "-" + value.slice(6, 8);
    }
    const d = new Date(date + "T12:00:00Z"), n = d.getUTCDate();
    d.setUTCDate(1);
    d.setUTCMonth(d.getUTCMonth() + Number(months));
    const end = new Date(d);
    end.setUTCMonth(end.getUTCMonth() + 1, 0);
    d.setUTCDate(Math.min(n, end.getUTCDate()));
    return d.toISOString().slice(0, 10);
  }
  function uid() {
    const bytes = crypto.getRandomValues(new Uint8Array(16));
    bytes[6] = (bytes[6] & 15) | 64;
    bytes[8] = (bytes[8] & 63) | 128;
    return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
  }
  const cmp = (a, b) => (a > b) - (a < b);
  function canonical(value) {
    if (Array.isArray(value)) return "[" + value.map(canonical).join(",") + "]";
    if (value && typeof value === "object") {
      return "{" + Object.keys(value).sort().map((k) =>
        JSON.stringify(k) + ":" + canonical(value[k])
      ).join(",") + "}";
    }
    return JSON.stringify(value);
  }
  function validate(op) {
    if (
      !op || ![op.id, op.key, op.type].every((v) => typeof v === "string" && v.length > 0) ||
      typeof op.parent !== "string" || !op.body || typeof op.body !== "object" || Array.isArray(op.body)
    ) throw Error("Invalid garage record.");
    if (op.id === op.parent) throw Error("A record cannot revise itself.");
    if (
      Object.hasOwn(op.body, "_resolves") &&
      (!Array.isArray(op.body._resolves) ||
        !op.body._resolves.every((v) => typeof v === "string" && v.length > 0 && v !== op.id))
    ) throw Error("Invalid conflict resolution.");
    return { id: op.id, type: op.type, key: op.key, parent: op.parent, body: op.body };
  }
  function project(ops) {
    const by = new Map(), grouped = new Map(), conflicts = [];
    for (const op of ops) {
      const k = JSON.stringify([op.type, op.key]);
      if (!grouped.has(k)) grouped.set(k, []);
      grouped.get(k).push(op);
    }
    for (const group of grouped.values()) {
      const names = new Set(group.map((o) => o.id)), past = new Set();
      for (const op of group) {
        for (const id of [op.parent, ...(op.body._resolves || [])]) if (names.has(id)) past.add(id);
      }
      const leaves = group.filter((o) => !past.has(o.id)).sort((a, b) => cmp(b.id, a.id));
      if (!leaves.length) throw Error("Invalid record revision cycle.");
      const op = leaves[0];
      if (!by.has(op.type)) by.set(op.type, new Map());
      by.get(op.type).set(op.key, op);
      if (leaves.length > 1) conflicts.push({ type: op.type, key: op.key, heads: leaves });
    }
    function all(type) {
      return [...(by.get(type) || new Map()).values()].filter((o) => !o.body.deleted);
    }
    function get(type, key) {
      const o = by.get(type)?.get(key);
      return o && !o.body.deleted ? o : null;
    }
    return { all, get, conflicts, types: [...by.keys()] };
  }
  const segment = (value) => String(value || "original");
  function latestReading(p, vehicle) {
    const car = p.get("vehicle", vehicle)?.body || {};
    const candidates = [
      ...p.all("reading").filter((o) => o.body.vehicle === vehicle).map((o) => ({
        date: o.body.date,
        miles: o.body.miles,
        segment: segment(o.body.segment),
        source: o.body.note || "Odometer reading",
        id: o.id,
        reading: true,
      })),
      ...p.all("service").filter((o) => o.body.vehicle === vehicle && o.body.status === "done").map((o) => ({
        date: o.body.date,
        miles: o.body.odometer,
        segment: segment(o.body.segment),
        source: o.body.work,
        id: o.id,
        reading: false,
      })),
    ].filter((r) => numeric(r.miles) && day(r.date));
    candidates.sort((a, b) =>
      cmp(b.date, a.date) || Number(b.reading) - Number(a.reading) || Number(b.miles) - Number(a.miles) ||
      cmp(b.id, a.id)
    );
    const active = car.segment || candidates[0]?.segment || "original";
    return { segment: active, reading: candidates.find((r) => r.segment === active) || null };
  }
  function deadlines(p, vehicle, asOf = today()) {
    const { segment: current, reading } = latestReading(p, vehicle);
    const services = p.all("service").filter((o) =>
      o.body.vehicle === vehicle && o.body.status === "done" && day(o.body.date)
    ).sort((a, b) =>
      cmp(b.body.date, a.body.date) || Number(b.body.odometer || 0) - Number(a.body.odometer || 0) ||
      cmp(b.id, a.id)
    );
    const rows = [];
    const events = p.all("event").filter((o) => o.body.vehicle === vehicle && day(o.body.date));
    // Use since a basis date: events strictly after it, and their runs. Unknown basis = unknown count.
    const usedSince = (basis) => {
      if (!day(basis)) return { events: null, runs: null };
      const after = events.filter((o) => o.body.date > basis);
      return {
        events: after.length,
        runs: after.reduce((n, o) => n + (Array.isArray(o.body.runs) ? o.body.runs.length : 0), 0),
      };
    };
    for (const task of p.all("task").filter((o) => o.body.vehicle === vehicle)) {
      const t = task.body, last = services.find((o) => o.body.task === task.key), s = last?.body;
      const byTime = numeric(t.months) && Number(t.months) > 0,
        byDistance = numeric(t.miles) && Number(t.miles) > 0;
      // Heat cycles on the car's parts: one per event, counted like events.
      const useLimits = [["runs", "runs"], ["events", "events"], ["heat_cycles", "events"]]
        .filter(([k]) => numeric(t[k]) && Number(t[k]) > 0);
      if (
        last && !byTime && !byDistance && !useLimits.length &&
        (day(t.firstDate) || numeric(t.firstMiles) || t.once === true)
      ) {
        continue;
      }
      const used = usedSince(last ? s.date : t.baselineDate);
      const use = useLimits.map(([k, counter]) => ({
        kind: k,
        every: Number(t[k]),
        count: used[counter],
        due: used[counter] !== null && used[counter] >= Number(t[k]),
      }));
      let date = "", miles = null;
      const dateBasis = s?.date || t.baselineDate,
        miBasis = last ? s.odometer : t.baselineMiles,
        seg = segment(last ? s.segment : t.segment);
      if (!last && day(t.firstDate)) date = t.firstDate;
      else if (byTime && day(dateBasis)) date = addMonths(dateBasis, t.months);
      if (!last && numeric(t.firstMiles)) miles = Number(t.firstMiles);
      else if (byDistance && numeric(miBasis)) miles = Number(miBasis) + Number(t.miles);
      const comparable = seg === current && !!reading,
        mileageDue = miles !== null && comparable && reading.miles >= miles;
      const dueBy = [
        ...(date && asOf >= date ? ["date"] : []),
        ...(mileageDue ? ["miles"] : []),
        ...use.filter((u) => u.due).map((u) => u.kind),
      ];
      const status = dueBy.length
        ? "Due"
        : (date || (miles !== null && comparable) || use.some((u) => u.count !== null) ? "Upcoming" : "Needs baseline");
      rows.push({ task, last, date, miles, seg, current, reading, comparable, status, dateBasis, miBasis, use, dueBy });
    }
    return rows.sort((a, b) =>
      ["Due", "Upcoming", "Needs baseline"].indexOf(a.status) -
        ["Due", "Upcoming", "Needs baseline"].indexOf(b.status) ||
      cmp(a.date || "9999", b.date || "9999") || (a.miles ?? Infinity) - (b.miles ?? Infinity) ||
      cmp(a.task.body.name, b.task.body.name)
    );
  }
  function balance(p, key) {
    const moves = p.all("stock").filter((o) => o.body.part === key && numeric(o.body.qty));
    let used = 0;
    for (const op of p.all("service")) {
      if (op.body.status === "done") {
        for (const line of (op.body.parts || [])) {
          if (line.part === key && numeric(line.qty)) used += Number(line.qty);
        }
      }
    }
    const moved = moves.reduce((v, o) => v + Number(o.body.qty), 0);
    return { known: moves.length > 0, used, moved, total: moved - used };
  }
  function parseCSV(text) {
    const rows = [];
    let row = [], cell = "", quoted = false, closed = false;
    text = String(text).replace(/^\uFEFF/, "");
    for (let i = 0; i < text.length; i++) {
      const c = text[i];
      if (quoted) {
        if (c === '"' && text[i + 1] === '"') {
          cell += '"';
          i++;
        } else if (c === '"') {
          quoted = false;
          closed = true;
        } else cell += c;
      } else if (c === ",") {
        row.push(cell);
        cell = "";
        closed = false;
      } else if (c === "\r" || c === "\n") {
        if (c === "\r" && text[i + 1] === "\n") i++;
        row.push(cell);
        rows.push(row);
        row = [];
        cell = "";
        closed = false;
      } else if (c === '"' && !cell && !closed) quoted = true;
      else if (c === '"' || closed) throw Error("Invalid quoting in CSV.");
      else cell += c;
    }
    if (quoted) throw Error("Unclosed quote in CSV.");
    if (cell || row.length || closed) {
      row.push(cell);
      rows.push(row);
    }
    return rows;
  }
  const templateHeader = ["section", "item", "field", "value", "unit", "note"];
  const templateRows = [
    ["vehicle", "vehicle", "name", "", "", "Required display name"],
    ["vehicle", "vehicle", "year", "", "", ""],
    ["vehicle", "vehicle", "make", "", "", ""],
    ["vehicle", "vehicle", "model", "", "", ""],
    ["vehicle", "vehicle", "trim", "", "", ""],
    ["reading", "start", "miles", "", "mi", "Opening odometer"],
    ["reading", "start", "date", "", "", "YYYY-MM-DD"],
    ["spec", "wheel torque", "value", "", "ft-lb", ""],
    ["spec", "oil capacity", "value", "", "US qt", ""],
    ["task", "Oil change", "months", "", "months", ""],
    ["task", "Oil change", "miles", "", "mi", ""],
    ["task", "Oil change", "firstDate", "", "", "YYYY-MM-DD"],
    ["task", "Oil change", "firstMiles", "", "mi", ""],
    ["part", "Oil filter", "number", "", "", ""],
    ["part", "Spark plug", "number", "", "", ""],
    ["job", "Repair", "symptoms", "", "", ""],
  ];
  const template = (more = []) =>
    [templateHeader, ...templateRows.slice(0, 5), ...more, ...templateRows.slice(5)].map((r) =>
      r.map((v) => /[",\n\r]/.test(v) ? '"' + v.split('"').join('""') + '"' : v).join(",")
    ).join("\r\n") + "\r\n";
  function vehicleImport(text) {
    const rows = parseCSV(text);
    if (
      !rows.length || rows.shift().map((x) => x.trim().toLowerCase()).join(",") !== templateHeader.join(",")
    ) throw Error("Use the vehicle CSV template.");
    const groups = new Map(),
      fields = {
        vehicle: ["name", "year", "make", "model", "trim", "segment", "weight"],
        reading: ["miles", "date", "segment", "note"],
        spec: ["category", "name", "value", "unit", "note", "source", "confidence"],
        task: [
          "name",
          "months",
          "miles",
          "firstDate",
          "firstMiles",
          "baselineMiles",
          "baselineDate",
          "segment",
          "runs",
          "events",
          "heat_cycles",
        ],
        part: ["name", "number", "unit"],
        job: ["name", "symptoms", "checks", "parts", "note", "status"],
      };
    for (const [n, r] of rows.entries()) {
      if (r.every((v) => !v.trim())) continue;
      if (r.length !== 6) throw Error("CSV row " + (n + 2) + " needs six columns.");
      let [type, item, field, val, unit, note] = r.map((v) => v.trim());
      if (!val) continue;
      if (!fields[type]?.includes(field) || !item) {
        throw Error("Unknown section or field on row " + (n + 2) + ".");
      }
      if (type === "vehicle" && field === "weight") {   // stored as the vehicle form stores it; blank unit: lb
        const u = (unit || "lb").toLowerCase();
        if (!numeric(val) || Number(val) <= 0) throw Error("Invalid number on row " + (n + 2) + ".");
        if (!["lb", "lbs", "lbm", "kg"].includes(u)) throw Error("Weight is in lb or kg on row " + (n + 2) + ".");
        field = "weight_kg";
        val = u === "kg" ? Number(val) : units.lbmToKg(Number(val));
      }
      if (["year", "miles", "months", "firstMiles", "baselineMiles", "runs", "events", "heat_cycles"].includes(field)) {
        if (
          !numeric(val) || Number(val) < 0 ||
          (["months", "year", "runs", "events", "heat_cycles"].includes(field) && !Number.isInteger(Number(val)))
        ) throw Error("Invalid number on row " + (n + 2) + ".");
        val = Number(val);
      }
      if (["date", "firstDate", "baselineDate"].includes(field) && !day(val)) {
        throw Error("Invalid date on row " + (n + 2) + ".");
      }
      const k = type + "\n" + item;
      if (!groups.has(k)) groups.set(k, { type, item, body: {} });
      const b = groups.get(k).body;
      if (Object.hasOwn(b, field)) throw Error("Repeated field on row " + (n + 2) + ".");
      b[field] = val;
      if (type === "spec" && field === "value") {
        if (unit) b.unit = unit;
        if (note) b.note = note;
      }
    }
    const cars = [...groups.values()].filter((g) => g.type === "vehicle");
    if (cars.length !== 1 || !cars[0].body.name) {
      throw Error("Enter one vehicle display name in the template.");
    }
    const vehicle = uid(), ops = [];
    for (const g of groups.values()) {
      const b = g.body;
      if (g.type === "part") b.vehicles = [vehicle];
      else if (g.type !== "vehicle") b.vehicle = vehicle;
      if (["spec", "task", "part", "job"].includes(g.type)) b.name = b.name || g.item;
      if (g.type === "job") b.status = b.status || "open";
      if (g.type === "reading" && (!numeric(b.miles) || !day(b.date))) {
        throw Error("An opening reading needs a date and mileage.");
      }
      if (g.type === "spec") b.confidence = b.confidence || "UNVERIFIED";
      ops.push({ id: uid(), type: g.type, key: g.type === "vehicle" ? vehicle : uid(), parent: "", body: b });
    }
    return { vehicle, ops };
  }
  // Autocross records are stored in SI; these convert at the screen edge. Missing stays missing (null).
  const PA_PER_PSI = 6894.757293168361, M_PER_IN = 0.0254, KG_PER_LBM = 0.45359237, M3_PER_GAL = 0.003785411784;
  const conv = (f) => (v) => numeric(v) ? f(Number(v)) : null;
  const units = {
    psiToPa: conv((v) => v * PA_PER_PSI),
    paToPsi: conv((v) => v / PA_PER_PSI),
    inToM: conv((v) => v * M_PER_IN),
    mToIn: conv((v) => v / M_PER_IN),
    n32ToM: conv((v) => v * M_PER_IN / 32),
    mTo32: conv((v) => v * 32 / M_PER_IN),
    lbmToKg: conv((v) => v * KG_PER_LBM),
    kgToLbm: conv((v) => v / KG_PER_LBM),
    galToM3: conv((v) => v * M3_PER_GAL),
    m3ToGal: conv((v) => v / M3_PER_GAL),
    cToF: conv((v) => v * 9 / 5 + 32),
  };
  // Corners are stored in this order (index 0 to 3) in every record, file and export.
  const corners = ["LF", "RF", "LR", "RR"];
  // They are shown and entered by axle (the stored order) or by side (LF LR RF RR): a display setting only, kept on this device.
  const CORNER_ORDERS = { axle: [0, 1, 2, 3], side: [0, 2, 1, 3] };
  let cornerOrder = "axle";
  try {
    if (CORNER_ORDERS[localStorage.getItem("schedule.cornerOrder")]) cornerOrder = localStorage.getItem("schedule.cornerOrder");
  } catch {}
  function setCornerOrder(name) {
    cornerOrder = CORNER_ORDERS[name] ? name : "axle";
    try {
      localStorage.setItem("schedule.cornerOrder", cornerOrder);
    } catch {}
  }
  // The stored indexes below n, in the order they are shown: every screen and form that lists corners takes them from here.
  const shownCorners = (n = 4) => CORNER_ORDERS[cornerOrder].filter((i) => i < n);
  // The default for a cone, 2 s; each event can set its own.
  const CONE_PENALTY_S = 2;
  function runOfficial(run, penalty = CONE_PENALTY_S) {
    if (!run || run.dnf === true) return null;
    if (numeric(run.official_s)) return Number(run.official_s);
    if (!numeric(run.raw_s) || !numeric(run.cones)) return null;
    const p = numeric(penalty) ? Number(penalty) : CONE_PENALTY_S;
    return Number(run.raw_s) + p * Number(run.cones);
  }
  function eventSummary(event) {
    const b = event?.body || event || {}, runs = Array.isArray(b.runs) ? b.runs : [];
    const pen = numeric(b.cone_penalty_s) ? Number(b.cone_penalty_s) : CONE_PENALTY_S;
    const rows = runs.map((r) => ({ run: r, official: runOfficial(r, pen) }));
    const timed = rows.filter((r) => r.official !== null);
    const best = timed.length ? timed.reduce((a, r) => r.official < a.official ? r : a) : null;
    const raws = runs.filter((r) => r.dnf !== true && numeric(r.raw_s)).map((r) => Number(r.raw_s));
    const coneRuns = runs.filter((r) => numeric(r.cones));
    return {
      runs: rows,
      penalty: pen,
      best: best ? best.official : null,
      bestRun: best ? best.run : null,
      bestRaw: raws.length ? Math.min(...raws) : null,
      cones: coneRuns.length ? coneRuns.reduce((s, r) => s + Number(r.cones), 0) : null,
      dnf: runs.filter((r) => r.dnf === true).length,
    };
  }
  function tireUse(p, key) {
    const set = p.get("tire_set", key)?.body || {};
    const events = p.all("event").filter((o) => o.body.tire_set === key);
    const extra = numeric(set.extra_heat_cycles) ? Number(set.extra_heat_cycles) : 0;
    const runs = events.reduce((s, o) => s + (Array.isArray(o.body.runs) ? o.body.runs.length : 0), 0);
    const tread = (Array.isArray(set.tread) ? set.tread : []).filter((t) => day(t.date))
      .sort((a, b) => cmp(b.date, a.date));
    return { events: events.length, heatCycles: events.length + extra, runs, lastTread: tread[0] || null };
  }
  const setupFields = [
    ["cold_pa", "Cold pressure", "pa", 4],
    ["hot_pa", "Hot pressure", "pa", 4],
    ["camber_deg", "Camber", "deg", 4],
    ["caster_deg", "Caster", "deg", 2],
    ["toe_deg", "Toe", "deg", 4],
    ["shock.bump", "Shock bump", "clicks", 4],
    ["shock.rebound", "Shock rebound", "clicks", 4],
    ["bar_front", "Front bar", "text", 0],
    ["bar_rear", "Rear bar", "text", 0],
    ["ride_height_m", "Ride height", "m", 4],
    ["fuel_m3", "Fuel", "m3", 0],
    ["ballast_kg", "Ballast", "kg", 0],
  ];
  // Flatten a setup body to one row per adjustable value, corners in the shown order; id path.i is the stored index.
  function setupRows(body) {
    const b = body || {}, rows = [];
    for (const [path, label, kind, n] of setupFields) {
      const v = path.split(".").reduce((o, k) => (o && typeof o === "object" ? o[k] : undefined), b);
      if (!n) rows.push({ id: path, label, kind, value: present(v) ? v : null });
      else {
        for (const i of shownCorners(n)) {
          const x = Array.isArray(v) ? v[i] : undefined;
          rows.push({ id: path + "." + i, label: label + " " + corners[i], kind, value: present(x) ? x : null });
        }
      }
    }
    return rows;
  }
  const same = (a, b) =>
    (a === null && b === null) ||
    (a !== null && b !== null && (numeric(a) && numeric(b) ? Number(a) === Number(b) : String(a) === String(b)));
  function setupChanges(from, to) {
    const a = setupRows(from), b = new Map(setupRows(to).map((r) => [r.id, r]));
    return a.filter((r) => !same(r.value, b.get(r.id).value))
      .map((r) => ({ id: r.id, label: r.label, kind: r.kind, from: r.value, to: b.get(r.id).value }));
  }
  function latestSetup(p, vehicle, exceptKey = "") {
    return p.all("setup").filter((o) => o.body.vehicle === vehicle && o.key !== exceptKey)
      .sort((a, b) => cmp(b.body.date || "", a.body.date || "") || cmp(b.id, a.id))[0] || null;
  }
  return {
    types,
    units,
    corners,
    shownCorners,
    cornerOrder: () => cornerOrder,
    setCornerOrder,
    CONE_PENALTY_S,
    runOfficial,
    eventSummary,
    tireUse,
    setupFields,
    setupRows,
    setupChanges,
    latestSetup,
    uid,
    day,
    today,
    numeric,
    present,
    canonical,
    cmp,
    validate,
    project,
    segment,
    latestReading,
    deadlines,
    balance,
    template,
    vehicleImport,
  };
})();
