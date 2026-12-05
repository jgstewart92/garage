"use strict";
// The Garage app's own part of the pages: no network, the Today tab first, a scale choice, the guide and the way to the database viewer.
// Loaded before app.js, which reads window.scheduleVariant.
(() => {
  const Guide = GarageGuide, Record = GarageRecord, Today = GarageTodayPage, M = GarageModel, $ = (id) => document.getElementById(id);

  // The scales, by a vehicle's weight, beside a 200 lb person. The edges are our own choice, and kept only here.
  const PERSON_LB = 200, RC_UNDER_LB = 50, FULL_OVER_LB = 800;
  const SCALES = [
    ["rc", "RC", "under " + RC_UNDER_LB + " lb: you carry it (a person is about " + PERSON_LB + " lb)", (lb) => lb < RC_UNDER_LB],
    ["human", "Human scale", RC_UNDER_LB + " to " + FULL_OVER_LB + " lb: the driver is a large part of the weight", (lb) =>
      lb >= RC_UNDER_LB && lb <= FULL_OVER_LB],
    ["full", "Full size", "over " + FULL_OVER_LB + " lb: more than " + FULL_OVER_LB / PERSON_LB + " people", (lb) => lb > FULL_OVER_LB],
    ["all", "All", "every vehicle and every page", () => true],
  ];
  // Guide topics that belong to some scales only. A topic not named here shows at every scale.
  const BIG = ["human", "full"];
  const TOPIC_SCALES = {
    "RC car racing": ["rc"],
    "setup measurement": BIG,
    "tires and wheels": BIG,
    "engine and drivetrain care": BIG,
    "brakes": BIG,
    "safety gear and the car's safety systems": BIG,
    "transport and at-track logistics": BIG,
  };
  const pref = (name, v) => {
    if (v === undefined) return localStorage.getItem("garage." + name);
    localStorage.setItem("garage." + name, v);
  };
  const scale = () => SCALES.find((s) => s[0] === pref("scale")) || SCALES[3];
  const pounds = (car) => M.units.kgToLbm(car.body.weight_kg);   // null when the vehicle has no weight
  const fits = (car) => pounds(car) === null || scale()[3](pounds(car));
  const inScale = (page) => {
    const only = TOPIC_SCALES[page.topic];
    return !only || scale()[0] === "all" || only.includes(scale()[0]);
  };
  const fieldName = (id) => (M.setupFields.find((f) => f[0] === id) || [id, id])[1];

  let ui = null, hiddenCars = 0;

  function vehicles(all) {
    const shown = all.filter(fits);
    hiddenCars = all.length - shown.length;
    drawScaleLine();
    return shown;
  }
  function drawScaleLine() {
    const line = $("scaleLine");
    if (!ui) return;
    line.replaceChildren(
      "Scale: " + scale()[1] + (hiddenCars ? " · " + hiddenCars + (hiddenCars === 1 ? " vehicle" : " vehicles") + " hidden " : " "),
      ui.act("Change scale", chooseScale, "linebutton"),
    );
  }
  function setScale(id) {
    pref("scale", id);
    if (tabGuide && $("content").contains(tabGuide)) drawList();
    ui.render();
    drawScaleLine();
  }
  function scaleButtons(after) {
    const box = ui.el("div", null, "scales");
    for (const [id, name, what] of SCALES) {
      const b = ui.act("", () => {
        setScale(id);
        after();
      }, "scale");
      b.setAttribute("aria-pressed", String(pref("scale") === id));
      b.dataset.scale = id;
      b.append(ui.el("b", name), ui.el("span", what));
      box.append(b);
    }
    return box;
  }
  function chooseScale() {
    const f = ui.openDialog("What do you work on?");
    f.append(
      ui.note("This filters the vehicle list and the guide. A vehicle without a weight always shows."),
      scaleButtons(() => ui.closeDialog()),
    );
  }

  // ---- the guide's section: a search box, the topics, or one page
  let tabGuide = null, guidePage = null, guideWords = "";
  const draft = () => {
    const p = ui.el("p", null, "draft");
    p.append(ui.el("b", "Draft, not finished"), " · Numbers without a confirmed source, and estimates of our own, are left out. Your car maker's service manual and your event's rule book come first.");
    return p;
  };
  function pageLink(page, detail) {
    const li = ui.el("li");
    li.append(ui.act(page.title, () => openPage(page), "linebutton"));
    if (detail) li.append(ui.note(detail));
    return li;
  }
  function drawList(openTopic = "") {
    guidePage = null;
    const box = ui.el("input"), out = ui.el("div");
    box.type = "search";
    box.id = "guideSearch";
    box.placeholder = "Search titles, tags and text";
    box.setAttribute("aria-label", "Search the guide");
    box.value = guideWords;
    const shown = Guide.pages.filter(inScale), hidden = Guide.pages.length - shown.length;
    const list = () => {
      out.replaceChildren();
      if (guideWords.trim()) {
        const hits = Guide.search(guideWords, shown), ul = ui.el("ul", null, "guidelist");
        hits.forEach((p) => ul.append(pageLink(p, p.topic)));
        out.append(ui.el("p", hits.length + (hits.length === 1 ? " page" : " pages"), "secondary"), ul);
        return;
      }
      for (const t of Guide.topics) {
        const of = shown.filter((p) => p.topic === t);
        if (!of.length) continue;
        const d = ui.el("details"), ul = ui.el("ul", null, "guidelist");
        d.open = t === openTopic;
        d.append(ui.el("summary", t + " (" + of.length + ")"), ul);
        of.forEach((p) => ul.append(pageLink(p)));
        out.append(d);
      }
    };
    box.oninput = () => {
      guideWords = box.value;
      list();
    };
    tabGuide.replaceChildren(ui.el("h1", "Guide"), draft(), ui.toolbar(box));
    if (hidden) tabGuide.append(ui.note(hidden + " of " + Guide.pages.length + " pages hidden at this scale (" + scale()[1] + ")."));
    tabGuide.append(out);
    list();
    const at = openTopic && [...out.querySelectorAll("details")].find((d) => d.open);
    if (at) at.scrollIntoView();
  }
  function showPage(into, page, heading, links) {
    const hs = Guide.render(page, into, { ...links, fieldName });
    const at = heading && hs.get(heading);
    if (at) {
      at.classList.add("here");
      at.scrollIntoView({ block: "center" });
    }
  }
  function openPage(page, heading) {
    guidePage = page;
    tabGuide.replaceChildren(ui.toolbar(ui.act("All pages", () => drawList())), draft());
    window.scrollTo(0, 0);
    showPage(tabGuide, page, heading, {
      open: openPage,
      topic: (t) => {
        guideWords = "";
        drawList(t);
      },
    });
  }
  function drawGuide(section) {
    tabGuide = ui.el("div", null, "guide");
    section.append(tabGuide);
    drawList();
  }

  // ---- "How to measure" beside a setup field: the guide's page over the open form, which keeps what was typed
  function measure(field, label) {
    const win = $("guideDialog"), hits = Guide.filling(field, inScale);
    const show = (page, heading) => {
      const body = ui.el("div", null, "guide"), bar = ui.el("div", null, "dialoghead");
      bar.append(ui.el("h2", "How to measure: " + label), ui.act("×", () => win.close()));
      bar.lastElementChild.setAttribute("aria-label", "Close the guide");
      const others = hits.filter((h) => h.page !== page);
      win.replaceChildren(bar, draft(), body);
      if (others.length) {
        const ul = ui.el("ul", null, "guidelist");
        others.forEach((h) => {
          const li = ui.el("li");
          li.append(ui.act(h.page.title, () => show(h.page, h.heading), "linebutton"), ui.note(h.page.topic));
          ul.append(li);
        });
        win.append(ui.el("h3", "Other pages on " + label.toLowerCase()), ul);
      }
      if (!win.open) win.showModal();
      win.scrollTop = 0;
      showPage(body, page, heading, {
        open: show,
        topic: (t) => show(Guide.pages.find((p) => p.topic === t)),
      });
    };
    show(hits[0].page, hits[0].heading);
  }
  function setupField(path, label, inputs) {
    if (!Guide.filling(path).length) return;
    const b = ui.act("How to measure", () => measure(path, label), "linebutton measure");
    b.dataset.field = path;
    b.setAttribute("aria-label", "How to measure: " + label);
    inputs[0].parentElement.append(b);
  }

  // ---- the databases section: the way to the viewer, which is a screen of its own (ViewerActivity)
  function drawDatabases(section) {
    const go = (what) => async () => {
      if (!window.GarageAndroid) throw Error("The database viewer is part of the Android app.");
      await ui.store().sync();
      if (what === "garage") {
        const wrong = GarageAndroid.tables(JSON.stringify(GarageTables.build(ui.store().view)));
        if (wrong) throw Error(wrong);
      }
      GarageAndroid.viewer(what);
    };
    section.append(
      ui.el("h1", "Databases"),
      ui.el("p", "Look at SQLite databases as tables. Nothing is ever changed: every file is opened read only."),
      ui.toolbar(
        ui.act("Open this garage as tables", go("garage"), "primary"),
        ui.act("Choose a database file", go("pick")),
      ),
      ui.note("A file you choose is copied into this app's private folder. Files, in the viewer, removes the copies."),
      ui.note("This garage's tables are made from the garage you have open, each time you open them: one table for each kind of record."),
      ui.note("garage.sqlite3, the second in the viewer's list, is how the app stores the first garage on this device: one row for " +
        "each saved change. Another garage made in the app is not in that file; open it here and its tables show."),
    );
  }

  function vehicleFields(grid, body) {
    const lb = M.units.kgToLbm(body.weight_kg);
    const input = ui.field(grid, "Weight (lb)", "weight_lb", lb === null ? "" : Number(lb.toFixed(2)), "number", {
      min: 0,
      wide: true,
      help: "Sorts the vehicle into a scale. Leave blank to show it at every scale.",
    });
    return () => ({ weight_kg: input.value === "" ? null : M.units.lbmToKg(Number(input.value)) });
  }
  // The licence texts, in the app itself (licences.js, made by build-web.py from licences/).
  function licences() {
    const f = ui.openDialog("Licences");
    f.append(ui.note("Garage's own licence, and those of the code and the font it has from others. Tap a name for its text."));
    for (const one of window.garageLicences) {
      const d = ui.el("details", null, "licence"), name = ui.el("summary", one.name);
      name.append(ui.el("small", one.use));
      d.append(name, ui.el("pre", one.text));
      f.append(d);
    }
  }
  function settings(f) {
    f.append(ui.el("h3", "Scale"), scaleButtons(() => ui.settings()), ui.toolbar(ui.act("Licences", licences, "linebutton")), ui.el("hr"));
  }
  // A recording keeps running behind every other page: the line above the tabs says so.
  function recordingLine(text) {
    let b = $("recordingNow");
    if (!text) {
      if (b) b.remove();
      return;
    }
    if (!b) {
      b = ui.act("", () => ui.sectionFor("Record"));
      b.id = "recordingNow";
      $("scaleLine").before(b);
    }
    if (b.textContent !== text) b.textContent = text;
  }
  // Android's Back: one step back inside the page. True when there was one.
  window.garageBack = () => {
    if ($("guideDialog").open) $("guideDialog").close();
    else if ($("dialog").open) $("closeDialog").click();
    else if (guidePage && tabGuide && $("content").contains(tabGuide)) drawList();
    else return false;
    return true;
  };
  window.garageScales = { SCALES, TOPIC_SCALES, inScale };
  window.scheduleVariant = {
    offline: true,
    home: "Today",
    sections: { Guide: drawGuide, Databases: drawDatabases, Record: (section) => Record.draw(section), Today: (section) => Today.draw(section) },
    templateRows: [["vehicle", "vehicle", "weight", "", "lb", "Optional: sorts the vehicle into a scale"]],
    vehicles,
    vehicleFields,
    setupField,
    settings,
    start(tools) {
      ui = tools;
      Record.start({ ...tools, pref, fits, line: recordingLine });
      Today.start({ ...tools, pref });
      drawScaleLine();
      // the row of tabs is rebuilt on every change and is wider than a phone: keep the chosen tab in sight, and when the phone turns
      const row = $("tabs"), inSight = () => {
        const on = row.querySelector("[aria-current]");
        if (on) row.scrollLeft = on.offsetLeft - row.offsetLeft - (row.clientWidth - on.offsetWidth) / 2;
      };
      new MutationObserver(inSight).observe(row, { childList: true });
      window.addEventListener("resize", inSight);
      tools.sectionFor("Today"); // the app opens on Today, whichever tab was shown last
      if (!pref("scale")) chooseScale();
    },
  };
})();
