#!/usr/bin/env python3
"""What can be checked of the Apple version without a Mac: store.c, called as Garage.m calls it, and the app's pages with Garage.m's
own bridge and policy (read from the file) in a headless Firefox, walked by testflow.js twice, with store.c and a file on disk behind them.
--store: only store.c, without a browser (the Mac's run does this).
--mutants: planted faults in store.c, the bridge and the page's policy must each fail. Not checked here: Garage.m itself, WebKit, signing."""
import ctypes
import http.server
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "test")]
import browser

APPLE, SQLITE = ROOT / "apple", ROOT / "third_party/sqlite-3.54.1"
LITERALS = r'(?:@?"(?:[^"\\]|\\.)*"\s*)+'


def text_of(source, name):
    """The value of an NSString constant of Garage.m, written over several lines."""
    m = re.search(r"NSString \*const " + name + r"\s*=\s*(" + LITERALS + ");", source)
    return "".join(json.loads(s.lstrip("@")) for s in re.findall(r'@?"(?:[^"\\]|\\.)*"', m[1]))


class Store:
    """store.c on a file."""
    def __init__(self, lib, path):
        self.lib, self.db = lib, ctypes.c_void_p()
        self.rc = lib.garage_open(str(path).encode(), ctypes.byref(self.db))

    def call(self, method, path, body=""):
        out = ctypes.c_void_p()
        status = self.lib.garage_call(self.db, method.encode(), path.encode(), body.encode(), ctypes.byref(out))
        text = ctypes.string_at(out).decode() if out else ""
        self.lib.sqlite3_free(out)
        return status, text

    def close(self):
        self.lib.sqlite3_close(self.db)


def build(folder, change=None):
    """store.c and SQLite as one library; SQLite's object is made once."""
    sqlite = Path(tempfile.gettempdir()) / f"garage-sqlite-{SQLITE.name}-{(SQLITE / 'sqlite3.c').stat().st_size}.o"
    if not sqlite.exists():
        subprocess.run(["cc", "-O1", "-fPIC", "-w", "-c", str(SQLITE / "sqlite3.c"), "-o", str(sqlite) + ".new"], check=True)
        Path(str(sqlite) + ".new").rename(sqlite)
    text = (APPLE / "store.c").read_text()
    if change:
        if text.count(change[0]) != 1:
            raise SystemExit(f"mutant does not apply: {change[0]}")
        text = text.replace(*change)
    folder.mkdir()
    (folder / "store.c").write_text(text)
    subprocess.run(["cc", "-std=c2x", "-O1", "-g", "-fPIC", "-shared", "-Wall", "-Wextra", "-Werror", "-I" + str(APPLE), "-I" + str(SQLITE),
                    str(folder / "store.c"), str(sqlite), "-lm", *([] if sys.platform == "darwin" else ["-Wl,-Bsymbolic"]), "-o", str(folder / "store.so")], check=True)
    lib = ctypes.CDLL(str(folder / "store.so"))
    lib.sqlite3_free.argtypes = [ctypes.c_void_p]
    lib.sqlite3_free.restype = None
    return lib


