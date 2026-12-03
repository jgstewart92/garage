"use strict";
// The Record page: the switches, one large button, what is being recorded, and the recordings on this phone. The phone's side is
// RecordBridge.java (GarageRecorder), which drives the recorder (../recorder). A log goes to a run through app.js's attachLog.
window.GarageRecord = (() => {
  const M = GarageModel;
  const SOURCES = [
    ["motion", "Motion", "acceleration and rotation of the phone"],
    ["location", "Location", "position and speed from the phone's GPS"],
    ["voice", "Voice", "records sound, and marks where you start to speak"],
    ["notice", "Notification", "shows a Stop button while the screen is off"],
  ];
  const REFUSED = {
    location: "Precise location was not allowed, so it stays off.",
    voice: "The microphone was not allowed, so it stays off.",
    notice: "Notifications were not allowed, so it stays off. Recording works without it.",
  };
  const SETTINGS = " To allow it later: the phone's Settings, Apps, Garage, Permissions.";
  const phone = () => window.GarageRecorder;
  const state = () => JSON.parse(phone().state());
  let ui = null, page = null, waiting = "", asked = false;

  const clock = (s) => {
    const t = Math.floor(Number(s) || 0), two = (v) => String(v).padStart(2, "0");
    return (t >= 3600 ? Math.floor(t / 3600) + ":" + two(Math.floor(t / 60) % 60) : Math.floor(t / 60)) + ":" + two(t % 60);
  };
  const size = (b) => b >= 1048576 ? (b / 1048576).toFixed(1) + " MB" : Math.ceil(b / 1024) + " KB";
  const count = (n, one, many = one + "s") => Number(n).toLocaleString("en-US") + " " + (Number(n) === 1 ? one : many);

  // The recorder's report: "key TAB value" lines, then one line a channel, then "note" lines.
  function parse(text) {
    const out = { channels: {}, notes: [] };
    for (const line of String(text || "").split("\n")) {
      const f = line.split("\t");
      if (f[0] === "channel" && f[1] !== "name") out.channels[f[1]] = { written: Number(f[4]), rate: Number(f[3]) };
      else if (f[0] === "note") out.notes.push(f.slice(1).join(" "));
      else if (f[0] !== "channel" && f.length > 1) out[f[0]] = f.slice(1).join(" ");
    }
    return out;
  }
  // What is being recorded, one line a source, from the report itself and not from the switches.
  function sources(r) {
    const c = r.channels, out = [];
    const n = (name) => c[name].written;
    if (c.acceleration_x) out.push("Acceleration: " + count(n("acceleration_x"), "sample"));
    if (c.rotation_x) out.push("Rotation: " + count(n("rotation_x"), "sample"));
    if (c.latitude) out.push(n("latitude") ? "Location: " + count(n("latitude"), "fix", "fixes") : "Location: no fix yet");
    if (r.markers !== undefined) out.push("Voice: " + count(r.markers, "marker"));
    return out;
  }
  const lostText = (r) => count(r.lost || 0, "sample") + " lost" +
    (Number(r.audio_gaps) ? " · sound missing for " + Number(r.audio_gap_s).toFixed(1) + " s" : "");

  // ---- the switches
  const on = (name) => ui.pref("record." + name) === "1";
  function set(name, value) {
    ui.pref("record." + name, value ? "1" : "0");
    if (page) page.switches();
  }
  function flip(name) {
    say("");
    if (on(name)) return set(name, false);
    if (name === "motion" || phone().allow(name)) return set(name, true);
    waiting = name; // the phone asks; garageAllowed has the answer
  }
  window.garageAllowed = (name, yes) => {
    if (waiting === name) waiting = "";
    set(name, yes);
    if (!yes) say(REFUSED[name] + SETTINGS);
  };
  const say = (text) => {
    if (page) page.message.textContent = text;
  };

  // ---- recording
  function press(s) {
    say("");
    if (s.recording) {
      phone().stop();
      return;
    }
    if (!on("motion") && !on("location") && !on("voice")) throw Error("Turn on motion, location or voice first.");
    const wrong = phone().start(on("motion"), on("location"), on("voice"));
    if (wrong) throw Error(wrong);
  }
  function tick() {
    if (!phone() || document.hidden) return;
    const s = state(), r = parse(s.report), here = page && page.box.isConnected;
    ui.line(s.recording && !here ? "Recording " + clock(r.elapsed_s) : ""); // not on this page: it would push the Stop button down
    if (!here) {
      page = null;
      return;
    }
    const was = page.was;
    page.was = s.recording;
    page.go.textContent = s.recording ? "Stop" : "Start recording";
    page.go.classList.toggle("stop", s.recording);
    if (was !== s.recording) page.switches();
    page.now.replaceChildren();
    if (s.recording) {
      page.now.append(ui.el("div", clock(r.elapsed_s), "clock"));
      sources(r).forEach((t) => page.now.append(ui.el("p", t)));
    } else if (r.state) {
      page.now.append(ui.el("p", (r.state === "failed" ? "Stopped by itself after " : "Recorded ") + clock(r.elapsed_s) + "."));
      if (r.reason) page.now.append(ui.el("p", r.reason, "bad"));
    }
    if (r.state) page.now.append(ui.el("p", lostText(r), Number(r.lost) || Number(r.audio_gaps) ? "lost bad" : "lost"));
    r.notes.forEach((t) => page.now.append(ui.el("p", t, "bad")));
    if (was !== s.recording) page.list();
  }

  // ---- the recordings
  const attached = (rec) => {
    const view = ui.store().view;
    for (const ev of view.all("event")) {
      for (const run of ev.body.runs || []) {
        const lg = run.logger && view.get("logger", run.logger);
        if (lg && lg.body.recorded && rec.start && lg.body.start === rec.start) return { ev, run };
      }
    }
    return null;
  };
  const eventName = (ev) =>
    [ev.body.date, [ev.body.club, ev.body.site].filter(Boolean).join(", "), ui.store().view.get("vehicle", ev.body.vehicle)?.body.name]
      .filter(Boolean).join(" · ");
  function entry(rec) {
    const box = ui.el("div", null, "recording"), at = attached(rec), facts = [];
    box.dataset.name = rec.name;
    facts.push(rec.elapsed_s === null ? "length not known" : clock(rec.elapsed_s));
    if (rec.sound >= 0) facts.push(rec.markers === null ? "markers not counted yet" : count(rec.markers, "voice marker"));
    if (rec.lost) facts.push(count(rec.lost, "sample") + " lost");
    facts.push((rec.log >= 0 ? "log " + size(rec.log) : "no log") + (rec.sound >= 0 ? ", sound " + size(rec.sound) : ""));
    box.append(
      ui.el("b", rec.name),
      ui.note((rec.start || "").slice(0, 16).replace("T", " ") + " · " + facts.join(" · ")),
      ui.note(at ? "On run " + (at.run.n ?? "—") + " of " + eventName(at.ev) : "Not on a run"),
    );
    if (rec.state === null) box.append(ui.el("p", "Cut off: the app or the phone stopped while it ran. What was recorded until then is here.", "bad"));
    if (rec.state === "failed") box.append(ui.el("p", "Stopped by itself: " + (rec.reason || "no reason given"), "bad"));
    const bar = ui.toolbar();
    if (rec.log >= 0) bar.append(ui.act(at ? "Put on another run" : "Put on a run", () => attach(rec)));
    bar.append(
      ui.act("Share", () => {
        const wrong = phone().share(rec.name);
        if (wrong) throw Error(wrong);
      }),
      ui.act("Rename", () => rename(rec)),
      ui.act("Delete", () => remove(rec, at)),
    );
    box.append(bar);
    return box;
  }
  function rename(rec) {
    const f = ui.openDialog("Rename recording", "Rename", async () => {
      const to = name.value.trim().replace(/\s+/g, "-");
      const wrong = phone().rename(rec.name, to);
      if (wrong) throw Error(wrong);
      if (page) page.list();
    });
    const name = ui.field(ui.formGrid(f), "Name", "name", rec.name, "text", {
      required: true,
      wide: true,
      help: "Letters, digits, dots, dashes and underscores. A space becomes a dash.",
    });
  }
  function remove(rec, at) {
    const f = ui.openDialog("Delete recording?", "Delete", async () => {
      const wrong = phone().remove(rec.name);
      if (wrong) throw Error(wrong);
      if (page) page.list();
    });
    f.append(
      ui.el("p", rec.name),
      ui.el("p", "This deletes its log" + (rec.sound >= 0 ? " and its sound" : "") + " from this phone. It cannot be undone."),
    );
    if (at) f.append(ui.el("p", "Run " + (at.run.n ?? "—") + " keeps the copy of the log that was put on it."));
  }

  // ---- onto a run
  async function read(rec) {
    const p = phone();
    p.open(rec.name);
    for (;;) {
      const text = p.opened();
      if (text) {
        const got = JSON.parse(text);
        if (got.error) throw Error(got.error);
        return got;
      }
      await new Promise((done) => setTimeout(done, 100));
    }
  }
  async function put(rec, ev, index) {
    const got = await read(rec), pieces = [];
    for (let k = 0, s; (s = phone().piece(k)); k++) pieces.push(s);
    phone().close();
    await ui.attachLog(ev, index, pieces, {
      name: rec.name,
      recorded: true,
      bytes: got.bytes,
      source: got.source,
      state: got.state,
      start: got.start,
      markers: rec.sound >= 0 || got.markers.length ? got.markers : null, // no sound was recorded: no list, not an empty one
      lost: got.lost,
      thinned_s: got.step_s || null,
      summary: {
        rows: got.rows,
        duration_s: rec.elapsed_s === null ? got.last_s : rec.elapsed_s,
        distance_m: null,
        top_speed_ms: got.top_speed_ms,
        peak_lat_ms2: null, // the phone's own axes are not the car's
        peak_long_ms2: null,
        start: got.start,
      },
    }, "Recording put on the run" + (got.step_s
      ? ". Its log is long (" + size(got.bytes) + "): the run has a thinned copy of " + size(got.kept) + " with every marker; the recording keeps every sample"
      : ""));
  }
  function attach(rec) {
    const view = ui.store().view;
    const cars = new Set(view.all("vehicle").filter(ui.fits).map((o) => o.key));
    const events = view.all("event").filter((o) => cars.has(o.body.vehicle)).sort((a, b) =>
      M.cmp(b.body.date || "", a.body.date || "") || M.cmp(b.key, a.key)
    );
    if (!events.length) throw Error("Add an event first, on the Events page. Then put the recording on one of its runs.");
    const busy = ui.el("p", "", "secondary");
    const f = ui.openDialog("Put on a run", "Put on this run", async () => {
      busy.textContent = "Reading the log…";
      try {
        await put(rec, view.get("event", event.value), run.value === "new" ? null : Number(run.value));
      } finally {
        busy.textContent = "";
      }
      ui.showEvent(event.value);
    });
    const g = ui.formGrid(f), here = document.getElementById("vehicleSwitch").value;
    const event = ui.field(g, "Event", "event", (events.find((o) => o.body.vehicle === here) || events[0]).key, "select", {
      wide: true,
      items: events.map((o) => [o.key, eventName(o)]),
    });
    const run = ui.field(g, "Run", "run", "", "select", { wide: true });
    const fill = () => {
      const runs = view.get("event", event.value).body.runs || [];
      const items = [["new", "A new run"], ...runs.map((r, i) => [
        String(i),
        "Run " + (r.n ?? "—") + (M.numeric(r.raw_s) ? " (" + Number(r.raw_s).toFixed(3) + " s)" : "") +
        (r.logger ? ": replaces the log it has" : ""),
      ])];
      run.replaceChildren(...items.map(([v, t]) => {
        const o = ui.el("option", t);
        o.value = v;
        return o;
      }));
    };
    event.onchange = fill;
    fill();
    f.append(ui.el("p", rec.name), busy);
  }

  function draw(section) {
    const box = ui.el("div", null, "record");
    section.append(ui.el("h1", "Record"), box);
    if (!phone()) {
      box.append(ui.el("p", "Recording is part of the Android app.", "empty"));
      return;
    }
    const s = state(), rows = new Map(), list = ui.el("div");
    for (const [name, title, what] of SOURCES) {
      if (name === "notice" && !s.askNotice) continue; // before Android 13 the notification needs no permission
      const b = ui.act("", () => flip(name), "switch"), words = ui.el("span"), now = ui.el("span", "", "state");
      b.dataset.source = name;
      b.setAttribute("role", "switch");
      words.append(ui.el("b", title), ui.el("small", what));
      b.append(words, now);
      rows.set(name, [b, now]);
    }
    page = {
      box,
      was: null,
      message: ui.el("p", "", "now bad"),
      now: ui.el("div", null, "now"),
      go: ui.act("Start recording", () => {
        press(state());
        tick();
      }, "go"),
      switches() {
        const running = state().recording;
        for (const [name, [b, now]] of rows) {
          b.setAttribute("aria-checked", String(on(name)));
          now.textContent = on(name) ? "ON" : "OFF";
          b.disabled = running;
        }
      },
      list() {
        const all = JSON.parse(phone().list()).sort((a, b) => M.cmp(b.start || b.name, a.start || a.name));
        list.replaceChildren(...all.map(entry));
        if (!all.length) list.append(ui.el("p", "No recordings on this phone.", "empty"));
      },
    };
    page.message.setAttribute("role", "status");
    // a permission taken back, or given "only this time", turns its switch off: it goes on again by asking again
    if (!s.recording) for (const name of ["location", "voice", "notice"]) if (on(name) && !s[name]) set(name, false);
    const note = ui.note("Everything is off until you turn it on. A recording stays in this app until you share it or delete it; a garage backup has " +
      "the log of a run, and never the sound.");
    box.append(page.go, page.message, page.now, ...[...rows.values()].map(([b]) => b), note, ui.el("h2", "Recordings"), list);
    tick();
  }
  function start(tools) {
    ui = tools;
    if (asked) return;
    asked = true;
    setInterval(tick, 500);
    document.addEventListener("visibilitychange", tick);
  }
  return { start, draw, parse, sources, clock };
})();
