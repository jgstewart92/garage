(async () => {
  const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
  const byId = (id) => document.getElementById(id);
  const requireResult = (value, label) => {
    if (!value) throw Error(label);
  };
  async function waitFor(label, read) {
    const until = Date.now() + 12000;
    while (Date.now() < until) {
      const value = read();
      if (value) return value;
      const error = byId("formError")?.textContent;
      if (error) throw Error(label + " · " + error);
      await delay(40);
    }
    throw Error("Timed out waiting for " + label);
  }
  async function click(label, scope = document) {
    const button = await waitFor(
      label,
      () => [...scope.querySelectorAll("button")].find((b) => !b.disabled && b.textContent.trim() === label),
    );
    button.click();
  }
  async function form(values) {
    const dialog = await waitFor("open editor", () => document.querySelector("dialog[open]"));
    for (const [name, value] of Object.entries(values)) {
      const field = await waitFor(name, () => dialog.querySelector('[name="' + name + '"]'));
      field.value = value;
      field.dispatchEvent(new Event("input", { bubbles: true }));
    }
    const save = await waitFor("save button", () => dialog.querySelector('button[type="submit"]'));
    save.click();
    await waitFor("saved form", () => !dialog.open);
  }
  const operation = (type, key, body) => ({ id: key, type, key, parent: "", body });
  const captureName = "Synthetic acceptance CAN";
  const frames = [
    {
      ts: "1800000000.000000001",
      clock: "kernel",
      id: 0x321,
      ext: false,
      fd: false,
      rtr: false,
      err: false,
      flags: 0,
      dlc: 2,
      len: 2,
      data: "00FF",
    },
    {
      ts: "1800000000.030000012",
      clock: "host",
      id: 0x1abcd234,
      ext: true,
      fd: true,
      rtr: false,
      err: false,
      flags: 7,
      dlc: 9,
      len: 12,
      data: "000102030405060708090A0B",
      adapterMs: 777,
    },
    { ts: "1800000000.050000013", kind: "dropped", count: 3, message: "Synthetic loss" },
    { ts: "1800000000.070000014", kind: "disconnect", message: "Synthetic unplug" },
  ];
  const header = {
    format: "schedule-can",
    version: 1,
    interface: "simulated",
    name: captureName,
    started: "2028-01-31T09:10:00Z",
  };
  const raw = [header, ...frames].map((x) => JSON.stringify(x)).join("\n") + "\n";
  const equal = (a, b) => GarageModel.canonical(a) === GarageModel.canonical(b);
  const tab = (label) => click(label, byId("tabs"));

  async function addMaintenance(store) {
    await store.save(
      ["one", "two", "three"].map((n) => operation("vehicle", "fixture-" + n, { name: "Fixture " + n })),
    );
    await click("Add vehicle");
    await form({
      name: "Fixture four",
      year: "2000",
      make: "Synthetic",
      model: "Garage",
      miles: "1000",
      date: "2028-01-01",
    });
    await tab("Parts");
    await click("Add part");
    await form({ name: "Fixture filter", number: "SYN-4", count: "3" });
    await tab("Due");
    await click("Add task");
    await form({
      name: "Oil change",
      months: "1",
      miles: "500",
      baselineDate: "2028-01-01",
      baselineMiles: "1000",
    });
    await click("Log work");
    await waitFor("service date", () => document.querySelector("[name=date]"));
    document.querySelector("[name=date]").value = "2028-01-31";
    document.querySelector("[name=odometer]").value = "1200";
    await click("Add part used");
    document.querySelector(".partsline select").selectedIndex = 1;
    await form({});
  }
  function readMaintenance(store) {
    const vehicles = store.view.all("vehicle");
    const car = vehicles.find((o) => o.body.name === "Fixture four");
    const filter = store.view.all("part").find((o) => o.body.name === "Fixture filter");
    requireResult(vehicles.length === 4 && car && filter, "Missing fourth vehicle or filter");
    const oil = GarageModel.deadlines(store.view, car.key, "2028-02-01").find((r) =>
      r.task.body.name === "Oil change"
    );
    const entry = oil?.last?.body;
    requireResult(
      oil?.date === "2028-02-29" && oil.miles === 1700 && entry?.status === "done" &&
        entry.date === "2028-01-31" && entry.odometer === 1200 &&
        equal(entry.parts, [{ part: filter.key, qty: 1 }]),
      "Service history or next date/mileage differs",
    );
    requireResult(GarageModel.balance(store.view, filter.key).total === 2, "Expected two filters on hand");
    return { car, filter };
  }
  async function inspectLog(store, car) {
    await tab("CAN");
    let capture = store.view.all("capture").find((o) => o.body.name === captureName);
    if (!capture) {
      // A test WebView supplies a synthetic File without presenting an OS document chooser.
      const originalClick = HTMLInputElement.prototype.click;
      HTMLInputElement.prototype.click = function () {
        if (this.type !== "file") return originalClick.call(this);
      };
      try {
        await click("Import raw log", byId("content"));
      } finally {
        HTMLInputElement.prototype.click = originalClick;
      }
      const input = await waitFor("raw log picker", () => document.querySelector('input[type="file"]'));
      const files = new DataTransfer();
      files.items.add(new File([raw], "synthetic.jsonl", { type: "text/plain" }));
      input.files = files.files;
      input.dispatchEvent(new Event("change"));
      await waitFor("imported recording", () => byId("frameView")?.textContent.includes("DISCONNECT"));
    } else {
      await click("View log", byId("content"));
      await waitFor("saved recording", () => byId("frameView")?.textContent.includes("DISCONNECT"));
    }
    await store.sync();
    capture = store.view.all("capture").find((o) => o.body.name === captureName);
    requireResult(capture?.body.vehicle === car.key && capture.body.frames === 2, "Wrong saved CAN session");
    const restored = store.view.all("chunk").filter((o) => o.body.capture === capture.key)
      .sort((a, b) => a.body.seq - b.body.seq).flatMap((o) => o.body.frames);
    requireResult(equal(frames, restored), "CAN data or ordering changed");
    await click("Replay in viewer", byId("content"));
    const first = byId("frameView").textContent;
    requireResult(
      first.includes(frames[0].ts) && !first.includes("DISCONNECT"),
      "Replay did not begin at frame one",
    );
    await waitFor("complete replay", () => byId("frameView").textContent.includes("DISCONNECT"));
    const view = byId("frameView").textContent;
    requireResult(
      view.includes("BRS ESI FDF") && view.includes("DROPPED 3") && view.includes("adapter 777 ms"),
      "Replay lost flags, adapter ticks or a marker",
    );
    requireResult(
      byId("content").textContent.includes("Physical capture · UNVERIFIED"),
      "An imported recording unexpectedly verified physical capture",
    );
    return capture.key;
  }
  // Use separate IndexedDB databases for standalone replicas, cloning the current store schema.
  async function isolated(base, label) {
    const name = "schedule-acceptance-" + label + "-" + GarageModel.uid();
    const source = base.db.transaction([...base.db.objectStoreNames]);
    const layout = [...source.objectStoreNames].map((n) => {
      const table = source.objectStore(n);
      return {
        n,
        keyPath: table.keyPath,
        indexes: [...table.indexNames].map((i) => {
          const index = table.index(i);
          return { name: i, key: index.keyPath, unique: index.unique, multi: index.multiEntry };
        }),
      };
    });
    const db = await new Promise((resolve, reject) => {
      const open = indexedDB.open(name, 1);
      open.onupgradeneeded = () => {
        for (const item of layout) {
          const table = open.result.createObjectStore(item.n, { keyPath: item.keyPath });
          for (const i of item.indexes) {
            table.createIndex(i.name, i.key, { unique: i.unique, multiEntry: i.multi });
          }
        }
      };
      open.onsuccess = () => resolve(open.result);
      open.onerror = () => reject(open.error);
    });
    const store = new GarageStore.Store(db);
    try {
      await store.init();
      return store;
    } catch (error) {
      dispose(store);
      throw error;
    }
  }
  function dispose(store) {
    store.channel?.close();
    store.db.close();
    indexedDB.deleteDatabase(store.db.name);
  }
  async function replicas(garage, car, part, resumed) {
    const service = operation("service", "fixture-peer-service", {
      vehicle: car.key,
      status: "done",
      date: "2028-02-01",
      odometer: 1210,
      segment: "original",
      work: "Supplemental filter replacement",
      task: "",
      parts: [{ part: part.key, qty: 1 }],
    });
    const receipt = operation("stock", "fixture-peer-receipt", {
      part: part.key,
      qty: 1,
      date: "2028-02-01",
      note: "Synthetic box received",
    });
    const a = await isolated(garage, "a");
    let b;
    const realFetch = window.fetch;
    try {
      b = await isolated(garage, "b");
      await a.setMode("replica", location.origin, "");
      await b.setMode("replica", location.origin, "");
      if (!resumed) {
        window.fetch = async function (input, options) {
          if (new URL(input, location.origin).pathname.startsWith("/api/changes")) {
            throw Error("Synthetic disconnect");
          }
          return realFetch.call(window, input, options);
        };
        await a.save([service]);
        await b.save([receipt]);
        requireResult(
          a.pending === 1 && b.pending === 1 && !a.view.get("stock", receipt.key) &&
            !b.view.get("service", service.key),
          "Offline replica queues were not independent",
        );
        const lost = new Set();
        window.fetch = async function (input, options) {
          const res = await realFetch.call(window, input, options);
          if (
            options?.method === "POST" && new URL(input, location.origin).pathname === "/api/changes" &&
            res.ok
          ) {
            const op = JSON.parse(options.body).ops.find((o) =>
              [service.id, receipt.id].includes(o.id) && !lost.has(o.id)
            );
            if (op) {
              lost.add(op.id);
              throw Error("Synthetic lost acknowledgement");
            }
          }
          return res;
        };
        await a.sync();
        await b.sync();
        requireResult(
          lost.size === 2 && a.pending === 1 && b.pending === 1,
          "Lost receipts did not leave pending writes",
        );
        window.fetch = realFetch;
      }
      for (let pass = 0; pass < 2; pass++) {
        for (const [replica, op] of [[a, service], [b, receipt]]) {
          const reply = await GarageStore.request(location.origin, "/api/changes", {
            garage: garage.config.id,
            ops: [op],
          });
          requireResult(reply.garage === garage.config.id, "Retry reached a different garage");
          await replica.sync();
        }
      }
      await garage.sync();
      for (const copy of [a, b, garage]) {
        requireResult(
          copy.pending === 0 && equal(copy.view.get("service", service.key), service) &&
            equal(copy.view.get("stock", receipt.key), receipt),
          "Replica lost its peer's edit",
        );
        readMaintenance(copy);
      }
    } finally {
      window.fetch = realFetch;
      dispose(a);
      if (b) dispose(b);
    }
  }
  await waitFor("garage", () => window.GarageStore && byId("tabs")?.children.length > 0);
  const garage = await GarageStore.open(), vehicles = garage.view.all("vehicle");
  requireResult(
    vehicles.every((v) => ["one", "two", "three", "four"].some((k) => v.body.name === "Fixture " + k)),
    "Acceptance requires a synthetic garage",
  );
  const resumed = vehicles.length > 0;
  try {
    if (!resumed) await addMaintenance(garage);
    await garage.sync();
    const { car, filter } = readMaintenance(garage);
    const switcher = byId("vehicleSwitch");
    switcher.value = car.key;
    switcher.dispatchEvent(new Event("change"));
    const capture = await inspectLog(garage, car);
    await replicas(garage, car, filter, resumed);
    const backup = await garage.backup(), independent = await isolated(garage, "restore");
    try {
      await independent.fresh();
      requireResult(!independent.ops.length, "Restore started with existing records");
      await independent.restore(backup, "current");
      await independent.restore(backup, "current");
      requireResult(
        independent.ops.length === garage.ops.length && independent.view.get("capture", capture) &&
          equal(JSON.parse(backup).ops, JSON.parse(await independent.backup()).ops),
        "Backup restore changed data",
      );
      readMaintenance(independent);
    } finally {
      dispose(independent);
    }
    await tab("Due");
    return {
      ok: true,
      resumed,
      vehicles: 4,
      onHand: 2,
      nextDue: "2028-02-29",
      nextMiles: 1700,
      operations: garage.ops.length,
      serviceEntries: garage.view.all("service").length,
      replicas: 2,
      retries: 2,
      rawFrames: 2,
      rawMarkers: 2,
      restored: true,
    };
  } finally {
    garage.channel?.close();
    garage.db.close();
  }
})().then(
  (result) => window.webkit.messageHandlers.scheduleTest.postMessage(JSON.stringify(result)),
  (error) =>
    window.webkit.messageHandlers.scheduleTest.postMessage(
      JSON.stringify({ ok: false, error: String(error) }),
    ),
);