def store_rows(lib, folder):
    """Each check of the file and its requests: name, held."""
    rows = []
    ok = lambda name, value: rows.append((name, bool(value)))
    s = Store(lib, folder / "a.sqlite3")
    status, text = s.call("GET", "/api/info")
    me = json.loads(text)["garage"]
    ok("file: a new one has an identity of its own", s.rc == 0 and status == 200 and re.fullmatch("[0-9a-f]{32}", me))
    op = lambda i, **k: {"id": i, "type": "vehicle", "key": "car", "parent": "", "body": {"name": "A é \"q\""}, **k}
    post = lambda *ops, garage=me: s.call("POST", "/api/changes", json.dumps({"garage": garage, "ops": list(ops)}))
    got = lambda after=0: json.loads(s.call("GET", f"/api/changes?after={after}")[1])
    ok("changes: one is saved and comes back as it was", post(op("1"))[0] == 200 and got()["ops"] == [op("1")] and got()["cursor"] == 1 and got(1)["ops"] == [])
    ok("changes: the same one again is no second row", post(op("1"))[0] == 200 and len(got()["ops"]) == 1)
    ok("changes: another content under the same id is refused", post(op("1", body={"name": "B"}))[0] == 409)
    ok("changes: for another garage is refused", post(op("2"), garage="x")[0] == 409)
    ok("changes: a missing or foreign parent is refused", post(op("2", parent="none"))[0] == 409 and post(op("2", parent="1", key="other"))[0] == 409)
    bad = [op("3", type="alien"), op(""), op("3", key=""), op("3", body=[]), {"id": "3"}]
    ok("changes: a malformed one is refused", all(post(b)[0] == 400 for b in bad) and s.call("POST", "/api/changes", "{")[0] == 400)
    ok("changes: one bad one keeps its whole group out", post(op("4"), op("5", parent="none"))[0] == 409 and len(got()["ops"]) == 1)
    ok("changes: a later version of a record", post(op("6", parent="1", body={"name": "C"}))[0] == 200 and [o["id"] for o in got()["ops"]] == ["1", "6"])
    big = [op("p%d" % i, key="k%d" % i, body={"name": "x" * 30000}) for i in range(200)]
    for i in range(0, 200, 50):
        post(*big[i:i + 50])
    seen, at, pages = [], 0, 0
    while (page := got(at))["ops"]:
        seen += page["ops"]
        at, pages = page["cursor"], pages + 1
    ok("changes: 6 MB come in pages, each once and in order", [o["id"] for o in seen] == ["1", "6"] + [o["id"] for o in big] and 2 < pages < 10)
    ok("requests: an unknown one and a bad cursor are refused", s.call("GET", "/api/share2")[0] == 404 and s.call("GET", "/api/changes?after=-1")[0] == 400 and
       s.call("GET", "/api/changes?after=1x")[0] == 400)
    s.close()
    s = Store(lib, folder / "a.sqlite3")
    ok("file: opened again, it is the same garage", json.loads(s.call("GET", "/api/info")[1])["garage"] == me and [o["id"] for o in got()["ops"][:2]] == ["1", "6"])
    s.close()
    sql = lambda path, text: subprocess.run([sys.executable, "-c", "import sqlite3,sys;d=sqlite3.connect(sys.argv[1]);d.executescript(sys.argv[2]);d.commit()", str(path), text], check=True)
    sql(folder / "new.sqlite3", "PRAGMA user_version=2")
    sql(folder / "other.sqlite3", "CREATE TABLE mine(x);INSERT INTO mine VALUES(1)")
    (folder / "junk.sqlite3").write_bytes(b"not a database, and longer than a header" * 50)
    for name in ("new", "other", "junk"):
        before = (folder / f"{name}.sqlite3").read_bytes()
        s = Store(lib, folder / f"{name}.sqlite3")
        ok(f"file: {dict(new='a newer version', other='a database of something else', junk='no database')[name]} is refused and left as it is",
           s.rc != 0 and (folder / f"{name}.sqlite3").read_bytes() == before)
        s.close()
    return rows


def walk(lib, folder, web, source, flow):
    """testflow.js twice in Firefox, as two launches; the reports, and what the listener heard."""
    policy = text_of(source, "POLICY").replace("connect-src 'none'", "connect-src 'self'")   # the stand-in for Apple's message handlers needs a way out
    bridge = text_of(source, "BRIDGE")
    heard, reports, lock, engine = [], [], threading.Lock(), []
    fixture = ("window.webkit={messageHandlers:{garageStore:{postMessage:(m)=>fetch('/bridge',{method:'POST',body:JSON.stringify(m)}).then((r)=>r.text())},"
               "garageSave:{postMessage:async()=>''},garageTest:{postMessage:(m)=>fetch('/report',{method:'POST',body:m.report})}}};" + bridge)
    store = Store(lib, folder / "garage.sqlite3")

    class App(http.server.BaseHTTPRequestHandler):
        def log_message(self, *unused):
            pass

        def answer(self, data, kind="text/plain", status=200):
            self.send_response(status)
            for k, v in (("Content-Type", kind + "; charset=utf-8"), ("Content-Length", str(len(data))), ("Content-Security-Policy", policy)):
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            name = self.path.split("?")[0].strip("/") or "index.html"
            if name == "fixture.js":
                return self.answer(fixture.encode(), "application/javascript")
            if not re.fullmatch(r"[\w.-]+", name) or not (web / name).exists():
                return self.answer(b"", status=404)
            data = (web / name).read_bytes()
            if name == "index.html":
                data = data.replace(b'<script src="./compat.js">', b'<script src="./fixture.js"></script><script src="./compat.js">')
            self.answer(data, {"html": "text/html", "js": "application/javascript", "css": "text/css"}[name.rsplit(".", 1)[1]])

        def do_POST(self):
            body = self.rfile.read(int(self.headers["Content-Length"])).decode()
            if self.path == "/report":
                reports.append(json.loads(body))
                return self.answer(b"")
            m = json.loads(body)
            with lock:
                self.answer(store.call(m["method"], m["path"], m["body"])[1].encode())

    class Other(http.server.BaseHTTPRequestHandler):
        def log_message(self, *unused):
            pass

        def do_GET(self):
            heard.append(self.path)
            self.send_response(200)
            self.end_headers()

    app = http.server.ThreadingHTTPServer(("127.0.0.1", 0), App)
    other = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Other)
    for s in (app, other):
        threading.Thread(target=s.serve_forever, daemon=True).start()
    try:
        (folder / "profile").mkdir()
        for launch in range(2):
            f = browser.Firefox(folder / "profile")
            try:
                f.call("WebDriver:Navigate", {"url": f"http://127.0.0.1:{app.server_port}/"})
                engine.append(f.js("const t=document.getElementById('tooOld');return t?t.innerText:''"))   # enginecheck.js under the policy
                if engine[-1]:
                    reports.append({"ok": False, "error": "not walked", "steps": []})
                    break
                f.ready()
                f.js(flow.replace("(async () => {", "void (async () => {", 1).replace("127.0.0.1:48999", f"127.0.0.1:{other.server_port}") + ";return 1")
                for _ in range(600):
                    if len(reports) > launch:
                        break
                    time.sleep(0.1)
                else:
                    reports.append({"ok": False, "error": "no report"})
            finally:
                f.stop()
            if not reports[-1]["ok"]:
                break
        count = json.loads(store.call("GET", "/api/changes?after=0")[1])["ops"]
    finally:
        store.close()
        for s in (app, other):
            s.shutdown()
            s.server_close()
    return reports, heard, len(count), engine


