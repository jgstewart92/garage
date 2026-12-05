"use strict";
// The shown garage as tables people can read: one a kind of record, names instead of keys, US units. Made from the same view
// the pages are drawn from; the stored records are only read. A field without a column of its own goes into "Other", so nothing is left out.
window.GarageTables = (() => {
  const M = GarageModel, U = M.units;
  const round = (v, d) => v === null ? null : Number(v.toFixed(d));
  const num = (v) => M.numeric(v) ? Number(v) : null;
  const yes = (v) => v === true ? "yes" : null;
  const plain = (v) => v === undefined || v === null || v === "" ? null : typeof v === "object" ? JSON.stringify(v) : typeof v === "boolean" ? String(v) : v;

  function build(view) {
    const body = (type, key) => key && view.get(type, key)?.body || null;
    const nameOf = (type) => (key) => key ? body(type, key)?.name || key : null;
    const car = nameOf("vehicle"), part = nameOf("part"), task = nameOf("task"), job = nameOf("job");
    const tires = (key) => {
      const b = body("tire_set", key);
      return b ? [b.make, b.model, b.size].filter(Boolean).join(" ") : key || null;
    };
    const setup = (key) => {
      const b = body("setup", key);
      return b ? [b.label, b.date].filter(Boolean).join(" · ") : key || null;
    };
    const eventName = (b) => b ? [b.date, b.club, b.site].filter(Boolean).join(" · ") : null;
    const temps = (what, at) => [
      [what + " (C)", (b) => num(b.conditions?.[at])],
      [what + " (F)", (b) => round(U.cToF(b.conditions?.[at]), 1)],
    ];
    const shown = { pa: [U.paToPsi, "psi", 2], deg: [num, "deg", 3], clicks: [num, "clicks", 0], m: [U.mToIn, "in", 3], m3: [U.m3ToGal, "US gal", 2],
      kg: [U.kgToLbm, "lb", 1], text: [plain, "", 0] };
    const setupColumns = M.setupRows({}).map((row, i) => [
      row.label + (shown[row.kind][1] ? " (" + shown[row.kind][1] + ")" : ""),
      (b) => {
        const v = M.setupRows(b)[i].value, [f, , d] = shown[row.kind];
        return row.kind === "text" ? f(v) : round(f(v), d);
      },
    ]);
    const order = M.shownCorners();   // the corners in the order the settings show them
    const records = (type) => view.all(type).map((o) => ({ key: o.key, body: o.body }));
    const date = (k = "date") => (b) => b[k];
    const runs = view.all("event").flatMap((o) =>
      (Array.isArray(o.body.runs) ? o.body.runs : []).map((r) => ({ key: o.key, body: r, ev: o.body, log: body("logger", r.logger) }))
    );
    const marks = runs.flatMap((r) =>
      (r.log?.markers || []).map((t, i) => ({ key: r.key, body: { t, i: i + 1 }, ev: r.ev, run: r.body, log: r.log }))
    );
    // [table, records, [[column, value of (body, record)]], fields that are said elsewhere]
    const defs = [
      ["Events", records("event"), [
        ["Date", date()], ["Vehicle", (b) => car(b.vehicle)], ["Club", (b) => b.club], ["Site", (b) => b.site], ["Class", (b) => b.class],
        ["Runs", (b) => (b.runs || []).length], ["Best official (s)", (b) => round(M.eventSummary(b).best, 3)],
        ["Best raw (s)", (b) => round(M.eventSummary(b).bestRaw, 3)], ["Cones", (b) => M.eventSummary(b).cones],
        ["DNF", (b) => M.eventSummary(b).dnf], ["Cone penalty (s)", (b) => num(b.cone_penalty_s)], ["Tires", (b) => tires(b.tire_set)],
        ["Setup", (b) => setup(b.setup)], ...temps("Air", "air_c"), ...temps("Track", "track_c"),
        ["Temperatures", (b) => b.conditions?.source], ["Results", (b) => b.results_url], ["Note", (b) => b.note],
      ]],
      ["Runs", runs, [
        ["Date", (b, r) => r.ev.date], ["Vehicle", (b, r) => car(r.ev.vehicle)], ["Event", (b, r) => eventName(r.ev)], ["Run", (b) => num(b.n)],
        ["Raw (s)", (b) => num(b.raw_s)], ["Cones", (b) => num(b.cones)], ["DNF", (b) => yes(b.dnf)],
        ["Official (s)", (b, r) => round(M.runOfficial(b, r.ev.cone_penalty_s), 3)], ["Official from results (s)", (b) => num(b.official_s)],
        ["Setup change", (b) => b.setup_change],
        ["Note", (b) => b.note], ["Log", (b, r) => b.logger ? r.log?.name || b.logger : null], ["Log length (s)", (b, r) => num(r.log?.summary?.duration_s)],
        ["Top speed (mph)", (b, r) => M.numeric(r.log?.summary?.top_speed_ms) ? round(r.log.summary.top_speed_ms / 0.44704, 1) : null],
        ["Voice markers", (b, r) => r.log?.markers ? r.log.markers.length : null],
        ["Samples lost", (b, r) => num(r.log?.lost)],
        ["CAN recording", (b) => b.capture ? body("capture", b.capture)?.name || b.capture : null], ["CAN offset (s)", (b) => num(b.can_offset_s)],
      ]],
      ["Voice markers", marks, [
        ["Date", (b, r) => r.ev.date], ["Vehicle", (b, r) => car(r.ev.vehicle)], ["Event", (b, r) => eventName(r.ev)], ["Run", (b, r) => num(r.run.n)],
        ["Marker", (b) => b.i], ["Time in the recording (s)", (b) => b.t], ["Log", (b, r) => r.log.name],
      ]],
      ["Vehicles", records("vehicle"), [
        ["Name", (b) => b.name], ["Year", (b) => b.year], ["Make", (b) => b.make], ["Model", (b) => b.model], ["Trim", (b) => b.trim],
        ["Weight (lb)", (b) => round(U.kgToLbm(b.weight_kg), 1)], ["Odometer segment", (b) => b.segment],
      ]],
      ["Setups", records("setup"), [
        ["Vehicle", (b) => car(b.vehicle)], ["Date", date()], ["Label", (b) => b.label], ["Event", (b) => eventName(body("event", b.event)) || b.event],
        ...setupColumns, ["Note", (b) => b.note],
      ]],
      ["Tires", records("tire_set"), [
        ["Vehicle", (b) => car(b.vehicle)], ["Make", (b) => b.make], ["Model", (b) => b.model], ["Size", (b) => b.size],
        ["Date code", (b) => b.date_code], ["Bought", date("bought")], ["Retired", date("retired")], ["Why retired", (b) => b.retire_note],
        ["Heat cycles", (b, r) => M.tireUse(view, r.key).heatCycles], ["Heat cycles before the app", (b) => num(b.extra_heat_cycles)],
        ["Runs", (b, r) => M.tireUse(view, r.key).runs],
        ["Tread readings " + order.map((i) => M.corners[i]).join(" ") + " (32nds in)", (b) =>
          (b.tread || []).map((t) => t.date + ": " + order.map((i) => round(U.mTo32(t.depth_m?.[i]), 1) ?? "—").join(" ")).join("; ")],
        ["Note", (b) => b.note],
      ]],
      ["Maintenance", records("task"), [
        ["Vehicle", (b) => car(b.vehicle)], ["Task", (b) => b.name], ["Months", (b) => num(b.months)], ["Miles", (b) => num(b.miles)],
        ["Runs", (b) => num(b.runs)], ["Events", (b) => num(b.events)], ["Heat cycles", (b) => num(b.heat_cycles)], ["First date", date("firstDate")],
        ["First miles", (b) => num(b.firstMiles)], ["Last done", date("baselineDate")], ["Last done at miles", (b) => num(b.baselineMiles)],
        ["Odometer segment", (b) => b.segment], ["Note", (b) => b.note],
      ]],
      ["Services", records("service"), [
        ["Date", date()], ["Vehicle", (b) => car(b.vehicle)], ["Work", (b) => b.work], ["Miles", (b) => num(b.odometer)], ["Task", (b) => task(b.task)],
        ["Job", (b) => job(b.job)], ["Odometer segment", (b) => b.segment], ["Note", (b) => b.note],
      ]],
      ["Odometer", records("reading"), [
        ["Date", date()], ["Vehicle", (b) => car(b.vehicle)], ["Miles", (b) => num(b.miles)], ["Odometer segment", (b) => b.segment], ["Note", (b) => b.note],
      ]],
      ["Specifications", records("spec"), [
        ["Vehicle", (b) => car(b.vehicle)], ["Category", (b) => b.category], ["Name", (b) => b.name], ["Value", (b) => b.value], ["Unit", (b) => b.unit],
        ["Confidence", (b) => b.confidence], ["Source", (b) => b.source], ["Note", (b) => b.note],
      ]],
      ["Jobs", records("job"), [
        ["Vehicle", (b) => car(b.vehicle)], ["Job", (b) => b.name], ["Status", (b) => b.status], ["Symptoms", (b) => b.symptoms], ["Checks", (b) => b.checks],
        ["Parts", (b) => b.parts], ["Note", (b) => b.note],
      ]],
      ["Parts", records("part"), [
        ["Part", (b) => b.name], ["Number", (b) => b.number], ["Unit", (b) => b.unit], ["Vehicles", (b) => (b.vehicles || []).map(car).join(", ")],
        ["Note", (b) => b.note],
      ]],
      ["Stock changes", records("stock"), [
        ["Date", date()], ["Part", (b) => part(b.part)], ["Quantity", (b) => num(b.qty)], ["Note", (b) => b.note],
      ]],
      ["CAN recordings", records("capture"), [
        ["Vehicle", (b) => car(b.vehicle)], ["Name", (b) => b.name], ["Started", (b) => b.started], ["Frames", (b) => num(b.frames)],
        ["Interface", (b) => b.interface], ["Status", (b) => b.status], ["Job", (b) => job(b.job)],
      ], ["chunks"]],
      ["Notes", records("note"), [["Vehicle", (b) => car(b.vehicle)], ["Note", (b) => b.note]]],
    ];
    const always = ["Events", "Runs", "Vehicles"];
    return defs.filter(([name, recs]) => recs.length || always.includes(name)).map(([name, recs, cols, known = []]) => {
      const used = new Set(known), other = [];
      const rows = recs.map((r) => {
        const seen = new Proxy(r.body, {
          get(b, k) {
            used.add(k);
            return b[k];
          },
        });
        return cols.map(([, value]) => plain(value(seen, r)));
      });
      recs.forEach((r) => {
        const left = Object.keys(r.body).filter((k) => !used.has(k) && plain(r.body[k]) !== null);
        other.push(left.length ? left.map((k) => k + ": " + plain(r.body[k])).join("; ") : null);
      });
      const more = other.some((v) => v !== null);
      const at = rows.map((row, i) => more ? [...row, other[i]] : row);
      // newest first where there is a date, by name otherwise
      const by = cols.findIndex(([c]) => c === "Date"), first = by >= 0 ? by : 0;
      at.sort((a, b) => (by >= 0 ? -1 : 1) * M.cmp(String(a[first] ?? ""), String(b[first] ?? "")));
      return { name, columns: more ? [...cols.map(([c]) => c), "Other"] : cols.map(([c]) => c), rows: at };
    });
  }
  return { build };
})();
