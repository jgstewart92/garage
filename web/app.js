"use strict";
(() => {
  const M = GarageModel, S = GarageStore, $ = (id) => document.getElementById(id), section = $("content");
  // garage.js sets window.scheduleVariant before this file. The calendar app Schedule, which this page also serves, leaves it unset.
  // offline: no control that needs a network. sections: extra tabs, name -> draw. The other members are hooks.
  const variant = window.scheduleVariant || {}, offline = variant.offline === true;
  const tabs = ["Due", "History", "Specifications", "Jobs", "Parts", "CAN", "Calendar", "Events", "Tires",
    ...Object.keys(variant.sections || {})];
  let store,
    selected = "",
    tab = "Due",
    search = "",
    captureKey = "",
    eventKey = "",
    receiver = null,
    receiverError = "",
    replayStop = null,
    helpKey = 0,
    noticeTimer = 0,
    draftId = "",
    dialogBusy = false;
  let selectedDay = M.today(),
    calendarMode = "month",
    feed = [],
    badEvents = 0,
    feedGarage = "",
    lastFeedAt = 0;
  let frameOffset = null;
  const uiPref = (name, v) => {
    try {
      if (v === undefined) return localStorage.getItem("schedule." + name);
      localStorage.setItem("schedule." + name, v);
    } catch {}
    return "";
  };
  function el(tag, value, cls) {
    const n = document.createElement(tag);
    if (value !== undefined && value !== null) n.textContent = String(value);
    if (cls) n.className = cls;
    return n;
  }
  function act(text, fn, cls) {
    const b = el("button", text, cls);
    b.type = "button";
    b.addEventListener("click", () => run(fn));
    return b;
  }
  async function run(fn) {
    try {
      await fn();
    } catch (error) {
      if ($("dialog").open) $("formError").textContent = error.message;
      else notice(error.message);
    }
  }
  function notice(message) {
    $("notice").textContent = message || "";
    clearTimeout(noticeTimer);
    if (message) {
      noticeTimer = setTimeout(() => {
        $("notice").textContent = "";
      }, 6800);
    }
  }
  function opt(select, value, title) {
    const o = el("option", title);
    o.value = value;
    select.append(o);
  }
  function toolbar(...nodes) {
    const n = el("div", null, "toolbar");
    n.append(...nodes);
    return n;
  }
  function note(s) {
    return el("div", s, "sub");
  }
  const mfmt = (n) =>
    M.numeric(n) ? Number(n).toLocaleString(undefined, { maximumFractionDigits: 2 }) : "Unknown";
  const miles = (n) => M.numeric(n) ? mfmt(n) + " mi" : "Unknown";
  const asText = (v) => typeof v === "string" ? v : (v === null || v === undefined ? "" : JSON.stringify(v));
  const chosen = () => store?.view.get("vehicle", selected);
  const per = (type) => store.view.all(type).filter((o) => o.body.vehicle === selected);
  const partsFor = () =>
    store.view.all("part").filter((o) => !o.body.vehicles?.length || o.body.vehicles.includes(selected)).sort(
      (a, b) => String(a.body.name).localeCompare(String(b.body.name)),
    );
  // Text with each ISO date kept on one line: a phone's browser would break "2028-03-29" at a hyphen.
  function whole(text) {
    const n = el("span");
    text.split(/(\d{4}-\d\d-\d\d)/).forEach((s, i) => {
      if (s) n.append(i % 2 ? el("span", s, "nowrap") : s);
    });
    return n;
  }
  function cell(title, detail) {
    const n = el("div");
    n.append(whole(asText(title)));
    if (detail) n.append(note(asText(detail)));
    return n;
  }
  function table(head, rows, empty) {
    if (!rows.length) return el("p", empty, "empty");
    const outer = el("div", null, "scroll"), t = el("table"), h = el("thead"), r = el("tr"), b = el("tbody");
    head.forEach((v) => r.append(el("th", v)));
    h.append(r);
    t.append(h);
    for (const fields of rows) {
      const tr = el("tr");
      fields.forEach((v, i) => {
        const td = el("td");
        if (head[i]) td.dataset.label = head[i];
        td.append(v instanceof Node ? v : whole(String(v ?? "")));
        tr.append(td);
      });
      b.append(tr);
    }
    t.append(b);
    outer.append(t);
    Promise.resolve(outer).then(fitTable);
    return outer;
  }
  // A table wider than its box would hide its last columns (a phone is 360 px wide): it shows each row as a record
  // instead, each cell beside its column's name (garage.css table.records). Again when the window changes size.
  function fitTable(box) {
    const t = box.firstElementChild;
    t.classList.remove("records");
    if (box.scrollWidth > box.clientWidth) t.classList.add("records");
  }
  function heading(name, ...actions) {
    const n = el("div", null, "rowtitle");
    n.append(el("h1", name), toolbar(...actions));
    section.append(n);
  }
  function shown() {
    return selected && chosen();
  }
  function sectionFor(name) {
    if (!tabs.includes(name)) return;
    tab = name;
    uiPref("tab", tab);
    if (tab !== "CAN") stopReplay();
    render();
    if (tab === "Calendar") void refreshCalendar();
  }
  function changeVehicle(id) {
    selected = id;
    uiPref("vehicle." + store.config.id, id);
    captureKey = "";
    eventKey = "";
    search = "";
    stopReplay();
    render();
  }
  function modeStatus() {
    if (!store) return;
    const cfg = store.config,
      status = offline && !/^NOT CONNECTED/.test(store.status) ? "Saved on this device" : S.modeNames[cfg.mode] +
        (cfg.disk || cfg.mode !== "independent"
          ? " · " + (store.status || "Opening")
          : " · Saved on this device");
    $("garageStatus").textContent = status + (store.pending ? " · " + store.pending + " pending" : "") +
      (store.view.conflicts.length ? " · " + store.view.conflicts.length + " conflict(s)" : "");
  }
  function render() {
    if (!store) return;
    const everyCar = store.view.all("vehicle").sort((a, b) =>
      String(a.body.name).localeCompare(String(b.body.name))
    );
    const cars = variant.vehicles ? variant.vehicles(everyCar) : everyCar;
    if (!cars.some((o) => o.key === selected)) {
      selected = cars.find((o) => o.key === uiPref("vehicle." + store.config.id))?.key || cars[0]?.key || "";
    }
    const sw = $("vehicleSwitch");
    sw.replaceChildren();
    if (!cars.length) opt(sw, "", "No vehicles");
    cars.forEach((o) => opt(sw, o.key, o.body.name || "Unnamed vehicle"));
    sw.value = selected;
    sw.disabled = !cars.length;
    $("logService").disabled = !shown();
    const focusSearch = document.activeElement?.id === "specSearch",
      at = focusSearch ? document.activeElement.selectionStart : 0;
    $("tabs").replaceChildren(...tabs.map((name) => {
      const b = act(name, () => sectionFor(name));
      if (name === tab) b.setAttribute("aria-current", "page");
      return b;
    }));
    modeStatus();
    const own = variant.sections && variant.sections[tab];
    if (own && section.dataset.own === tab) return; // a variant's section keeps its own state between renders
    section.dataset.own = own ? tab : "";
    section.replaceChildren();
    if (!shown() && tab === "Calendar") {
      drawCalendar();
      return;
    }
    if (own) {
      own(section);
      return;
    }
    if (!shown()) {
      heading("Your garage");
      section.append(
        el(
          "p",
          "Add a vehicle to start its service history, or open a garage backup in Garage settings.",
          "empty",
        ),
        toolbar(act("Add vehicle", () => vehicleForm(), "primary"), act("Import vehicle CSV", csvImport)),
      );
      return;
    }
    ({
      Due: drawDue,
      History: drawHistory,
      Specifications: drawSpecs,
      Jobs: drawJobs,
      Parts: drawParts,
      CAN: drawCAN,
      Calendar: drawCalendar,
      Events: drawEvents,
      Tires: drawTires,
    })[tab]();
    if (focusSearch && $("specSearch")) {
      $("specSearch").focus();
      $("specSearch").setSelectionRange(at, at);
    }
  }
  function drawDue() {
    heading("Next maintenance", act("Record odometer", readingForm), act("Add task", () => taskForm()));
    const current = M.latestReading(store.view, selected);
    section.append(
      el(
        "p",
        current.reading
          ? "Last reading " + miles(current.reading.miles) + " · " + current.reading.date + " · " +
            current.segment
          : "Current odometer unknown · " + current.segment,
        "secondary",
      ),
    );
    const rows = M.deadlines(store.view, selected).map((d) => {
      const t = d.task.body,
        ref = d.last?.body,
        base = ref
          ? (ref.work + " · " + ref.date +
            (M.numeric(ref.odometer) ? " · " + miles(ref.odometer) : " · mileage unknown"))
          : ([d.dateBasis, d.miBasis != null ? miles(d.miBasis) : ""].filter(Boolean).join(" · ") ||
            "Opening deadline");
      let distance = d.miles === null ? "—" : miles(d.miles);
      const useText = d.use.map((u) =>
        (u.count === null ? "—" : u.count) + " of " + u.every + " " + u.kind.replace("_", " ") +
        (u.due ? " (reached)" : u.count === null ? " · baseline date needed" : " · " + (u.every - u.count) + " left")
      );
      if (d.miles !== null && !d.comparable) {
        distance += " · " + (d.seg !== d.current ? "different odometer segment" : "reading needed");
      }
      const amount = [
        M.numeric(t.months) && Number(t.months) > 0
          ? t.months + (Number(t.months) === 1 ? " month" : " months")
          : "",
        M.numeric(t.miles) && Number(t.miles) > 0 ? miles(t.miles) : "",
        ...d.use.map((u) => u.every + " " + u.kind.replace("_", " ")),
      ].filter(Boolean);
      return [
        (() => {
          const n = el("div");
          n.append(el("span", d.status, "tag " + ({ Due: "due", Upcoming: "upcoming" }[d.status] || "unknown")));
          if (d.dueBy.length) n.append(note("by " + d.dueBy.join(", ").replace("_", " ")));
          return n;
        })(),
        cell(t.name, amount.join(" or ") || "One time"),
        cell(d.date || "—", [distance, ...useText].join(" · ")),
        cell(base, asText(t.note || t.source)),
        toolbar(
          act("Log work", () => serviceForm(null, d.task.key), "linebutton"),
          act("Edit", () => taskForm(d.task), "linebutton"),
        ),
      ];
    });
    section.append(
      table(
        ["Status", "Task", "Due date / mileage / use", "Based on", ""],
        rows,
        "No maintenance rules yet. Add a task with a date, mileage, or repeating interval.",
      ),
    );
    section.append(
      toolbar(
        act("Edit vehicle", () => vehicleForm(chosen()), "linebutton"),
        act("Import vehicle CSV", csvImport, "linebutton"),
      ),
    );
  }
  function drawHistory() {
    heading(
      "Service history",
      act("Record odometer", readingForm),
      act("Log service", () => serviceForm(), "primary"),
    );
    const rows = per("service").sort((a, b) =>
      M.cmp(b.body.date || "", a.body.date || "") || M.cmp(a.key, b.key)
    ).map((o) => {
      const b = o.body,
        lines = (Array.isArray(b.parts) ? b.parts : []).map((x) =>
          (store.view.get("part", x.part)?.body.name || x.part) + " × " + mfmt(x.qty)
        );
      return [
        cell(
          b.date || b.dateText || "Date unknown",
          M.numeric(b.odometer) ? miles(b.odometer) + " · " + M.segment(b.segment) : "",
        ),
        cell(b.work, [asText(b.note), ...lines].filter(Boolean).join(" · ")),
        cell(
          ({ done: "Completed", observation: "Observation", planned: "Planned" })[b.status] || b.status,
          asText(b.source),
        ),
        act("Edit", () => serviceForm(o), "linebutton"),
      ];
    });
    section.append(
      table(["Date / odometer", "Work", "Record", ""], rows, "No service records for this vehicle."),
    );
    const readings = per("reading").sort((a, b) => M.cmp(b.body.date || "", a.body.date || ""));
    if (readings.length) {
      section.append(
        el("h3", "Odometer readings"),
        table(
          ["Date", "Reading", "Segment", ""],
          readings.map(
            (o) => [
              o.body.date || "Unknown",
              miles(o.body.miles),
              cell(M.segment(o.body.segment), o.body.note),
              act("Edit", () => readingForm(o), "linebutton"),
            ],
          ),
        ),
      );
    }
  }
  function drawSpecs() {
    heading("Maintenance specifications", act("Add specification", () => specForm()));
    const inp = el("input");
    inp.type = "search";
    inp.id = "specSearch";
    inp.value = search;
    inp.placeholder = "Search by component, value, or part number";
    inp.setAttribute("aria-label", "Search specifications");
    section.append(toolbar(inp));
    const results = el("div");
    section.append(results);
    function list() {
      const s = search.trim().toLowerCase();
      const rows = per("spec").filter((o) =>
        Object.values(o.body).map(asText).join(" ").toLowerCase().includes(s)
      )
        .sort((a, b) =>
          String(a.body.category || "").localeCompare(String(b.body.category || "")) ||
          String(a.body.name).localeCompare(String(b.body.name))
        )
        .map(
          (o) => [
            cell(o.body.name, o.body.category),
            cell(
              [asText(o.body.value) || "Unknown", o.body.unit].filter(Boolean).join(" "),
              asText(o.body.note),
            ),
            cell(o.body.confidence || "UNVERIFIED", asText(o.body.source)),
            act("Edit", () => specForm(o), "linebutton"),
          ],
        );
      results.replaceChildren(
        table(
          ["Component", "Specification", "Source", ""],
          rows,
          s ? "No matching specifications." : "No specifications for this vehicle.",
        ),
      );
    }
    inp.oninput = () => {
      search = inp.value;
      list();
    };
    list();
  }
  function drawJobs() {
    heading("Repair jobs", act("Add job", () => jobForm()));
    const rows = per("job").sort((a, b) =>
      Number(a.body.status === "done") - Number(b.body.status === "done") ||
      String(a.body.name).localeCompare(String(b.body.name))
    ).map((o) => {
      const b = o.body,
        controls = [
          act("Edit", () => jobForm(o), "linebutton"),
          ...(offline ? [] : [act("Record CAN", () => {
            sectionFor("CAN");
            recordForm(o.key);
          }, "linebutton")]),
        ];
      if (b.status !== "done") controls.push(act("Complete", () => serviceForm(null, "", o), "linebutton"));
      return [
        cell(b.name, b.symptoms),
        cell(asText(b.checks) || "—", [asText(b.parts), asText(b.note)].filter(Boolean).join(" · ")),
        cell(b.status || "open", asText(b.source)),
        toolbar(...controls),
      ];
    });
    section.append(
      table(["Job / symptoms", "Checks / parts", "Status", ""], rows, "No repair jobs for this vehicle."),
    );
  }
  function drawParts() {
    heading("Parts and stock", act("Add part", () => partForm()));
    const rows = partsFor().map((o) => {
      const b = o.body, q = M.balance(store.view, o.key);
      return [
        cell(b.name, b.number || "Part number unknown"),
        cell(
          q.known ? mfmt(q.total) + " " + (b.unit || "ea") : "Not counted",
          q.used ? mfmt(q.used) + " used in services" : "",
        ),
        cell(
          (b.vehicles || []).map((k) => store.view.get("vehicle", k)?.body.name || k).join(", ") ||
            "Garage-wide",
          asText(b.note),
        ),
        toolbar(
          act("Adjust stock", () => stockForm(o), "linebutton"),
          act("Edit", () => partForm(o), "linebutton"),
        ),
      ];
    });
    section.append(
      table(
        ["Part", "On hand", "Fits", ""],
        rows,
        "Add a filter, plug, or other part to track fitment and shelf stock.",
      ),
    );
    const keys = new Set(partsFor().map((o) => o.key)),
      moves = store.view.all("stock").filter((o) => keys.has(o.body.part)).sort((a, b) =>
        M.cmp(b.body.date || "", a.body.date || "")
      );
    if (moves.length) {
      section.append(
        el("h3", "Stock movements"),
        table(
          ["Date", "Part", "Change", "Note"],
          moves.map(
            (o) => [
              o.body.date || "",
              store.view.get("part", o.body.part)?.body.name || o.body.part,
              mfmt(o.body.qty),
              o.body.note || "",
            ],
          ),
        ),
      );
    }
  }
  // Autocross: stored in SI, shown in US units; a missing value shows a dash, never zero.
  const U = M.units, dash = "—";
  const fx = (v, d) => M.numeric(v) ? Number(v).toFixed(d) : dash;
  const secs = (s) => M.numeric(s) ? Number(s).toFixed(3) + " s" : dash;
  const temp = (c) => M.numeric(c) ? fx(c, 0) + " C (" + fx(U.cToF(c), 0) + " F)" : dash;
  const round3 = (v) => v === null ? "" : Number(v.toFixed(3));
  const toShow = {
    pa: U.paToPsi, deg: (v) => M.numeric(v) ? Number(v) : null, clicks: (v) => M.numeric(v) ? Number(v) : null,
    m: U.mToIn, m3: U.m3ToGal, kg: U.kgToLbm,
  };
  const fromShow = {
    pa: U.psiToPa, deg: (v) => v, clicks: (v) => v === null ? null : Math.round(v), m: U.inToM, m3: U.galToM3,
    kg: U.lbmToKg,
  };
  const unitName = { pa: "psi", deg: "deg", clicks: "clicks", m: "in", m3: "US gal", kg: "lbm" };
  function setupValue(kind, v) {
    if (v === null || v === undefined || v === "") return dash;
    if (kind === "text") return String(v);
    const d = { pa: 1, deg: 2, clicks: 0, m: 2, m3: 1, kg: 0 }[kind];
    return fx(toShow[kind](v), d) + " " + unitName[kind];
  }
  const tireName = (t) => {
    const b = t?.body || {};
    return [b.make, b.model].filter(Boolean).join(" ") || "Tire set";
  };
  const treadText = (t) =>
    t ? M.shownCorners().map((i) => M.corners[i] + " " + fx(U.mTo32(t.depth_m?.[i]), 1)).join(" · ") + " (32nds in)" : dash;
  function drawEvents() {
    const ev = eventKey && store.view.get("event", eventKey);
    if (ev && ev.body.vehicle === selected) return drawEvent(ev);
    eventKey = "";
    heading("Events", act("Add event", () => eventForm(), "primary"));
    const rows = per("event").sort((a, b) =>
      M.cmp(b.body.date || "", a.body.date || "") || M.cmp(b.key, a.key)
    ).map((o) => {
      const b = o.body, s = M.eventSummary(o), t = b.tire_set ? store.view.get("tire_set", b.tire_set) : null;
      return [
        cell(b.date || dash, b.class ? "Class " + b.class : ""),
        cell([b.club, b.site].filter(Boolean).join(" · ") || dash, asText(b.note)),
        cell(secs(s.best), s.bestRaw !== null ? "best raw " + secs(s.bestRaw) : ""),
        cell(
          s.runs.length + (s.runs.length === 1 ? " run" : " runs"),
          (s.cones === null ? dash : s.cones) + " cones" + (s.dnf ? " · " + s.dnf + " DNF" : ""),
        ),
        t ? tireName(t) : dash,
        act("Open", () => {
          eventKey = o.key;
          render();
        }, "linebutton"),
      ];
    });
    section.append(
      table(
        ["Date / class", "Event", "Best (official)", "Runs / cones", "Tires", ""],
        rows,
        "No events for this vehicle. Add an autocross event to log runs, setup and tires.",
      ),
    );
  }
  function drawEvent(o) {
    const b = o.body, s = M.eventSummary(o), c = b.conditions || {};
    heading(
      (b.date || "Date unknown") + " · " + ([b.club, b.site].filter(Boolean).join(" · ") || "Event"),
      act("All events", () => {
        eventKey = "";
        render();
      }),
      act("Edit event", () => eventForm(o)),
      act("Log run", () => runForm(o), "primary"),
    );
    section.append(
      el(
        "p",
        [b.class ? "Class " + b.class : "Class " + dash, "Air " + temp(c.air_c), "Track " + temp(c.track_c),
          c.source || ""].filter(Boolean).join(" · "),
        "secondary",
      ),
    );
    if (offline && b.results_url) section.append(note("Results: " + b.results_url));
    else if (/^https?:\/\//i.test(b.results_url || "")) {
      const a = el("a", "Results");
      a.href = b.results_url;
      a.target = "_blank";
      a.rel = "noopener noreferrer";
      section.append(a);
    }
    section.append(
      el(
        "p",
        "Best " + secs(s.best) + (s.bestRun ? " (run " + (s.bestRun.n ?? dash) + ")" : "") + " · best raw " +
          secs(s.bestRaw) + " · cones " + (s.cones === null ? dash : s.cones) + " · DNF " + s.dnf +
          " · cone penalty " + s.penalty + " s",
      ),
    );
    section.append(
      table(
        ["Run", "Raw", "Cones", "Official", "Setup change / note", "Logger", ""],
        s.runs.map(({ run: r, official }, i) => {
          const lg = r.logger ? store.view.get("logger", r.logger) : null;
          const controls = [
            act("Edit", () => runForm(o, i), "linebutton"),
            act("Import logger file", () => importLogger(o, i), "linebutton"),
          ];
          if (lg) controls.push(act("Export run", () => exportRun(o, i), "linebutton"));
          if (lg && r.capture) controls.push(act("CAN offset", () => offsetForm(o, i), "linebutton"));
          return [
            r.n ?? dash,
            secs(r.raw_s),
            M.numeric(r.cones) ? String(r.cones) : dash,
            r.dnf === true ? "DNF" : cell(secs(official), M.numeric(r.official_s) ? "from results" : ""),
            cell(r.setup_change || dash, asText(r.note)),
            lg ? logCell(r, lg) : dash,
            toolbar(...controls),
          ];
        }),
        "No runs logged. Use Log run after each run.",
      ),
    );
    section.append(el("h3", "Tires"));
    const t = b.tire_set ? store.view.get("tire_set", b.tire_set) : null;
    if (t) {
      const u = M.tireUse(store.view, t.key);
      section.append(
        el(
          "p",
          tireName(t) + (t.body.size ? " " + t.body.size : "") + " · " + u.heatCycles + " heat cycles · " + u.runs +
            " runs" + (t.body.retired ? " · retired " + t.body.retired : ""),
        ),
      );
    } else section.append(el("p", "No tire set recorded for this event.", "empty"));
    section.append(el("h3", "Setup"));
    const st = b.setup ? store.view.get("setup", b.setup) : null;
    section.append(
      toolbar(
        act(st ? "Edit setup" : "New setup", () => setupForm(o, st), "linebutton"),
        act("Copy last setup", () => {
          const last = M.latestSetup(store.view, selected, st?.key);
          if (!last) throw Error("No earlier setup for this vehicle.");
          setupForm(o, st, last);
        }, "linebutton"),
        act("Compare with another setup", () => compareForm(st), "linebutton"),
      ),
    );
    if (st) {
      section.append(note([st.body.label, st.body.date, asText(st.body.note)].filter(Boolean).join(" · ")));
      section.append(setupTable(st.body));
    } else section.append(el("p", "No setup recorded for this event.", "empty"));
  }
  function setupTable(body) {
    const rows = [], all = new Map(M.setupRows(body).map((r) => [r.id, r])), order = M.shownCorners();
    for (const [path, label, kind, n] of M.setupFields) {
      // a value for one corner stands in its corner's column; a value for the whole car in the first
      const vals = n ? order.map((i) => i < n ? setupValue(kind, all.get(path + "." + i).value) : "")
        : [setupValue(kind, all.get(path).value), "", "", ""];
      rows.push([label, ...vals]);
    }
    return table(["", ...order.map((i) => M.corners[i])], rows, "");
  }
  function eventForm(old = null) {
    const b = old?.body || {}, v = selected, x = {}, c = b.conditions || {};
    const prior = per("event").sort((p, q) => M.cmp(q.body.date || "", p.body.date || ""))[0];
    const sets = per("tire_set").filter((o) => !o.body.retired || o.key === b.tire_set);
    const setups = per("setup").sort((p, q) => M.cmp(q.body.date || "", p.body.date || ""));
    const defaultSet = old ? b.tire_set : (sets.some((o) => o.key === prior?.body.tire_set) ? prior.body.tire_set : "");
    const f = openDialog(old ? "Edit event" : "Add event", "Save event", async () => {
        const key = old?.key || M.uid(), penalty = number(x.penalty);
        const body = {
          ...b,
          vehicle: v,
          date: txt(x.date),
          club: txt(x.club),
          site: txt(x.site),
          class: txt(x.cls),
          tire_set: txt(x.tire_set),
          setup: txt(x.setup),
          cone_penalty_s: penalty === null ? M.CONE_PENALTY_S : penalty,
          conditions: { air_c: number(x.air), track_c: number(x.track), source: txt(x.source) },
          results_url: txt(x.url),
          note: txt(x.note),
          runs: Array.isArray(b.runs) ? b.runs : [],
        };
        if (!M.day(body.date)) throw Error("Enter the event date.");
        await saved([op("event", key, body, old)], "Event saved");
        eventKey = key;
      }),
      g = formGrid(f);
    x.date = field(g, "Event date", "date", b.date || M.today(), "date", { required: true });
    x.cls = field(g, "Class", "class", b.class);
    x.club = field(g, "Club", "club", b.club);
    x.site = field(g, "Site", "site", b.site);
    x.tire_set = field(g, "Tire set", "tire_set", defaultSet || "", "select", {
      items: [["", "Not recorded"], ...sets.map((o) => [o.key, tireName(o) + (o.body.size ? " " + o.body.size : "")])],
    });
    x.setup = field(g, "Setup", "setup", b.setup || "", "select", {
      items: [["", "Not recorded"], ...setups.map((o) => [o.key, (o.body.label || "Setup") + " · " + (o.body.date || dash)])],
    });
    x.penalty = field(g, "Cone penalty (s per cone)", "cone_penalty_s", b.cone_penalty_s ?? M.CONE_PENALTY_S, "number", {
      min: 0,
      help: "Default 2 s, check your event's rules.",
    });
    x.source = field(g, "Conditions source", "source", c.source || "entered", "select", {
      items: [["entered", "Entered"], ["MEASURED", "MEASURED"]],
    });
    x.air = field(g, "Air temperature (C)", "air_c", c.air_c, "number");
    x.track = field(g, "Track temperature (C)", "track_c", c.track_c, "number");
    x.url = field(g, "Results link", "results_url", b.results_url, "url", { wide: true });
    x.note = field(g, "Note", "note", b.note, "textarea", { wide: true });
    namedDraft("event." + (old?.key || v));
  }
  function runForm(ev, index = null) {
    const runs = Array.isArray(ev.body.runs) ? ev.body.runs : [], r = index === null ? {} : runs[index], x = {};
    const next = runs.reduce((m, q) => Math.max(m, M.numeric(q.n) ? Number(q.n) : 0), 0) + 1;
    const f = openDialog(index === null ? "Log run" : "Edit run", "Save run", async () => {
        const cur = store.view.get("event", ev.key) || ev, list = [...(cur.body.runs || [])];
        const run = {
          ...r,
          n: number(x.n),
          raw_s: number(x.raw),
          cones: number(x.cones),
          dnf: txt(x.dnf) === "yes",
          official_s: number(x.official),
          setup_change: txt(x.change),
          note: txt(x.note),
          capture: txt(x.capture),
        };
        if (!M.numeric(run.n) || run.n < 1) throw Error("Enter the run number.");
        if (run.cones !== null && (!Number.isInteger(run.cones) || run.cones < 0)) {
          throw Error("Cones must be a whole number.");
        }
        if (index === null) list.push(run);
        else list[index] = run;
        list.sort((a, b) => Number(a.n) - Number(b.n));
        await saved([op("event", cur.key, { ...cur.body, runs: list }, cur)], "Run saved");
      }),
      g = formGrid(f);
    x.n = field(g, "Run", "n", r.n ?? next, "number", { min: 1, step: 1, required: true });
    x.raw = field(g, "Raw time (s)", "raw_s", r.raw_s, "number", { min: 0 });
    x.cones = field(g, "Cones", "cones", index === null ? 0 : r.cones, "number", { min: 0, step: 1 });
    x.dnf = field(g, "DNF", "dnf", r.dnf === true ? "yes" : "no", "select", { items: [["no", "No"], ["yes", "Yes"]] });
    x.official = field(g, "Official time from results (s)", "official_s", r.official_s, "number", {
      min: 0,
      help: "Leave blank to use raw + penalty per cone.",
    });
    x.change = field(g, "Setup change before this run", "setup_change", r.setup_change, "text", { wide: true });
    x.capture = field(g, "CAN recording", "capture", r.capture || "", "select", {
      wide: true,
      items: [["", "None"], ...per("capture").map((o) => [o.key, (o.body.name || o.key) + " · " + (o.body.started || dash)])],
    });
    x.note = field(g, "Note", "note", r.note, "textarea", { wide: true });
  }
  const L = GarageLogger;
  function loggerSummary(m) {
    const v = m || {};
    return [
      fx(v.duration_s, 2) + " s",
      fx(L.show.ft(v.distance_m), 0) + " ft",
      fx(L.show.mph(v.top_speed_ms), 1) + " mph",
      "lat " + fx(L.show.g(v.peak_lat_ms2), 2) + " G",
      "long " + fx(L.show.g(v.peak_long_ms2), 2) + " G",
    ].join(" · ");
  }
  // Where the voice starts in a recording (the Garage app's recorder), s from its start; a log without a microphone has no list.
  function markerText(b) {
    const m = b.markers, most = 200;
    if (!Array.isArray(m)) return "";
    return " · " + m.length + (m.length === 1 ? " voice marker" : " voice markers") +
      (m.length ? ": " + m.slice(0, most).map((t) => fx(t, 2)).join(", ") + " s" : "") +
      (m.length > most ? " and " + (m.length - most) + " more" : "");
  }
  function logCell(r, lg) {
    const c = cell(loggerSummary(lg.body.summary), lg.body.name +
      (r.capture ? " · CAN offset " + fx(runOffset(r, lg), 2) + " s" : "") + markerText(lg.body));
    c.className = "logcell";
    return c;
  }
  function loggerText(key) {
    const head = store.view.get("logger", key);
    const parts = store.view.all("logchunk").filter((o) => o.body.logger === key)
      .sort((a, b) => Number(a.body.seq) - Number(b.body.seq));
    if (!head || parts.length !== head.body.chunks) throw Error("This logger file is not complete on this device yet.");
    return parts.map((o) => o.body.text).join("");
  }
  function runOffset(r, lg) {
    if (M.numeric(r.can_offset_s)) return Number(r.can_offset_s);
    const cap = r.capture ? store.view.get("capture", r.capture) : null;
    return L.autoOffset(lg?.body.start, cap?.body.started) ?? 0;
  }
  async function importLogger(ev, index) {
    await chooseFile(".vbo,.csv,.gpx,.txt,text/csv,text/plain", async (file) => {
      L.refuseSize(file.name, file.size);
      const got = await L.load(file.name, new Uint8Array(await file.arrayBuffer()));
      await attachLog(ev, index, L.chunks(got.text), {
        name: file.name,
        bytes: file.size,
        source: got.dlog.source,
        start: got.dlog.start,
        summary: got.summary,
      }, "Logger file saved");
      render();
    }, true);
  }
  // A log on a run: its pieces first, then the run's link to them in one save. index null: a new run, its times not known yet.
  async function attachLog(ev, index, pieces, body, message) {
    const key = M.uid();
    for (let i = 0; i < pieces.length; i += 4) {
      await store.save(pieces.slice(i, i + 4).map((text, k) =>
        op("logchunk", "", { logger: key, seq: i + k, text })
      ));
    }
    const cur = store.view.get("event", ev.key) || ev, runs = [...(cur.body.runs || [])];
    if (index === null) {
      index = runs.length;
      runs.push({
        n: runs.reduce((m, q) => Math.max(m, M.numeric(q.n) ? Number(q.n) : 0), 0) + 1,
        raw_s: null, cones: null, dnf: false, official_s: null, setup_change: "", note: "", capture: "",
      });
    }
    const r = runs[index];
    const ops = [op("logger", key, { ...body, vehicle: cur.body.vehicle, event: cur.key, run: r.n, chunks: pieces.length })];
    const old = r.logger ? store.view.get("logger", r.logger) : null;
    if (old) ops.push(op("logger", old.key, { ...old.body, deleted: true }, old));
    runs[index] = { ...r, logger: key };
    ops.push(op("event", cur.key, { ...cur.body, runs }, cur));
    await saved(ops, message);
    return r.n;
  }
  function showEvent(key) {
    const ev = store.view.get("event", key);
    selected = ev.body.vehicle;
    uiPref("vehicle." + store.config.id, selected);
    eventKey = key;
    sectionFor("Events");
  }
  async function exportRun(ev, index) {
    const cur = store.view.get("event", ev.key) || ev, r = cur.body.runs[index], lg = store.view.get("logger", r.logger);
    const cap = r.capture ? store.view.get("capture", r.capture) : null;
    const text = L.exportRun(loggerText(lg.key), cap ? captureFrames(cap.key) : [], cap ? runOffset(r, lg) : 0,
      Array.isArray(r.markers) ? r.markers : [], cap?.body.name || "");
    await writeFile((cur.body.date || "event") + "-run" + (r.n ?? index + 1) + ".dlog.csv", text, "text/csv");
  }
  function offsetForm(ev, index) {
    const r = ev.body.runs[index], lg = store.view.get("logger", r.logger), cap = store.view.get("capture", r.capture);
    const auto = L.autoOffset(lg?.body.start, cap?.body.started), x = {};
    const f = openDialog("CAN offset · run " + (r.n ?? index + 1), "Save offset", async () => {
        const cur = store.view.get("event", ev.key) || ev, runs = [...cur.body.runs], v = number(x.off);
        runs[index] = { ...runs[index], can_offset_s: v === null ? null : Math.round(v * 100) / 100 };
        await saved([op("event", cur.key, { ...cur.body, runs }, cur)], "Offset saved");
      }),
      g = formGrid(f);
    f.append(note(auto === null
      ? "No GPS UTC time or no capture wall clock: the automatic offset is 0 s."
      : "From the logger's GPS UTC start and the capture's wall clock: " + auto.toFixed(2) + " s."));
    x.off = field(g, "Offset (s), CAN time + offset = logger time", "can_offset_s",
      M.numeric(r.can_offset_s) ? r.can_offset_s : (auto ?? 0), "number", { step: 0.01, wide: true,
        help: "Clear to use the automatic offset." });
  }
  const inputName = (path, corner) => path.replace(".", "_") + (corner ? "_" + corner : "");
  function setupForm(ev = null, old = null, prefill = null) {
    const src = (prefill || old)?.body || {}, v = selected, inputs = {};
    const f = openDialog(old && !prefill ? "Edit setup" : prefill ? "Copy last setup" : "New setup", "Save setup", async () => {
        const body = {
          ...(old?.body || {}),
          vehicle: v,
          event: old ? old.body.event || "" : ev?.key || "",
          label: txt(inputs.label),
          date: txt(inputs.date),
          note: txt(inputs.note),
        };
        body.shock = { ...(body.shock || {}) };
        for (const [path, , kind, n] of M.setupFields) {
          const read = (inp) => kind === "text" ? txt(inp) : fromShow[kind](number(inp));
          const val = n ? inputs[path].map(read) : read(inputs[path]);
          if (path.startsWith("shock.")) body.shock[path.slice(6)] = val;
          else body[path] = val;
        }
        const key = old?.key || M.uid(), ops = [op("setup", key, body, old)];
        const cur = ev ? store.view.get("event", ev.key) : null;
        if (cur && cur.body.setup !== key) ops.push(op("event", cur.key, { ...cur.body, setup: key }, cur));
        await saved(ops, "Setup saved");
      }),
      g = formGrid(f);
    inputs.label = field(g, "Label", "label", prefill ? "" : src.label, "text", {
      placeholder: prefill ? "Copied from " + (src.label || src.date || "last setup") : "",
    });
    inputs.date = field(g, "Date", "date", (prefill ? "" : src.date) || ev?.body.date || M.today(), "date");
    const rows = M.setupRows(src);
    for (const [path, label, kind, n] of M.setupFields) {
      const show = (r) => kind === "text" ? (r.value ?? "") : round3(toShow[kind](r.value));
      const opts = kind === "clicks" ? { step: 1, min: 0 } : {};
      if (!n) {
        inputs[path] = field(g, label + (unitName[kind] ? " (" + unitName[kind] + ")" : ""), inputName(path), show(rows.find((r) => r.id === path)), kind === "text" ? "text" : "number", kind === "text" ? { placeholder: "Part and hole" } : opts);
        if (variant.setupField) variant.setupField(path, label, [inputs[path]]);
      } else {
        inputs[path] = [];   // by stored index, made in the shown order
        for (const i of M.shownCorners(n)) {
          const c = M.corners[i];
          inputs[path][i] = field(g, label + " " + c + " (" + unitName[kind] + ")", inputName(path, c), show(rows.find((r) => r.id === path + "." + i)), "number", opts);
        }
        if (variant.setupField) variant.setupField(path, label, inputs[path]);
      }
    }
    inputs.note = field(g, "Note", "note", prefill ? "" : src.note, "textarea", { wide: true });
    f.append(note("Shock clicks: leave blank when not adjustable. Pressures in psi; ride height in inches."));
  }
  function compareForm(st) {
    const others = per("setup").filter((o) => o.key !== st?.key).sort((a, b) =>
      M.cmp(b.body.date || "", a.body.date || "") || M.cmp(b.id, a.id)
    );
    if (!st) throw Error("Record a setup for this event first.");
    if (!others.length) throw Error("No other setup for this vehicle.");
    const f = openDialog("Compare setups"), g = formGrid(f), out = el("div");
    const pick = field(g, "Compare this setup with", "other", others[0].key, "select", {
      wide: true,
      items: others.map((o) => [o.key, (o.body.label || "Setup") + " · " + (o.body.date || dash)]),
    });
    f.append(out);
    const draw = () => {
      const other = store.view.get("setup", pick.value), ch = M.setupChanges(other.body, st.body);
      out.replaceChildren(
        note(ch.length + (ch.length === 1 ? " change" : " changes") + " from the selected setup to this one"),
        table(
          ["Field", "Selected setup", "This setup"],
          ch.map((d) => [d.label, setupValue(d.kind, d.from), setupValue(d.kind, d.to)]),
          "No differences.",
        ),
      );
    };
    pick.onchange = draw;
    draw();
  }
  function drawTires() {
    heading("Tire sets", act("Add tire set", () => tireForm(), "primary"));
    const rows = per("tire_set").sort((a, b) =>
      Number(!!a.body.retired) - Number(!!b.body.retired) || M.cmp(b.body.bought || "", a.body.bought || "") ||
      M.cmp(a.key, b.key)
    ).map((o) => {
      const b = o.body, u = M.tireUse(store.view, o.key), extra = M.numeric(b.extra_heat_cycles) ? Number(b.extra_heat_cycles) : 0;
      const controls = [
        act("Tread depth", () => treadForm(o), "linebutton"),
        act("Edit", () => tireForm(o), "linebutton"),
      ];
      if (!b.retired) controls.push(act("Retire", () => retireForm(o), "linebutton"));
      return [
        cell(tireName(o), [b.size, b.date_code ? "date code " + b.date_code : ""].filter(Boolean).join(" · ")),
        cell(b.bought ? "Bought " + b.bought : "Bought " + dash, b.retired ? "Retired " + b.retired : "In use"),
        cell(String(u.heatCycles), u.events + (u.events === 1 ? " event" : " events") + (extra ? " + " + extra + " before the app" : "")),
        String(u.runs),
        cell(treadText(u.lastTread), u.lastTread?.date || ""),
        toolbar(...controls),
      ];
    });
    section.append(
      table(
        ["Tire set", "Bought / status", "Heat cycles", "Runs", "Last tread depth", ""],
        rows,
        "No tire sets for this vehicle. Add a set to count its heat cycles and runs.",
      ),
    );
  }
  function tireForm(old = null) {
    const b = old?.body || {}, v = selected, x = {};
    const f = openDialog(old ? "Edit tire set" : "Add tire set", "Save tire set", async () => {
        const extra = number(x.extra);
        if (extra !== null && (!Number.isInteger(extra) || extra < 0)) throw Error("Heat cycles must be a whole number.");
        const body = {
          ...b,
          vehicle: v,
          make: txt(x.make),
          model: txt(x.model),
          size: txt(x.size),
          date_code: txt(x.date_code),
          bought: txt(x.bought),
          retired: b.retired || "",
          extra_heat_cycles: extra ?? 0,
          tread: Array.isArray(b.tread) ? b.tread : [],
          note: txt(x.note),
        };
        await saved([op("tire_set", old?.key, body, old)], "Tire set saved");
      }),
      g = formGrid(f);
    x.make = field(g, "Make", "make", b.make, "text", { required: true });
    x.model = field(g, "Model", "model", b.model);
    x.size = field(g, "Size", "size", b.size, "text", { placeholder: "225/45R17" });
    x.date_code = field(g, "Date code", "date_code", b.date_code, "text", { placeholder: "2426" });
    x.bought = field(g, "Bought", "bought", b.bought, "date");
    x.extra = field(g, "Heat cycles before this app", "extra_heat_cycles", b.extra_heat_cycles ?? 0, "number", {
      min: 0,
      step: 1,
    });
    x.note = field(g, "Note", "note", b.note, "textarea", { wide: true });
    namedDraft("tire_set." + (old?.key || v));
  }
  function treadForm(set) {
    const x = {};
    const f = openDialog("Tread depth · " + tireName(set), "Save reading", async () => {
        const depth = M.corners.map((c) => U.n32ToM(number(x[c])));
        if (depth.every((d) => d === null)) throw Error("Enter at least one tread depth.");
        const cur = store.view.get("tire_set", set.key) || set;
        const tread = [...(cur.body.tread || []), { date: txt(x.date), depth_m: depth }];
        await saved([op("tire_set", cur.key, { ...cur.body, tread }, cur)], "Tread depth saved");
      }),
      g = formGrid(f);
    x.date = field(g, "Date", "date", M.today(), "date", { required: true, wide: true });
    for (const i of M.shownCorners()) x[M.corners[i]] = field(g, M.corners[i] + " (32nds in)", "depth_" + M.corners[i], "", "number", { min: 0 });
  }
  function retireForm(set) {
    const x = {};
    const f = openDialog("Retire " + tireName(set), "Retire set", async () => {
        const cur = store.view.get("tire_set", set.key) || set;
        await saved([op("tire_set", cur.key, { ...cur.body, retired: txt(x.date), retire_note: txt(x.note) }, cur)], "Tire set retired");
      }),
      g = formGrid(f);
    x.date = field(g, "Retired on", "retired", M.today(), "date", { required: true });
    x.note = field(g, "Retire note", "retire_note", "", "textarea", { wide: true });
  }
  function closeDialog(clear = true) {
    if (clear && draftId) uiPref("draft." + draftId, "");
    draftId = "";
    $("dialog").close();
    dialogBusy = false;
  }
  function openDialog(title, submitName, submit) {
    if ($("dialog").open) closeDialog(false);
    $("dialogTitle").textContent = title;
    $("formError").textContent = "";
    $("fields").replaceChildren();
    $("formButtons").replaceChildren();
    const submitButton = el("button", submitName || "Done", "primary");
    submitButton.type = "submit";
    if (submitName) $("formButtons").append(submitButton);
    $("formButtons").append(act(submitName ? "Cancel" : "Close", () => closeDialog()));
    $("form").onsubmit = async (e) => {
      e.preventDefault();
      if (dialogBusy) return;
      dialogBusy = true;
      submitButton.disabled = true;
      $("formError").textContent = "";
      try {
        if (submit) await submit();
        closeDialog();
        render();
      } catch (err) {
        $("formError").textContent = err.message;
      } finally {
        dialogBusy = false;
        submitButton.disabled = false;
      }
    };
    $("dialog").showModal();
    return $("fields");
  }
  function formGrid(parent) {
    const g = el("div", null, "grid");
    parent.append(g);
    return g;
  }
  function field(grid, label, name, value = "", type = "text", opts = {}) {
    const wrap = el("label", null, "field" + (opts.wide ? " wide" : ""));
    wrap.append(el("span", label));
    let input;
    if (type === "select") {
      input = el("select");
      for (const [v, t] of opts.items || []) opt(input, v, t);
    } else if (type === "textarea") input = el("textarea");
    else {
      input = el("input");
      input.type = type;
      if (type === "number") {
        input.step = opts.step ?? "any";
        if (opts.min !== undefined) input.min = opts.min;
      }
    }
    input.name = name;
    input.value = value ?? "";
    if (opts.required) input.required = true;
    if (opts.placeholder) input.placeholder = opts.placeholder;
    wrap.append(input);
    if (opts.help) wrap.append(el("small", opts.help));
    grid.append(wrap);
    return input;
  }
  const txt = (f) => f.value.trim();
  const number = (f) => f.value === "" ? null : Number(f.value);
  function op(type, key, b, old = null) {
    return { id: M.uid(), type, key: key || M.uid(), parent: old?.id || "", body: b };
  }
  function namedDraft(name) {
    draftId = store.config.id + "." + name;
    const form = $("form"), raw = uiPref("draft." + draftId);
    let val;
    try {
      val = JSON.parse(raw || "null");
    } catch {}
    if (val) {
      for (const input of form.elements) {
        if (input.name && Object.hasOwn(val, input.name)) input.value = val[input.name];
      }
    }
    form.oninput = () => {
      if (!draftId) return;
      const saved = {};
      for (const input of form.elements) {
        if (input.name && input.type !== "password" && input.type !== "file") {
          saved[input.name] = input.value;
        }
      }
      uiPref("draft." + draftId, JSON.stringify(saved));
    };
  }
  async function saved(ops, message) {
    await store.save(ops);
    notice(message + (store.status.startsWith("NOT CONNECTED") ? " · saved on device; host pending" : ""));
  }
  function vehicleForm(old = null) {
    const b = old?.body || {}, fields = {}, key = old?.key || M.uid();
    let readExtra = null;
    const f = openDialog(old ? "Edit vehicle" : "Add vehicle", "Save vehicle", async () => {
        const body = {
          ...b,
          name: txt(fields.name),
          year: txt(fields.year),
          make: txt(fields.make),
          model: txt(fields.model),
          trim: txt(fields.trim),
          segment: txt(fields.segment) || "original",
          ...(readExtra ? readExtra() : {}),
        };
        const ops = [op("vehicle", key, body, old)];
        if (!old && fields.miles.value !== "") {
          ops.push(
            op("reading", "", {
              vehicle: key,
              date: txt(fields.date),
              miles: number(fields.miles),
              segment: body.segment,
              note: "Opening odometer",
            }),
          );
        }
        await saved(ops, "Vehicle saved");
        changeVehicle(key);
        sectionFor("Due");
      }),
      g = formGrid(f);
    fields.name = field(g, "Display name", "name", b.name, "text", { required: true, wide: true });
    for (const k of ["year", "make", "model", "trim"]) {
      fields[k] = field(g, k[0].toUpperCase() + k.slice(1), k, b[k]);
    }
    if (variant.vehicleFields) readExtra = variant.vehicleFields(g, b);
    fields.segment = field(g, "Current odometer segment", "segment", b.segment || "original", "text", {
      wide: true,
      help: "Start a new segment when an odometer is replaced or reset.",
    });
    if (!old) {
      fields.miles = field(g, "Opening odometer (mi)", "miles", "", "number", { min: 0 });
      fields.date = field(g, "Reading date", "date", M.today(), "date", { required: true });
      f.append(
        toolbar(
          act("Download blank CSV", downloadTemplate, "linebutton"),
          act("Import vehicle CSV", csvImport, "linebutton"),
        ),
      );
    }
    namedDraft("vehicle." + (old?.key || "new"));
  }
  function readingForm(old = null) {
    const b = old?.body || {}, v = selected, cur = M.latestReading(store.view, v), fields = {};
    const f = openDialog(old ? "Edit odometer reading" : "Record odometer", "Save reading", async () => {
        const segment = txt(fields.segment) || "original",
          ops = [
            op("reading", old?.key, {
              ...b,
              vehicle: v,
              date: txt(fields.date),
              miles: number(fields.miles),
              segment,
              note: txt(fields.note),
            }, old),
          ];
        if (fields.current.checked && segment !== cur.segment) {
          const car = store.view.get("vehicle", v);
          ops.push(op("vehicle", v, { ...car.body, segment }, car));
        }
        await saved(ops, "Odometer saved");
      }),
      g = formGrid(f);
    fields.date = field(g, "Reading date", "date", b.date || M.today(), "date", { required: true });
    fields.miles = field(g, "Odometer (mi)", "miles", b.miles, "number", { required: true, min: 0 });
    fields.segment = field(g, "Odometer segment", "segment", b.segment || cur.segment, "text", {
      required: true,
      wide: true,
    });
    fields.note = field(g, "Note", "note", b.note, "textarea", { wide: true });
    const cb = el("label", null, "check");
    fields.current = el("input");
    fields.current.type = "checkbox";
    cb.append(fields.current, document.createTextNode("Use this segment for current mileage"));
    f.append(cb);
    namedDraft("reading." + (old?.key || v));
  }
  function serviceForm(old = null, taskKey = "", job = null) {
    const b = old?.body || {}, v = selected, fields = {}, rows = [], cat = partsFor();
    let addLine;
    const f = openDialog(
        old ? "Edit service" : job ? "Complete repair job" : "Log service",
        "Save service",
        async () => {
          const pieces = [];
          for (const r of rows) {
            if (!r.select.isConnected || !r.select.value) continue;
            const qty = Number(r.qty.value);
            if (!Number.isFinite(qty) || qty <= 0) throw Error("Enter a positive quantity for each part.");
            pieces.push({ part: r.select.value, qty });
          }
          const status = txt(fields.status),
            body = {
              ...b,
              vehicle: v,
              work: txt(fields.work),
              date: txt(fields.date),
              odometer: number(fields.odo),
              segment: txt(fields.segment) || "original",
              status,
              task: txt(fields.task),
              parts: pieces,
              note: txt(fields.note),
            };
          const key = old?.key || M.uid(), ops = [op("service", key, body, old)];
          if (job) {
            ops[0].body.job = job.key;
            if (status === "done") {
              ops.push(op("job", job.key, { ...job.body, status: "done", service: key }, job));
            }
          }
          await saved(ops, "Service saved");
        },
      ),
      g = formGrid(f);
    fields.work = field(
      g,
      "Work performed or observed",
      "work",
      b.work || job?.body.name || store.view.get("task", taskKey)?.body.name || "",
      "text",
      { required: true, wide: true },
    );
    fields.date = field(g, "Service date", "date", old ? b.date : M.today(), "date", {
      help: old && b.dateText ? asText(b.dateText) : "",
    });
    fields.odo = field(g, "Odometer (mi)", "odometer", b.odometer, "number", { min: 0 });
    fields.status = field(g, "Record type", "status", b.status || "done", "select", {
      items: [["done", "Completed work"], ["observation", "Observation"], ["planned", "Planned work"]],
    });
    fields.segment = field(
      g,
      "Odometer segment",
      "segment",
      b.segment || M.latestReading(store.view, v).segment,
      "text",
      { required: true },
    );
    fields.task = field(g, "Scheduled task fulfilled", "task", b.task || taskKey, "select", {
      wide: true,
      items: [["", "None"], ...per("task").map((o) => [o.key, o.body.name])],
    });
    fields.note = field(g, "Notes", "note", b.note, "textarea", { wide: true });
    f.append(el("h3", "Parts used"));
    const lines = el("div");
    f.append(lines);
    addLine = (id = "", qty = 1) => {
      const group = el("div", null, "partsline"), select = el("select"), num = el("input");
      select.setAttribute("aria-label", "Part");
      opt(select, "", "Select part");
      cat.forEach((o) =>
        opt(select, o.key, (o.body.name || "Part") + (o.body.number ? " · " + o.body.number : ""))
      );
      if (id && !cat.some((o) => o.key === id)) opt(select, id, store.view.get("part", id)?.body.name || id);
      select.value = id;
      num.type = "number";
      num.min = "0.000001";
      num.step = "any";
      num.value = qty;
      num.setAttribute("aria-label", "Quantity");
      group.append(select, num, act("Remove", () => group.remove()));
      lines.append(group);
      rows.push({ select, qty: num });
    };
    if (Array.isArray(b.parts)) b.parts.forEach((x) => addLine(x.part, x.qty));
    f.append(act("Add part used", () => addLine(), "linebutton"));
    if (!cat.length) f.append(note("Add a part in Parts to record its use."));
    if (b.source) f.append(note(asText(b.source)));
    namedDraft("service." + (old?.key || job?.key || taskKey || v));
  }
  function taskForm(old = null) {
    const b = old?.body || {}, v = selected, fields = {};
    const f = openDialog(old ? "Edit maintenance task" : "Add maintenance task", "Save task", async () => {
        const body = {
          ...b,
          vehicle: v,
          name: txt(fields.name),
          months: number(fields.months),
          miles: number(fields.miles),
          firstDate: txt(fields.firstDate),
          firstMiles: number(fields.firstMiles),
          baselineDate: txt(fields.baselineDate),
          baselineMiles: number(fields.baselineMiles),
          runs: number(fields.runs),
          events: number(fields.events),
          heat_cycles: number(fields.heat_cycles),
          segment: txt(fields.segment) || "original",
          note: txt(fields.note),
        };
        if (
          !(body.months > 0 || body.miles > 0 || body.firstDate || M.numeric(body.firstMiles) || body.runs > 0 ||
            body.events > 0 || body.heat_cycles > 0)
        ) {
          throw Error("Enter a due date, due odometer, or recurring interval.");
        }
        await saved([op("task", old?.key, body, old)], "Maintenance task saved");
      }),
      g = formGrid(f);
    fields.name = field(g, "Task", "name", b.name, "text", { required: true, wide: true });
    fields.months = field(g, "Repeat every (months)", "months", b.months, "number", { min: 1, step: 1 });
    fields.miles = field(g, "Repeat every (mi)", "miles", b.miles, "number", { min: 0.00001 });
    fields.runs = field(g, "Repeat every (runs)", "runs", b.runs, "number", { min: 1, step: 1 });
    fields.events = field(g, "Repeat every (events)", "events", b.events, "number", { min: 1, step: 1 });
    fields.heat_cycles = field(g, "Repeat every (heat cycles)", "heat_cycles", b.heat_cycles, "number", {
      min: 1,
      step: 1,
      help: "Runs, events and heat cycles count from the car's events after the last service (or the baseline date).",
    });
    fields.firstDate = field(g, "First due date", "firstDate", b.firstDate, "date");
    fields.firstMiles = field(g, "First due odometer (mi)", "firstMiles", b.firstMiles, "number", { min: 0 });
    fields.baselineDate = field(g, "Baseline service date", "baselineDate", b.baselineDate, "date");
    fields.baselineMiles = field(
      g,
      "Baseline service odometer (mi)",
      "baselineMiles",
      b.baselineMiles,
      "number",
      { min: 0 },
    );
    fields.segment = field(
      g,
      "Baseline odometer segment",
      "segment",
      b.segment || M.latestReading(store.view, v).segment,
      "text",
      { wide: true },
    );
    fields.note = field(g, "Conditions or reference", "note", b.note, "textarea", { wide: true });
    namedDraft("task." + (old?.key || v));
  }
  function specForm(old = null) {
    const b = old?.body || {}, v = selected, x = {};
    const f = openDialog(old ? "Edit specification" : "Add specification", "Save specification", async () => {
        const body = { ...b, vehicle: v };
        for (const k of Object.keys(x)) body[k] = txt(x[k]);
        await saved([op("spec", old?.key, body, old)], "Specification saved");
      }),
      g = formGrid(f);
    x.name = field(g, "Component or setting", "name", b.name, "text", { required: true, wide: true });
    x.category = field(g, "Category", "category", b.category);
    x.confidence = field(g, "Verification", "confidence", b.confidence || "UNVERIFIED", "text", {
      required: true,
    });
    x.value = field(g, "Value", "value", asText(b.value));
    x.unit = field(g, "Unit", "unit", b.unit);
    x.note = field(g, "Conditions and original wording", "note", asText(b.note), "textarea", { wide: true });
    x.source = field(g, "Source or manual page", "source", asText(b.source), "text", { wide: true });
    namedDraft("spec." + (old?.key || v));
  }
  function jobForm(old = null) {
    const b = old?.body || {}, v = selected, x = {};
    const f = openDialog(old ? "Edit repair job" : "Add repair job", "Save job", async () => {
        const body = { ...b, vehicle: v };
        for (const k of Object.keys(x)) body[k] = txt(x[k]);
        await saved([op("job", old?.key, body, old)], "Repair job saved");
      }),
      g = formGrid(f);
    x.name = field(g, "Job", "name", b.name, "text", { required: true, wide: true });
    const states = ["open", "in progress", "waiting for parts", "done"];
    if (b.status && !states.includes(b.status)) states.push(b.status);
    x.status = field(g, "Status", "status", b.status || "open", "select", {
      wide: true,
      items: states.map((s) => [s, s]),
    });
    for (
      const [k, t] of [["symptoms", "Symptoms"], ["checks", "Diagnostic checks and procedure"], [
        "parts",
        "Parts needed",
      ], ["note", "Notes and references"]]
    ) x[k] = field(g, t, k, asText(b[k]), "textarea", { wide: true });
    namedDraft("job." + (old?.key || v));
  }
  function partForm(old = null) {
    const b = old?.body || {}, v = selected, x = {}, vehicles = [];
    const f = openDialog(old ? "Edit part" : "Add part", "Save part", async () => {
        const list = vehicles.filter((r) => r.c.checked).map((r) => r.id),
          key = old?.key || M.uid(),
          body = {
            ...b,
            name: txt(x.name),
            number: txt(x.number),
            unit: txt(x.unit) || "ea",
            vehicles: list,
            note: txt(x.note),
          },
          ops = [op("part", key, body, old)];
        if (!old && x.count.value !== "") {
          ops.push(
            op("stock", "", {
              part: key,
              qty: number(x.count),
              date: M.today(),
              note: "Opening count",
              kind: "count",
            }),
          );
        }
        await saved(ops, "Part saved");
      }),
      g = formGrid(f);
    x.name = field(g, "Part name", "name", b.name, "text", { required: true, wide: true });
    x.number = field(g, "Manufacturer or part number", "number", b.number);
    x.unit = field(g, "Stock unit", "unit", b.unit || "ea", "text", { required: true });
    if (!old) {
      x.count = field(g, "Counted on shelf", "count", "", "number", {
        min: 0,
        wide: true,
        help: "Leave empty until counted. Enter 0 for a verified empty shelf.",
      });
    }
    x.note = field(g, "Notes", "note", b.note, "textarea", { wide: true });
    f.append(el("h3", "Fits vehicles"));
    for (const car of store.view.all("vehicle")) {
      const label = el("label", null, "check"), c = el("input");
      c.type = "checkbox";
      c.checked = old ? (b.vehicles || []).includes(car.key) : car.key === v;
      label.append(c, document.createTextNode(car.body.name));
      f.append(label);
      vehicles.push({ id: car.key, c });
    }
    namedDraft("part." + (old?.key || v));
  }
  function stockForm(part) {
    const before = M.balance(store.view, part.key), x = {};
    const f = openDialog("Adjust " + part.body.name, "Save stock", async () => {
      const kind = x.kind.value, n = number(x.qty);
      if (n === null || (kind === "count" && n < 0)) throw Error("Enter a valid quantity.");
      const basis = M.balance(store.view, part.key), qty = kind === "count" ? n - basis.total : n;
      await saved([
        op("stock", "", {
          part: part.key,
          qty,
          date: txt(x.date),
          kind,
          note: txt(x.note) ||
            (kind === "count" ? "Counted " + n + " " + (part.body.unit || "ea") : "Stock movement"),
        }),
      ], "Stock saved");
    });
    f.append(el("p", "On hand: " + (before.known ? mfmt(before.total) : "Not counted"), "secondary"));
    const g = formGrid(f);
    x.kind = field(g, "Entry", "kind", "count", "select", {
      items: [["count", "Count currently on shelf"], ["change", "Quantity received (+) or removed (−)"]],
    });
    x.qty = field(g, "Quantity (" + (part.body.unit || "ea") + ")", "qty", "", "number", { required: true });
    x.date = field(g, "Date", "date", M.today(), "date", { required: true });
    x.note = field(g, "Reason", "note", "", "text");
    namedDraft("stock." + part.key);
  }
  function stopReplay() {
    if (replayStop) {
      replayStop();
      replayStop = null;
    }
  }
  function captureFrames(key) {
    return store.view.all("chunk").filter((o) => o.body.capture === key).sort((a, b) =>
      Number(a.body.seq) - Number(b.body.seq)
    ).flatMap((o) => o.body.frames || []);
  }
  function frameLine(f) {
    if (f.kind) {
      return f.ts + "  " + f.kind.toUpperCase() + (f.count != null ? " " + f.count : "") +
        (f.message ? " · " + f.message : "");
    }
    const bits = Number(f.flags),
      flags = f.fd
        ? " flags 0x" + bits.toString(16).toUpperCase().padStart(2, "0") +
          (bits & 1 ? " BRS" : "") + (bits & 2 ? " ESI" : "") + (bits & 4 ? " FDF" : "")
        : "";
    return f.ts + " " + f.clock + (f.adapterMs != null ? " adapter " + f.adapterMs + " ms" : "") + "  " +
      (f.ext ? "EXT " : "STD ") +
      Number(f.id).toString(16).toUpperCase().padStart(f.ext ? 8 : 3, "0") + "  " + (f.fd ? "FD" : "CAN") +
      (f.rtr ? " RTR" : "") + (f.err ? " ERR" : "") + flags + "  DLC " + f.dlc + " LEN " + f.len + "  " +
      (String(f.data || "").match(/.{1,2}/g) || []).join(" ");
  }
  async function pollReceiver(silent = false) {
    if (offline) return;
    if (!store.canEndpoint()) {
      receiver = null;
      receiverError = "No receiver selected.";
      return;
    }
    try {
      receiver = await store.canRequest("/api/can/status");
      await store.fetchCaptures();
      receiverError = "";
    } catch (err) {
      receiver = null;
      receiverError = err.message;
    }
    if (!silent && tab === "CAN" && !$("dialog").open && !replayStop) render();
  }
  function drawCAN() {
    heading(
      "CAN recordings",
      ...(offline ? [act("Import raw log", canImport, "primary")] : [
        act("Choose receiver", receiverForm),
        act("Import raw log", canImport),
        act("Record CAN", () => recordForm(), "primary"),
      ]),
    );
    const msg = receiver?.active
      ? "Recording · " + receiver.interface + " · " + mfmt(receiver.frames) + " frames"
      : receiver?.error || receiverError || "Receiver idle";
    if (!offline) section.append(el("p", msg, "statusline"));
    const verificationKey = "physical-can-" + selected;
    const confirmation = store.view.get("note", verificationKey);
    const verifiedLog = confirmation && store.view.get("capture", confirmation.body.capture);
    if (!offline) section.append(note(verifiedLog && verifiedLog.body.vehicle === selected
      ? "Physical capture confirmed · " + verifiedLog.body.interface + " · " + verifiedLog.body.started
      : "Physical capture · UNVERIFIED"));
    if (receiver?.active) {
      section.append(act("Stop recording", async () => {
        await store.canRequest("/api/can/stop", {});
        await store.sync();
        await pollReceiver();
        notice("Receiver stopped");
      }));
    }
    const sessions = per("capture").sort((a, b) => M.cmp(b.body.started || "", a.body.started || ""));
    const rows = sessions.map(
      (o) => [
        cell(o.body.name || o.key, o.body.started),
        cell(
          o.body.interface || "Unknown",
          o.body.job ? store.view.get("job", o.body.job)?.body.name || "Repair job" : "",
        ),
        cell(o.body.status || "Saved", o.body.error || ""),
        act("View log", () => {
          captureKey = o.key;
          frameOffset = null;
          stopReplay();
          render();
        }, "linebutton"),
      ],
    );
    section.append(
      table(["Recording", "Interface / job", "Status", ""], rows, "No recordings for this vehicle."),
    );
    if (!captureKey && receiver?.active && sessions.some((o) => o.key === receiver.capture)) {
      captureKey = receiver.capture;
    }
    const record = sessions.find((o) => o.key === captureKey);
    if (!record) return;
    const hardwareSession = record.body.status !== "imported" && record.body.status !== "recording" &&
      record.body.frames > 0 && /^(can:|slcan:)/.test(record.body.interface) &&
      !/^can:(vcan|vxcan)/.test(record.body.interface);
    if (hardwareSession && verifiedLog?.key !== record.key) {
      section.append(act("Confirm vehicle capture", () => {
        const fields = openDialog("Confirm physical CAN capture", "Confirm capture", async () => {
          await saved([op("note", verificationKey, {vehicle:selected, capture:record.key, confirmed:M.today()}, confirmation)], "Physical capture confirmed");
        });
        fields.append(note("Confirm that " + record.body.interface + " was connected to " + chosen().body.name +
          " when it recorded this session on " + record.body.started + "."));
      }));
    }
    const frames = captureFrames(captureKey), p = el("pre", null, "frame");
    p.id = "frameView";
    p.setAttribute("aria-label", "Raw CAN frames");
    const maxStart = Math.max(0, frames.length - 150),
      start = frameOffset === null ? maxStart : Math.min(frameOffset, maxStart),
      page = frames.slice(start, start + 150);
    p.textContent = page.map(frameLine).join("\n") || "Waiting for frames.";
    const controls = toolbar();
    if (frames.length > 150) {
      const move = (label, offset, disabled) => {
        const b = act(label, () => {
          frameOffset = offset;
          stopReplay();
          render();
        });
        b.disabled = disabled;
        controls.append(b);
      };
      move("Earlier frames", Math.max(0, start - 150), start === 0);
      move("Later frames", Math.min(maxStart, start + 150), start >= maxStart);
      move("Follow latest", null, frameOffset === null);
    }
    section.append(
      el("h3", record.body.name || "Raw log"),
      toolbar(
        act("Replay in viewer", () => play(frames, p)),
        act("Stop replay", stopReplay),
        act("Export raw log", async () => {
          if (!window.ScheduleCAN) throw Error("CAN log decoder is unavailable.");
          const b = record.body;
          await writeFile(
            "schedule-can-" + record.key + ".jsonl",
            ScheduleCAN.encodeLog({
              interface: b.interface || "unknown",
              name: b.name || "CAN",
              started: b.started || "",
            }, frames),
            "application/x-ndjson",
          );
        }),
      ),
      el(
        "p",
        mfmt(frames.length) + " frames and markers" +
          (page.length ? " · showing " + mfmt(start + 1) + "–" + mfmt(start + page.length) : ""),
        "secondary",
      ),
      controls,
      p,
    );
  }
  function play(frames, p) {
    stopReplay();
    if (!frames.length) return;
    let index = 0, timer, lastTs = Number(frames[0].ts), lines = [];
    const tick = () => {
      const next = frames[index++];
      if (!next) {
        replayStop = null;
        return;
      }
      lines.push(frameLine(next));
      if (lines.length > 150) lines.shift();
      p.textContent = lines.join("\n");
      p.scrollTop = p.scrollHeight;
      if (index < frames.length) {
        const t = Number(frames[index].ts);
        timer = setTimeout(tick, Math.min(2147483647, Math.max(0, (t - lastTs) * 1000)));
        lastTs = t;
      } else replayStop = null;
    };
    replayStop = () => clearTimeout(timer);
    tick();
  }
  function receiverForm() {
    const cfg = store.config, x = {};
    const f = openDialog("Choose CAN receiver", "Pair receiver", async () => {
        await store.bindReceiver(txt(x.address), txt(x.token));
        await pollReceiver(true);
        notice("Receiver paired");
      }),
      g = formGrid(f);
    x.address = field(g, "Schedule receiver address", "address", cfg.receiver || cfg.endpoint || "", "url", {
      required: true,
      wide: true,
    });
    x.token = field(g, "Receiver pairing key", "token", cfg.receiverToken || "", "password", { wide: true });
    f.append(
      note(
        "The garage data mode stays the same. Starting a recording on another garage sends the selected vehicle and job names to that receiver.",
      ),
    );
    if (cfg.receiver) {
      f.append(act("Use garage host instead", async () => {
        await store.patch({ receiver: "", receiverToken: "" });
        closeDialog();
        await pollReceiver();
      }, "linebutton"));
    }
  }
  async function recordForm(job = "") {
    await pollReceiver(true);
    const v = selected, x = {};
    const f = openDialog("Record CAN", "Start recording", async () => {
        const iface = txt(x.custom) || txt(x.iface);
        if (!iface) throw Error("Choose or enter a monitor interface.");
        const status = await store.record(v, txt(x.job), iface);
        receiver = status;
        captureKey = status.capture || "";
        frameOffset = null;
        sectionFor("CAN");
        await store.sync();
        notice("Receiver recording");
      }),
      g = formGrid(f);
    x.iface = field(g, "Receiver interface", "interface", "", "select", {
      wide: true,
      items: [["", "Select interface"], ...(receiver?.interfaces || []).map((i) => [i.id, i.label || i.id])],
    });
    x.custom = field(g, "Other interface identifier", "custom", "", "text", {
      wide: true,
      placeholder: "can:can0 or slcan:/dev/ttyUSB0",
    });
    x.job = field(g, "Attach to job", "job", job, "select", {
      wide: true,
      items: [["", "Vehicle only"], ...per("job").map((o) => [o.key, o.body.name])],
    });
    f.append(note(receiverError || "The receiver saves locally if this client disconnects."));
    if (store.config.receiver) {
      f.append(
        note("Using " + store.config.receiver + ". Vehicle and job names are added there if missing."),
      );
    }
  }
  async function chooseFile(accept, consume, binary = false) {
    const files = window.scheduleNative?.pickFile ? window.scheduleNative : window.scheduleFiles;
    if (files?.pickFile && !binary) {
      const value = await files.pickFile(accept);
      if (value !== null && value !== undefined) {
        await consume(typeof value === "string" ? value : value.text);
      }
      return;
    }
    const input = el("input");
    input.type = "file";
    input.accept = accept;
    input.style.display = "none";
    input.onchange = async () => {
      const file = input.files[0];
      input.remove();
      if (file) await run(async () => consume(binary ? file : await file.text()));
    };
    input.oncancel = () => input.remove();
    ($("dialog").open ? $("fields") : document.body).append(input);
    input.click();
  }
  async function restoreBackup(destination) {
    const host = store.local && store.local !== "@native" ? store.local : "";
    const finish = async (text) => {
      await store.restore(text, destination);
      selected = "";
      closeDialog();
      render();
      notice("Garage restored");
    };
    if (!host) return chooseFile(".json,application/json", finish);
    return chooseFile(".json,.sqlite3,.db,application/json,application/vnd.sqlite3", async (file) => {
      const header = await file.slice(0, 16).text();
      if (header !== "SQLite format 3\u0000") return finish(await file.text());
      const response = await fetch(host + "/api/read-backup", {
        method: "POST",
        headers: { "Content-Type": "application/vnd.sqlite3", Accept: "application/json" },
        body: file,
        credentials: "omit",
        cache: "no-store",
      });
      const result = await response.json();
      if (!response.ok || result.error) throw Error(result.error || "SQLite backup could not be opened.");
      await finish(JSON.stringify(result));
    }, true);
  }
  async function writeFile(name, text, mime) {
    const files = window.scheduleNative?.saveFile ? window.scheduleNative : window.scheduleFiles;
    if (files?.saveFile) {
      await files.saveFile(name, text, mime);
      return;
    }
    const a = el("a"), url = URL.createObjectURL(new Blob([text], { type: mime }));
    a.href = url;
    a.download = name;
    document.body.append(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 30000);
  }
  async function canImport() {
    const v = selected;
    await chooseFile(".jsonl,.canlog,.ndjson,text/plain", async (text) => {
      if (!window.ScheduleCAN) throw Error("CAN log decoder is unavailable.");
      const { header, frames } = ScheduleCAN.parseLog(text), key = M.uid(), ops = [];
      const chunkSize = 128;
      ops.push(
        op("capture", key, {
          vehicle: v,
          job: "",
          name: header.name,
          interface: header.interface,
          status: "imported",
          started: header.started,
          frames: frames.filter((f) => !f.kind).length,
          chunks: Math.ceil(frames.length / chunkSize),
        }),
      );
      for (let i = 0; i < frames.length; i += chunkSize) {
        ops.push(
          op("chunk", key + "-" + i / chunkSize, {
            capture: key,
            seq: i / chunkSize,
            frames: frames.slice(i, i + chunkSize),
          }),
        );
      }
      await saved(ops, "CAN log imported");
      captureKey = key;
      frameOffset = null;
      sectionFor("CAN");
    });
  }
  async function downloadTemplate() {
    await writeFile("vehicle-template.csv", M.template(variant.templateRows), "text/csv;charset=utf-8");
  }
  async function csvImport() {
    await chooseFile(".csv,text/csv", async (text) => {
      const result = M.vehicleImport(text);
      await saved(result.ops, "Vehicle imported");
      if ($("dialog").open) closeDialog();
      changeVehicle(result.vehicle);
      sectionFor("Due");
    });
  }
  function conflicts(parent) {
    for (const c of store.view.conflicts) {
      const group = el("div", null, "conflict");
      group.append(el("h3", (c.heads[0].body.name || c.heads[0].body.work || c.key) + " · " + c.type));
      c.heads.forEach((h, i) => {
        const details = el("details"),
          summary = el("summary", i === 0 ? "Current version" : "Concurrent version");
        details.append(
          summary,
          el("pre", JSON.stringify(h.body, null, 2)),
          act("Keep this version", async () => {
            const combined = { ...h.body, _resolves: c.heads.filter((x) => x.id !== h.id).map((x) => x.id) };
            await saved([op(c.type, c.key, combined, h)], "Conflict resolved");
            await settings();
          }),
        );
        group.append(details);
      });
      parent.append(group);
    }
  }
  async function settings() {
    const f = openDialog("Garage settings", "", ""), g = formGrid(f);
    const garages = await store.allGarages(), current = store.config;
    const active = field(g, "Garage", "garage", current.id, "select", {
      wide: true,
      items: garages.map((c) => [
        c.id,
        (c.id === current.id
          ? (store.view.all("vehicle").map((o) => o.body.name).slice(0, 3).join(", ") || "Empty garage")
          : (c.label || "Saved garage")) + " · " + c.id.slice(0, 10),
      ]),
    });
    active.onchange = () =>
      run(async () => {
        await store.select(active.value);
        selected = "";
        await store.sync();
        await settings();
        render();
      });
    f.append(toolbar(act(offline ? "Create another garage" : "Create independent garage", async () => {
      await store.fresh();
      selected = "";
      await settings();
      render();
    }, "linebutton")));
    if (variant.settings) variant.settings(f);
    const order = field(g, "Corner order", "cornerOrder", M.cornerOrder(), "select", {
      wide: true,
      items: [["axle", "By axle (LF RF LR RR)"], ["side", "By side (LF LR RF RR)"]],
      help: "The order the four corners are shown and entered in. Records keep the same values either way.",
    });
    order.onchange = () => {
      M.setCornerOrder(order.value);
      render();
    };
    if (!offline) hostControls(f, current);
    f.append(
      el("p", offline ? $("garageStatus").textContent
        : store.status + (store.pending ? " · " + store.pending + " pending changes" : ""), "statusline"),
    );
    f.append(el("hr"), el("h3", "Backups"));
    const backupGrid = formGrid(f),
      destination = field(
        backupGrid,
        "Restore destination",
        "destination",
        current.disk && !store.ops.length ? "current" : "identity",
        "select",
        {
          wide: true,
          items: [["identity", "Open the garage in the backup"], ["current", "Merge into this garage"], [
            "copy",
            "Open a separate independent copy",
          ]],
        },
      );
    f.append(
      toolbar(
        act("Download garage backup", async () =>
          writeFile(
            "schedule-" + store.config.id.slice(0, 12) + ".json",
            await store.backup(),
            "application/json",
          )),
        act("Restore garage backup", () => restoreBackup(destination.value)),
        act("Vehicle CSV template", downloadTemplate),
      ),
    );
    if (current.disk && current.disk !== "@native") {
      const link = el("a", "Download SQLite database");
      link.href = current.disk + "/api/backup";
      link.download = "garage.sqlite3";
      f.append(link);
    }
    if (!offline && store.local && store.local !== "@native") {
      let share;
      try {
        share = await S.request(store.local, "/api/share");
      } catch {}
      if (share) {
        f.append(el("hr"), el("h3", "Host on this desktop"));
        const group = el("div");
        group.append(act(share.enabled ? "Stop LAN sharing" : "Enable LAN sharing", async () => {
          await S.request(store.local, "/api/share", { enabled: !share.enabled });
          await settings();
        }));
        if (share.enabled) {
          group.append(
            el(
              "p",
              (share.url ||
                ((share.host || "") + ((share.host || "").includes("://") ? "" : ":" + share.port))) ||
                "LAN receiver running",
              "mono",
            ),
          );
          if (share.token) {
            const details = el("details"), sum = el("summary", "Show pairing key");
            details.append(sum, el("code", share.token));
            group.append(details);
          }
        }
        f.append(group);
      }
    }
    const held = await store.unconfirmed();
    if (held.length) {
      f.append(el("hr"), el("h3", "Unconfirmed host saves"));
      for (const h of held) {
        const line = el("div", null, "toolbar"),
          name = h.ops[0]?.body?.name || h.ops[0]?.body?.work || h.ops[0]?.type || "Record";
        line.append(
          el("span", name),
          act("Retry same save", async () => {
            await store.confirmHeld(h);
            await settings();
          }),
        );
        if (current.mode !== "direct") {
          line.append(act("Keep in local garage", async () => {
            await store.receive(current.id, h.ops);
            await store.removeSetting(h.name);
            await store.reload();
            await settings();
          }));
        }
        f.append(line);
      }
    }
    if (store.view.conflicts.length) {
      f.append(el("hr"), el("h3", "Conflicting edits"));
      conflicts(f);
    }
  }
  function hostControls(f, current) {
    const controls = formGrid(f),
      mode = field(controls, "Access mode", "mode", current.mode, "select", {
        wide: true,
        items: Object.entries(S.modeNames),
      }),
      address = field(
        controls,
        "Garage host address",
        "host",
        current.endpoint === "@native" ? "" : current.endpoint ||
          ((location.protocol === "http:" || location.protocol === "https:") ? location.origin : ""),
        "url",
        { wide: true, placeholder: "https://garage on your LAN" },
      ),
      token = field(controls, "Pairing key", "token", current.token || "", "password", { wide: true });
    const copy = field(controls, "When the host contains a different garage", "copy", "", "select", {
      wide: true,
      items: [["", "Open the host garage and keep this one"], [
        "copy",
        "Also copy this garage’s records to the host",
      ]],
    });
    const modeStyle = () => {
      const disabled = mode.value === "independent";
      address.disabled = disabled;
      token.disabled = disabled;
      copy.disabled = disabled;
    };
    mode.onchange = modeStyle;
    modeStyle();
    f.append(toolbar(
      act("Apply mode", async () => {
        await store.setMode(mode.value, txt(address) || S.localTarget(), txt(token), copy.value === "copy");
        selected = "";
        await settings();
        render();
        notice("Garage mode saved");
      }, "primary"),
      act("Sync now", async () => {
        await store.sync();
        await settings();
      }),
    ));
  }
  function changeDay(offset) {
    const d = new Date(selectedDay + "T12:00:00Z");
    if (calendarMode === "month") {
      const day = d.getUTCDate();
      d.setUTCDate(1);
      d.setUTCMonth(d.getUTCMonth() + offset);
      const end = new Date(d);
      end.setUTCMonth(end.getUTCMonth() + 1, 0);
      d.setUTCDate(Math.min(day, end.getUTCDate()));
    } else d.setUTCDate(d.getUTCDate() + offset);
    selectedDay = d.toISOString().slice(0, 10);
    render();
  }
  async function refreshCalendar() {
    const endpoint = store.endpoint(), identity = store.config.id;
    if (!endpoint) {
      feed = [];
      badEvents = 0;
      return;
    }
    if (feedGarage === identity && Date.now() - lastFeedAt < 1000) return;
    lastFeedAt = Date.now();
    try {
      const r = await store.remote("/api/events");
      if (store.config.id !== identity) return;
      feed = Array.isArray(r.events) ? r.events.filter((e) => M.day(e.date)) : [];
      badEvents = r.badLines || 0;
      feedGarage = identity;
      if (tab === "Calendar" && !$("dialog").open) drawCalendar(true);
    } catch {
      if (feedGarage !== identity) {
        feed = [];
        badEvents = 0;
      }
    }
  }
  function drawCalendar(replace = false) {
    if (replace) section.replaceChildren();
    const events = feedGarage === store.config.id ? feed.slice() : [];
    for (const car of store.view.all("vehicle")) {
      for (const entry of M.deadlines(store.view, car.key)) {
        if (entry.date) {
          events.push({
            date: entry.date,
            time: "",
            title: entry.task.body.name,
            source: car.body.name,
            key: car.key,
            task: entry.task,
          });
        }
      }
    }
    events.sort((a, b) =>
      M.cmp(a.date, b.date) || M.cmp(a.time || "", b.time || "") ||
      String(a.title).localeCompare(String(b.title))
    );
    heading(
      "Calendar",
      act("Days", () => {
        calendarMode = "days";
        render();
      }),
      act("Month", () => {
        calendarMode = "month";
        render();
      }),
      act("Today", () => {
        selectedDay = M.today();
        render();
      }),
    );
    const d = new Date(selectedDay + "T12:00:00Z"),
      lbl = d.toLocaleDateString(undefined, {
        year: "numeric",
        month: "long",
        ...(calendarMode === "days" ? { day: "numeric" } : {}),
        timeZone: "UTC",
      });
    section.append(
      toolbar(act("Previous", () => changeDay(-1)), el("b", lbl), act("Next", () => changeDay(1))),
    );
    if (calendarMode === "month") {
      const grid = el("div", null, "calgrid"), start = new Date(d);
      start.setUTCDate(1);
      start.setUTCDate(1 - (start.getUTCDay() + 6) % 7);
      for (const weekday of ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]) {
        grid.append(el("span", weekday, "calhead"));
      }
      const keys = new Map();
      for (const e of events) {
        if (!keys.has(e.date)) keys.set(e.date, []);
        keys.get(e.date).push(e);
      }
      for (let i = 0; i < 42; i++) {
        const date = start.toISOString().slice(0, 10), list = keys.get(date) || [], day = start.getUTCDate();
        const button = act("", () => {
          selectedDay = date;
          calendarMode = "days";
          render();
        }, "calday");
        button.setAttribute("aria-label", date + " · " + list.length + " events");
        if (date === M.today()) button.classList.add("today");
        if (start.getUTCMonth() !== d.getUTCMonth()) button.classList.add("outmonth");
        button.append(el("span", day));
        if (list.length) {
          button.append(el("small", list[0].title + (list.length > 1 ? " +" + (list.length - 1) : "")));
        }
        grid.append(button);
        start.setUTCDate(start.getUTCDate() + 1);
      }
      section.append(grid);
    } else {
      const rows = events.filter((e) => e.date >= selectedDay).map((e) => [
        e.date,
        e.time || "All day",
        e.task
          ? act(e.title, () => {
            changeVehicle(e.key);
            sectionFor("Due");
            taskForm(e.task);
          }, "linebutton")
          : e.title,
        e.source || "",
      ]);
      section.append(table(["Date", "Time", "Event", "Source"], rows, "No events from this date."));
    }
    if (badEvents) section.append(el("p", badEvents + " calendar lines could not be read.", "warn"));
  }
  function help() {
    const f = openDialog("Keyboard help");
    f.append(
      table(["Key", "Action"], [
        ["Alt + 1–9", "Select vehicle section"],
        ["Alt + L", "Log service"],
        ["F1 / F12", "Show or close keyboard help"],
        ["Escape", "Close form; draft retained"],
        ["Escape twice", "Close native window where available"],
        ["Y", "Return to Due"],
      ], ""),
    );
  }
  function startUI() {
    $("vehicleSwitch").onchange = (e) => changeVehicle(e.target.value);
    $("logService").onclick = () => run(() => serviceForm());
    $("addVehicle").onclick = () => run(() => vehicleForm());
    $("garageSettings").onclick = () => run(settings);
    $("closeDialog").onclick = () => closeDialog(false);
    $("dialog").addEventListener("cancel", (e) => {
      e.preventDefault();
      closeDialog(false);
    });
    document.addEventListener("keydown", (e) => {
      if (e.key === "Escape" && !e.repeat) {
        const now = performance.now();
        if (helpKey > 0 && now - helpKey <= 500) {
          e.preventDefault();
          if ($("dialog").open) closeDialog(false);
          if (window.scheduleNative?.close) window.scheduleNative.close();
          else window.close();
        }
        helpKey = now;
        return;
      }
      helpKey = 0;
      if (e.key === "F1" || e.key === "F12") {
        e.preventDefault();
        if ($("dialog").open && $("dialogTitle").textContent === "Keyboard help") closeDialog(false);
        else help();
        return;
      }
      if ($("dialog").open || e.target.matches("input,select,textarea")) return;
      if (e.altKey && /[1-9]/.test(e.key) && e.key.length === 1) {
        e.preventDefault();
        sectionFor(tabs[Number(e.key) - 1]);
      }
      if (e.altKey && e.key.toLowerCase() === "l" && shown()) {
        e.preventDefault();
        serviceForm();
      }
      if (e.key.toLowerCase() === "y" && !e.altKey) sectionFor("Due");
    });
    let drawnOn = M.today();
    const wake = () => {
      if (offline && store && !store.pending) { // nothing but this page changes the garage, and a sync reads all of it again
        if (!document.hidden && drawnOn !== M.today()) {
          drawnOn = M.today(); // a new day: what is due changes
          render();
        }
        return;
      }
      if (
        !document.hidden && store &&
        (store.config.disk || store.config.mode !== "independent" || store.hasOpenRecordings())
      ) {
        run(async () => {
          if (store.hasOpenRecordings()) {
            try {
              await store.fetchCaptures();
            } catch (err) {
              receiverError = err.message;
            }
          }
          await store.sync();
          if (tab === "CAN") await pollReceiver();
          if (tab === "Calendar") await refreshCalendar();
        });
      }
    };
    window.addEventListener("online", wake);
    window.addEventListener("resize", () => document.querySelectorAll("#content .scroll").forEach(fitTable));
    document.addEventListener("visibilitychange", wake);
    setInterval(wake, 10000);
    setInterval(() => {
      if (tab === "CAN" && !offline && !document.hidden && !$("dialog").open) {
        run(async () => {
          await pollReceiver(true);
          if (receiver?.active) await store.sync();
          if (!replayStop) render();
        });
      }
    }, 2000);
    if (!offline && "serviceWorker" in navigator && /^(https?:)$/.test(location.protocol)) {
      navigator.serviceWorker.register("./sw.js").catch(() => {});
    }
  }
  async function init() {
    try {
      if (window.scheduleCalendarReady) await window.scheduleCalendarReady.catch(() => {});
      store = await S.open();
      store.onchange = () => {
        if (!replayStop) render();
        else modeStatus();
      };
      tab = tabs.includes(uiPref("tab")) ? uiPref("tab") : variant.home || "Due";
      startUI();
      if (variant.start) {
        variant.start({ el, act, note, toolbar, table, heading, field, formGrid, openDialog, closeDialog, notice, render,
          sectionFor, settings, attachLog, showEvent, store: () => store });
      }
      render();
      if (tab === "Calendar") void refreshCalendar();
      if (new URLSearchParams(location.search).has("add")) vehicleForm();
    } catch (err) {
      section.replaceChildren(
        el("h1", "Garage could not open"),
        el("p", err.message, "error"),
        act("Retry", () => location.reload()),
      );
      $("garageStatus").textContent = "Garage unavailable";
    }
  }
  init();
})();