def walk_rows(lib, folder, web, source, flow):
    reports, heard, count, engine = walk(lib, folder, web, source, flow)
    rows = [(f"pages: launch {n}, the app opens, not the old-engine message" + (": " + said.replace("\n", " ") if said else ""), not said)
            for n, said in enumerate(engine, 1)]
    for n, r in enumerate(reports, 1):
        rows.append((f"pages: launch {n}, {len(r['steps'])} steps" + ("" if r["ok"] else ": " + r["error"]), r["ok"]))
    if len(reports) == 2 and reports[1]["ok"]:
        a, b = reports
        rows.append(("pages: the second launch finds the first one's garage", not a["resumed"] and b["resumed"] and a["garage"] == b["garage"] and a["operations"] == b["operations"] == count))
    rows.append((f"pages: nothing reached another address{': ' + ' '.join(heard) if heard else ''}", not heard))
    return rows


STORE_MUTANTS = [
    ("a group half saved", 'if(began) sqlite3_exec(db,"ROLLBACK",NULL,NULL,NULL);', 'if(began) sqlite3_exec(db,"COMMIT",NULL,NULL,NULL);', "changes: one bad one"),
    ("another garage's changes taken", "if(!sqlite3_column_int(s,2))", "if(false)", "changes: for another garage"),
    ("a changed row under an old id taken", "if(!sqlite3_changes(db)){", "if(false){", "changes: another content"),
    ("a foreign database taken", "if(!empty) return SQLITE_NOTADB;", "(void)empty;", "file: a database of something else"),
    ("a newer file taken", "if(v>1) return SQLITE_MISMATCH;", "", "file: a newer version"),
]


def main(args):
    source, flow = (APPLE / "Garage.m").read_text(), (APPLE / "testflow.js").read_text()
    bad = 0
    with tempfile.TemporaryDirectory(prefix="garage-apple-") as t:
        t = Path(t)
        web = t / "web"
        subprocess.run([sys.executable, "-B", str(ROOT / "web/build-web.py"), str(web)], check=True, stdout=subprocess.DEVNULL)
        lib = build(t / "build")

        def fresh(name):
            (t / name).mkdir()
            return t / name
        rows = store_rows(lib, fresh("store")) + ([] if "--store" in args else walk_rows(lib, fresh("walk"), web, source, flow))
        for name, good in rows:
            print(("PASS " if good else "FAIL ") + name, flush=True)
            bad += not good
        print(f"apple checks (no Mac): {len(rows) - bad} PASS, {bad} FAIL")
        if "--mutants" in args:
            missed = 0

            def judge(name, rows, want):
                nonlocal missed
                hit = [n for n, good in rows if not good and n.startswith(want)]
                missed += not hit
                print(f"caught {name}: {hit[0][:150]}" if hit else f"SURVIVED {name}: {[n for n, g in rows if not g]}", flush=True)
            for n, (name, old, new, want) in enumerate(STORE_MUTANTS):
                judge(name, store_rows(build(t / f"m{n}", (old, new)), fresh(f"s{n}")), want)
            for n, (name, old, new) in enumerate((
                    ("pages that may connect", "connect-src 'none'", "connect-src *; img-src *"),
                    ("a bridge that loses the body", "body: body === null ? '' : JSON.stringify(body)", "body: ''"))):
                assert source.count(old) == 1, old
                judge(name, walk_rows(lib, fresh(f"w{n}"), web, source.replace(old, new).replace("img-src 'self' garage: data: blob:; ", "" if not n else "img-src 'self' garage: data: blob:; "), flow), "pages: ")
            print(f"apple mutants: {len(STORE_MUTANTS) + 2 - missed} of {len(STORE_MUTANTS) + 2} caught")
            bad += missed
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
