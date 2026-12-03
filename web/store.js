"use strict";
window.GarageStore = (() => {
  const M = GarageModel;
  const modeNames = { independent: "Independent", direct: "Shared live", replica: "Offline + sync" };
  const activeName = "active";
  function requestValue(request) {
    return new Promise((ok, fail) => {
      request.onsuccess = () => ok(request.result);
      request.onerror = () => fail(request.error);
    });
  }
  const finished = (tx) =>
    new Promise((ok, fail) => {
      tx.oncomplete = ok;
      tx.onabort = tx.onerror = () => fail(tx.error || Error("Garage write failed."));
    });
  async function openDB() {
    const req = indexedDB.open("schedule-garage-1", 1);
    req.onupgradeneeded = () => {
      const db = req.result;
      db.createObjectStore("garages", { keyPath: "id" });
      db.createObjectStore("settings", { keyPath: "name" });
      db.createObjectStore("ops", { keyPath: ["garage", "id"] }).createIndex("garage", "garage");
    };
    return requestValue(req);
  }
  function normalizeURL(u) {
    if (u === "@native") return u;
    const url = new URL(u || location.origin);
    if (
      !["https:", "http:"].includes(url.protocol) || url.username || url.password || url.search || url.hash
    ) throw Error("Enter the receiver's http or https address.");
    return url.origin;
  }
  function localTarget() {
    if (window.scheduleNative?.request) return "@native";
    if (["localhost", "127.0.0.1", "[::1]"].includes(location.hostname)) return location.origin;
    return "";
  }
  async function request(endpoint, path, body, token) {
    if (!endpoint) throw Error("Choose a garage host.");
    const method = body === undefined ? "GET" : "POST";
    if (endpoint === "@native") {
      if (!window.scheduleNative?.request) throw Error("Native garage is unavailable.");
      const value = await window.scheduleNative.request(method, path, body === undefined ? null : body);
      const result = typeof value === "string" ? JSON.parse(value) : value;
      if (result?.error) throw Error(result.error);
      return result;
    }
    const headers = { Accept: "application/json" };
    if (body !== undefined) headers["Content-Type"] = "application/json";
    if (token) headers.Authorization = "Bearer " + token;
    const abort = new AbortController(), timer = setTimeout(() => abort.abort(), 10000);
    try {
      const res = await fetch(normalizeURL(endpoint) + path, {
        method,
        headers,
        body: body === undefined ? undefined : JSON.stringify(body),
        signal: abort.signal,
        cache: "no-store",
        credentials: "omit",
      });
      let result;
      try {
        result = await res.json();
      } catch {
        throw Error("Garage host did not return a response (" + res.status + ").");
      }
      if (!res.ok || result?.error) throw Error(result?.error || "Garage host returned " + res.status + ".");
      return result;
    } finally {
      clearTimeout(timer);
    }
  }
  function dependencyOrder(ops, complete = false) {
    const map = new Map(), out = [], seen = new Set(), active = new Set();
    for (const op of ops) {
      const previous = map.get(op.id);
      if (previous && M.canonical(previous) !== M.canonical(op)) {
        throw Error("Different records share an operation ID.");
      }
      map.set(op.id, op);
    }
    function put(op) {
      if (seen.has(op.id)) return;
      if (active.has(op.id)) throw Error("Circular garage revision.");
      active.add(op.id);
      for (const id of [op.parent, ...(op.body._resolves || [])]) {
        if (!id) continue;
        const previous = map.get(id);
        if (!previous) {
          if (complete) throw Error("Backup is missing a prior revision.");
          continue;
        }
        if (previous.type !== op.type || previous.key !== op.key) {
          throw Error("Prior revision belongs to a different record.");
        }
        put(previous);
      }
      active.delete(op.id);
      seen.add(op.id);
      out.push(op);
    }
    for (const op of ops) put(op);
    return out;
  }
  function* batches(ops) {
    let group = [], size = 0;
    for (const op of ops) {
      const bytes = JSON.stringify(op).length;
      if (group.length && (group.length >= 64 || size + bytes > 350000)) {
        yield group;
        group = [];
        size = 0;
      }
      group.push(op);
      size += bytes;
    }
    if (group.length) yield group;
  }
  class Store {
    constructor(db) {
      this.db = db;
      this.config = null;
      this.ops = [];
      this.view = M.project([]);
      this.pending = 0;
      this.status = "";
      this.syncing = null;
      this.local = "";
      this.onchange = () => {};
      this.receiving = null;
      if (typeof BroadcastChannel !== "undefined") {
        this.channel = new BroadcastChannel("schedule-garage-updates");
        this.channel.onmessage = (e) => {
          if (this.config?.id === e.data) this.reload().catch(() => {});
        };
      }
    }
    async rows(store) {
      return requestValue(this.db.transaction(store).objectStore(store).getAll());
    }
    async get(store, key) {
      return requestValue(this.db.transaction(store).objectStore(store).get(key));
    }
    async put(store, value) {
      const tx = this.db.transaction(store, "readwrite");
      const done = finished(tx);
      tx.objectStore(store).put(value);
      await done;
    }
    async patch(fields) {
      const id = this.config.id,
        tx = this.db.transaction("garages", "readwrite"),
        done = finished(tx),
        table = tx.objectStore("garages");
      const current = await requestValue(table.get(id));
      Object.assign(current, fields);
      table.put(current);
      await done;
      if (this.config.id === id) this.config = current;
      return current;
    }
    async init() {
      const saved = await this.get("settings", activeName), local = localTarget();
      let info;
      if (local) {
        try {
          info = await request(local, "/api/info");
          if (info?.garage) this.local = local;
        } catch { /* local cache remains usable */ }
      }
      let config = saved && await this.get("garages", saved.value);
      if (!config) {
        const id = info?.garage || M.uid();
        config = await this.get("garages", id) ||
          {
            id,
            mode: "independent",
            endpoint: "",
            token: "",
            cursor: 0,
            disk: info?.garage === id ? local : "",
            diskCursor: 0,
          };
        await this.put("garages", config);
        await this.put("settings", { name: activeName, value: id });
      }
      if (info?.garage === config.id && !config.disk) {
        config.disk = local;
        await this.put("garages", config);
      }
      this.config = config;
      await this.reload();
      if (this.hasOpenRecordings()) {
        try {
          await this.fetchCaptures();
        } catch { /* resume at the same cursor on reconnect */ }
      }
      if (this.config.disk || this.config.mode !== "independent") await this.sync();
      return this;
    }
    async reload() {
      const id = this.config.id;
      const rows = await requestValue(
        this.db.transaction("ops").objectStore("ops").index("garage").getAll(id),
      );
      if (this.config.id !== id) return;
      this.ops = rows.map((r) => r.op);
      this.view = M.project(this.ops);
      const endpoint = this.config.mode === "independent" ? this.config.disk : this.config.endpoint;
      this.pending = endpoint ? rows.filter((r) => !r.ack.includes(endpoint)).length : 0;
      this.onchange();
    }
    async allGarages() {
      return this.rows("garages");
    }
    async select(id) {
      if (this.syncing) await this.syncing;
      const cfg = await this.get("garages", id);
      if (!cfg) throw Error("Garage is unavailable.");
      this.config = cfg;
      await this.put("settings", { name: activeName, value: id });
      this.status = "";
      await this.reload();
    }
    async fresh() {
      if (this.syncing) await this.syncing;
      const cfg = {
        id: M.uid(),
        mode: "independent",
        endpoint: "",
        token: "",
        cursor: 0,
        disk: "",
        diskCursor: 0,
      };
      await this.put("garages", cfg);
      await this.select(cfg.id);
    }
    async setMode(mode, endpoint, token, copy = false) {
      if (this.syncing) await this.syncing;
      if (!Object.hasOwn(modeNames, mode)) throw Error("Unknown database mode.");
      if (mode === "independent") {
        this.config.mode = mode;
        await this.put("garages", this.config);
        await this.reload();
        return;
      }
      const sourceId = this.config.id, source = copy ? this.ops.slice() : [];
      endpoint = normalizeURL(endpoint);
      const info = await request(endpoint, "/api/info", undefined, token);
      if (typeof info.garage !== "string" || !info.garage) throw Error("Invalid garage identity.");
      let cfg = await this.get("garages", info.garage);
      if (!cfg) cfg = { id: info.garage, mode, endpoint, token, cursor: 0, disk: "", diskCursor: 0 };
      if (cfg.endpoint !== endpoint) cfg.cursor = 0;
      cfg.mode = mode;
      cfg.endpoint = endpoint;
      cfg.token = token;
      if (info.local && endpoint === localTarget()) {
        cfg.disk = endpoint;
        cfg.diskCursor = cfg.diskCursor || 0;
      }
      await this.put("garages", cfg);
      await this.select(cfg.id);
      if (copy && sourceId !== cfg.id) await this.receive(cfg.id, source);
      await this.sync();
    }
    async receive(id, ops, ack = "", cursorChange = null) {
      const clean = dependencyOrder(ops.map(M.validate));
      const tx = this.db.transaction(["ops", "garages"], "readwrite"), done = finished(tx);
      const table = tx.objectStore("ops"), meta = tx.objectStore("garages");
      let changed = false;
      try {
        for (const op of clean) {
          const prev = await requestValue(table.get([id, op.id]));
          if (prev && M.canonical(prev.op) !== M.canonical(op)) {
            throw Error("Conflicting content for the same operation ID.");
          }
          for (const parentId of [op.parent, ...(op.body._resolves || [])]) {
            if (!parentId) continue;
            const parent = await requestValue(table.get([id, parentId]));
            if (!parent || parent.op.type !== op.type || parent.op.key !== op.key) {
              throw Error("Missing or mismatched prior revision.");
            }
          }
          if (!prev || (ack && !prev.ack.includes(ack))) {
            const a = prev ? [...prev.ack] : [];
            if (ack) a.push(ack);
            table.put({ garage: id, id: op.id, op, ack: a });
            changed = true;
          }
        }
        if (cursorChange) {
          const cfg = await requestValue(meta.get(id));
          const [field, value] = cursorChange;
          cfg[field] = Math.max(cfg[field] || 0, value);
          meta.put(cfg);
        }
      } catch (err) {
        tx.abort();
        await done.catch(() => {});
        throw err;
      }
      await done;
      if (changed) this.channel?.postMessage(id);
    }
    async removeSetting(name) {
      const tx = this.db.transaction("settings", "readwrite"), done = finished(tx);
      tx.objectStore("settings").delete(name);
      await done;
    }
    async unconfirmed() {
      const prefix = "direct:" + this.config.id + ":";
      return (await this.rows("settings")).filter((s) => s.name.startsWith(prefix));
    }
    signature(ops) {
      const keys = new Map(ops.filter((o) => !o.parent).map((o, i) => [o.key, "$new" + i]));
      const normalize = (v) =>
        Array.isArray(v)
          ? v.map(normalize)
          : v && typeof v === "object"
          ? Object.fromEntries(Object.entries(v).map(([k, a]) => [k, normalize(a)]))
          : keys.get(v) ?? v;
      return M.canonical(
        ops.map((o) => normalize({ type: o.type, key: o.key, parent: o.parent, body: o.body })),
      );
    }
    async confirmHeld(held) {
      for (const group of batches(dependencyOrder(held.ops))) {
        const result = await request(
          held.endpoint,
          "/api/changes",
          { garage: held.garage, ops: group },
          this.config.token,
        );
        if (result.garage !== held.garage || !Number.isSafeInteger(result.cursor)) {
          throw Error("Host did not confirm the garage write.");
        }
      }
      await this.receive(held.garage, held.ops, held.endpoint);
      await this.removeSetting(held.name);
      await this.reload();
      await this.sync();
    }
    async save(ops) {
      const id = this.config.id;
      if (this.syncing) await this.syncing;
      if (this.config.mode === "direct") {
        const endpoint = this.config.endpoint, signature = this.signature(ops);
        let held = (await this.unconfirmed()).find((attempt) =>
          attempt.endpoint === endpoint && this.signature(attempt.ops) === signature
        );
        if (!held) {
          held = { name: "direct:" + id + ":" + M.uid(), garage: id, endpoint, ops: ops.map(M.validate) };
          await this.put("settings", held);
        }
        try {
          await this.confirmHeld(held);
        } catch (err) {
          this.status = "NOT CONNECTED · host confirmation pending";
          this.onchange();
          throw Error(
            "Host has not confirmed this save. Your form is retained. Retry when connected. " + err.message,
          );
        }
        return;
      }
      await this.receive(id, ops);
      await this.reload();
      if (this.config.id === id && (this.config.disk || this.config.mode !== "independent")) {
        await this.sync();
      }
    }
    async pushPull(cfg, endpoint, token, field) {
      let cursor = cfg[field] || 0;
      const pull = async () => {
        for (;;) {
          const page = await request(endpoint, "/api/changes?after=" + cursor, undefined, token);
          if (
            page.garage !== cfg.id || !Array.isArray(page.ops) || !Number.isSafeInteger(page.cursor) ||
            page.cursor < cursor
          ) throw Error("Host garage or change cursor differs.");
          if (!page.ops.length) break;
          if (page.cursor <= cursor) throw Error("Host cursor did not advance.");
          await this.receive(cfg.id, page.ops, endpoint, [field, page.cursor]);
          cursor = page.cursor;
        }
      };
      await pull();
      const rows = await requestValue(
        this.db.transaction("ops").objectStore("ops").index("garage").getAll(cfg.id),
      );
      const waiting = dependencyOrder(rows.filter((r) => !r.ack.includes(endpoint)).map((r) => r.op));
      for (const group of batches(waiting)) {
        const receipt = await request(endpoint, "/api/changes", { garage: cfg.id, ops: group }, token);
        if (receipt.garage !== cfg.id || !Number.isSafeInteger(receipt.cursor)) {
          throw Error("Host did not confirm the garage write.");
        }
        await this.receive(cfg.id, group, endpoint);
      }
      if (waiting.length) await pull();
    }
    async sync() {
      if (this.syncing) return this.syncing;
      const cfg = { ...this.config };
      this.syncing = (async () => {
        try {
          if (cfg.disk) await this.pushPull(cfg, cfg.disk, "", "diskCursor");
          if (cfg.mode !== "independent" && cfg.endpoint !== cfg.disk) {
            await this.pushPull(cfg, cfg.endpoint, cfg.token, "cursor");
          }
          if (cfg.disk && cfg.mode !== "independent" && cfg.endpoint !== cfg.disk) {
            await this.pushPull(await this.get("garages", cfg.id), cfg.disk, "", "diskCursor");
          }
          this.status = (cfg.mode === "independent" && !cfg.disk) ? "Saved on this device" : "Up to date";
        } catch (err) {
          this.status = "NOT CONNECTED · " + err.message;
        } finally {
          if (this.config.id === cfg.id) {
            this.config = await this.get("garages", cfg.id);
            await this.reload();
          }
          this.syncing = null;
        }
      })();
      return this.syncing;
    }
    async backup() {
      await this.reload();
      return JSON.stringify({
        format: "schedule-garage",
        version: 1,
        garage: this.config.id,
        ops: dependencyOrder(this.ops),
      });
    }
    async restore(text, destination = "identity") {
      let data;
      try {
        data = JSON.parse(text);
      } catch {
        throw Error("This is not a garage backup.");
      }
      if (
        data.format !== "schedule-garage" || data.version !== 1 || !Array.isArray(data.ops) ||
        typeof data.garage !== "string" || !data.garage
      ) throw Error("This garage backup cannot be read.");
      const ops = dependencyOrder(data.ops.map(M.validate), true);
      M.project(ops);
      if (this.syncing) await this.syncing;
      if (destination === "current") data.garage = this.config.id;
      else if (destination === "copy") data.garage = M.uid();
      let cfg = await this.get("garages", data.garage);
      if (!cfg) {
        cfg = {
          id: data.garage,
          mode: "independent",
          endpoint: "",
          token: "",
          cursor: 0,
          disk: "",
          diskCursor: 0,
        };
        await this.put("garages", cfg);
      }
      await this.receive(cfg.id, ops);
      await this.select(cfg.id);
      await this.sync();
    }
    canEndpoint() {
      return this.config.receiver || this.config.endpoint || this.config.disk || localTarget();
    }
    canRequest(path, body) {
      const endpoint = this.canEndpoint(),
        token = this.config.receiver
          ? this.config.receiverToken
          : (endpoint === this.config.endpoint ? this.config.token : "");
      return request(endpoint, path, body, token);
    }
    async bindReceiver(address, token) {
      const endpoint = normalizeURL(address);
      await request(endpoint, "/api/can/status", undefined, token);
      await this.patch({ receiver: endpoint, receiverToken: token });
    }
    async record(vehicle, job, iface) {
      const endpoint = this.canEndpoint(),
        token = this.config.receiver
          ? this.config.receiverToken
          : (endpoint === this.config.endpoint ? this.config.token : "");
      const remote = await request(endpoint, "/api/info", undefined, token);
      if (remote.garage === this.config.id && endpoint === this.config.disk && !this.config.receiver) {
        const result = await this.canRequest("/api/can/start", { vehicle, job, interface: iface });
        await this.sync();
        return result;
      }
      // Fetch only the selected subject identities. The receiver owns its local recording.
      let cursor = 0, hasCar = false, hasJob = !job;
      for (;;) {
        const page = await request(endpoint, "/api/changes?after=" + cursor, undefined, token);
        if (page.garage !== remote.garage || !Array.isArray(page.ops)) {
          throw Error("Receiver garage changed.");
        }
        for (const o of page.ops) {
          if (o.type === "vehicle" && o.key === vehicle) hasCar = true;
          if (o.type === "job" && o.key === job) hasJob = true;
        }
        if (!page.ops.length) break;
        if (!Number.isSafeInteger(page.cursor) || page.cursor <= cursor) {
          throw Error("Receiver cursor did not advance.");
        }
        cursor = page.cursor;
      }
      const refs = [];
      if (!hasCar) {
        refs.push({
          id: "receiver-" + this.config.id + "-" + vehicle,
          type: "vehicle",
          key: vehicle,
          parent: "",
          body: { name: this.view.get("vehicle", vehicle)?.body.name || "Vehicle" },
        });
      }
      if (!hasJob) {
        refs.push({
          id: "receiver-" + this.config.id + "-" + job,
          type: "job",
          key: job,
          parent: "",
          body: { name: this.view.get("job", job)?.body.name || "Repair", vehicle, status: "open" },
        });
      }
      if (refs.length) await request(endpoint, "/api/changes", { garage: remote.garage, ops: refs }, token);
      const result = await this.canRequest("/api/can/start", { vehicle, job, interface: iface });
      if (!result.capture) throw Error("Receiver did not identify its recording.");
      if (this.receiving) await this.receiving.catch(() => {});
      const links = { ...((await this.get("garages", this.config.id)).captureLinks || {}) };
      links[result.capture] = { endpoint, garage: remote.garage, cursor, token };
      await this.patch({ captureLinks: links });
      await this.fetchCaptures();
      return result;
    }
    hasOpenRecordings() {
      return Object.values(this.config.captureLinks || {}).some((link) => !link.finished);
    }
    async fetchCaptures() {
      if (this.receiving) return this.receiving;
      const cfg = this.config, links = { ...(cfg.captureLinks || {}) };
      if (!Object.keys(links).length) return;
      this.receiving = (async () => {
        let changed = false;
        for (const [key, link] of Object.entries(links)) {
          if (link.finished) continue;
          let cursor = link.cursor, ended = false;
          for (;;) {
            const page = await request(link.endpoint, "/api/changes?after=" + cursor, undefined, link.token);
            if (page.garage !== link.garage || !Array.isArray(page.ops)) {
              throw Error("Recording host garage changed.");
            }
            if (!page.ops.length) break;
            if (!Number.isSafeInteger(page.cursor) || page.cursor <= cursor) {
              throw Error("Receiver cursor did not advance.");
            }
            const ops = page.ops.filter((o) =>
              (o.type === "capture" && o.key === key) || (o.type === "chunk" && o.body.capture === key)
            );
            if (ops.length) {
              await this.receive(cfg.id, ops, link.endpoint);
              if (ops.some((o) => o.type === "capture" && o.body.ended)) ended = true;
            }
            cursor = page.cursor;
          }
          if (cursor !== link.cursor || ended) {
            links[key] = { ...link, cursor, finished: ended };
            changed = true;
          }
        }
        if (changed && this.config.id === cfg.id) {
          await this.patch({ captureLinks: links });
          await this.reload();
        }
      })();
      try {
        return await this.receiving;
      } finally {
        this.receiving = null;
      }
    }
    endpoint() {
      return this.config.mode === "independent"
        ? (this.config.disk || this.config.endpoint || localTarget())
        : (this.config.endpoint || this.config.disk);
    }
    async remote(path, body) {
      const host = this.endpoint();
      return request(host, path, body, host === this.config.endpoint ? this.config.token : "");
    }
  }
  return {
    open: async () => new Store(await openDB()).init(),
    Store,
    request,
    modeNames,
    normalizeURL,
    localTarget,
    dependencyOrder,
  };
})();
