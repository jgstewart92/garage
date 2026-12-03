// The walk test.sh makes through the app's own pages, by their own buttons, with made-up data. The first launch fills an empty garage;
// the second finds it again. The report goes to GARAGE_TEST builds only. ../test/apple_check.py runs the same file in Firefox.
(async () => {
  const M = GarageModel, id = (name) => document.getElementById(name), rest = (ms) => new Promise((done) => setTimeout(done, ms));
  const steps = [];
  const need = (value, what) => {
    if (!value) throw Error(what);
    steps.push(what);
  };
  async function wait(what, read) {
    for (let i = 0; i < 300; i++) {
      const value = read();
      if (value) return value;
      await rest(50);
    }
    throw Error("timed out: " + what + " · " + (id("formError")?.textContent || ""));
  }
  const button = (label, box) => [...box.querySelectorAll("button")].find((b) => !b.disabled && b.textContent.trim() === label);
  const click = async (label, box = document) => (await wait(label, () => button(label, box))).click();
  const tab = (label) => click(label, id("tabs"));
  async function form(values) {
    const box = await wait("a form", () => id("dialog").open && id("dialog"));
    for (const [name, value] of Object.entries(values)) {
      const field = await wait(name, () => box.querySelector('[name="' + name + '"]'));
      field.value = value;
      field.dispatchEvent(new Event("input", { bubbles: true }));
    }
    box.querySelector('button[type="submit"]').click();
    await wait("the form to be saved", () => !box.open);
  }
  // Nothing may come out of the page. test.sh listens there and must hear nothing.
  async function network() {
    const there = "127.0.0.1:48999", tried = [];
    const fails = (name, go) =>
      Promise.race([new Promise(go).then((ok) => tried.push([name, ok])), rest(4000).then(() => tried.push([name, "no answer"]))]);
    await fails("fetch", (done) => fetch("http://" + there + "/fetch", { mode: "no-cors" }).then(() => done("reached"), () => done("refused")));
    await fails("image", (done) => {
      const i = new Image();
      i.onload = () => done("reached");
      i.onerror = () => done("refused");
      i.src = "http://" + there + "/image.png";
    });
    await fails("WebSocket", (done) => {
      try {
        const w = new WebSocket("ws://" + there + "/socket");
        w.onopen = () => done("reached");
        w.onerror = () => done("refused");
      } catch (e) {
        done("refused");
      }
    });
    need(tried.every(([, how]) => how === "refused"), "a fetch, an image and a WebSocket to another address are refused: " + JSON.stringify(tried));
  }
  async function fill(store) {
    await wait("the question for a scale", () => id("dialog").open && id("dialog").querySelector("[data-scale=all]"));
    id("dialog").querySelector("[data-scale=all]").click();
    await wait("the scale", () => !id("dialog").open);
    await click("Add vehicle");
    await form({ name: "Test kart", weight_lb: "400", miles: "1000", date: "2028-01-01" });
    await tab("Parts");
    await click("Add part");
    await form({ name: "Test filter", number: "SYN-4", count: "3" });
    await tab("Due");
    await click("Add task");
    await form({ name: "Oil change", months: "1", miles: "500", baselineDate: "2028-01-01", baselineMiles: "1000" });
    await click("Log work");
    (await wait("the work's date", () => id("dialog").querySelector("[name=date]"))).value = "2028-01-31";
    id("dialog").querySelector("[name=odometer]").value = "1200";
    await click("Add part used");
    id("dialog").querySelector(".partsline select").selectedIndex = 1;
    await form({});
    await tab("Events");
    await click("Add event");
    await form({ date: "2028-06-01", club: "Test club" });
    await click("Log run");
    await form({ raw_s: "50.123", cones: "1" });
    await click("New setup");
    const camber = await wait("a setup", () => document.querySelector("[name=camber_deg_LF]"));
    camber.value = "-2.25";
    document.querySelector('#dialog .measure[data-field="camber_deg"]').click();
    need(id("guideDialog").open && id("guideDialog").querySelector(".guide h1").textContent === "camber", "How to measure opens the guide's page");
    id("guideDialog").close();
    await form({ label: "Measured" });
    await wait("the setup", () => id("content").innerText.includes("-2.25 deg"));
    await store.reload();
  }
  function judge(store) {
    const all = (type) => store.view.all(type), car = all("vehicle")[0], part = all("part")[0], event = all("event")[0];
    need(all("vehicle").length === 1 && car.body.name === "Test kart" && Math.abs(car.body.weight_kg - 400 * 0.45359237) < 1e-9, "the vehicle, its weight in kg");
    const oil = M.deadlines(store.view, car.key, "2028-02-01").find((r) => r.task.body.name === "Oil change");
    need(oil && oil.date === "2028-02-29" && oil.miles === 1700, "the next oil change, by date and by miles");
    need(M.balance(store.view, part.key).total === 2, "two filters left");
    need(event.body.runs.length === 1 && Math.abs(M.runOfficial(event.body.runs[0], event.body.cone_penalty_s) - 52.123) < 1e-9, "a run with a cone");
    need(all("setup").length === 1 && all("setup")[0].body.camber_deg[0] === -2.25, "the setup");
  }
  async function walk() {
    await wait("the garage", () => window.GarageStore && id("tabs").children.length > 0);
    await wait("the garage's file", () => !/Opening/.test(id("garageStatus").textContent));
    const store = await GarageStore.open(), resumed = store.view.all("vehicle").length > 0;
    if (!resumed) await fill(store);
    await store.sync();
    need(store.local === "@native" && store.config.disk === "@native", "the garage has its file");
    need(store.pending === 0 && !/NOT CONNECTED/.test(store.status), "every change is in the file: " + store.status);
    judge(store);
    need(/Saved on this device/.test(id("garageStatus").textContent), "the page says it is saved on this device");
    const csv = "Record Time,Latitude";
    need(window.scheduleLogger && await window.scheduleLogger.ready.then(() => true), "the logger reader (WebAssembly) runs");
    let refused = "";
    try {
      await window.scheduleLogger.convert("x.txt", new TextEncoder().encode(csv));
    } catch (e) {
      refused = e.message;
    }
    need(/unknown format/.test(refused), "a file that is no log is refused with the reader's reason");
    await tab("Guide");
    const box = await wait("the guide", () => id("guideSearch"));
    box.value = "corner weights";
    box.dispatchEvent(new Event("input"));
    await click("corner weights", id("content"));
    need(id("content").innerText.includes("Draft"), "a guide page opens and says Draft");
    await tab("Record");
    need(id("content").innerText.includes("Recording is part of the Android app."), "Record says it is not here");
    const backup = JSON.parse(await store.backup());
    need(backup.format === "schedule-garage" && backup.ops.length === store.ops.length, "a backup has every change");
    await network();
    await tab("Events");
    return { ok: true, resumed, operations: store.ops.length, garage: store.config.id, steps };
  }
  let report;
  try {
    report = await walk();
  } catch (e) {
    report = { ok: false, error: String((e && e.message) || e), steps };
  }
  webkit.messageHandlers.garageTest.postMessage({ report: JSON.stringify(report) });
})();
