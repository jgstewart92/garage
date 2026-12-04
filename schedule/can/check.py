"""Exercise the actual receiver using a disposable database, tty, and isolated vcan."""
import ctypes
import json
import os
from pathlib import Path
import pty
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time

base = Path(__file__).resolve().parent
lib = ctypes.CDLL(sys.argv[1])
libc = ctypes.CDLL(None)
libc.free.argtypes = [ctypes.c_void_p]
s = ctypes.c_char_p
outp = ctypes.POINTER(ctypes.c_void_p)
for fn, args in {
    "sc_can_start": [s, s, s, s, outp], "sc_can_test_serial": [s, s, ctypes.c_int, outp],
    "sc_can_status": [outp], "sc_can_stop": [outp], "sc_can_interfaces": [outp],
    "sc_can_recover": [s], "sc_can_shutdown": [],
}.items():
    getattr(lib, fn).argtypes = args

def request(name, *args, expected=0):
    buf = ctypes.c_void_p()
    status = getattr(lib, name)(*args, ctypes.byref(buf))
    try:
        obj = json.loads(ctypes.string_at(buf))
    finally:
        libc.free(buf)
    assert status == expected, (name, status, obj)
    return obj

def wait_for(fn):
    start = time.monotonic()
    while time.monotonic() - start < 5:
        result = fn()
        if result:
            return result
        time.sleep(.02)
    raise AssertionError("timed out waiting for " + repr(fn))

def read_frames(db, key):
    chunks = db.execute("SELECT body FROM operations WHERE type='chunk' AND body->>'$.capture'=? ORDER BY body->>'$.seq'", (key,))
    return [f for row in chunks for f in json.loads(row[0])["frames"]]

def metadata(db, key):
    return json.loads(db.execute("SELECT body FROM current_records WHERE type='capture' AND entity=?", (key,)).fetchone()[0])

def create_db(path):
    db = sqlite3.connect(path, isolation_level=None)
    db.executescript((base.parent / "schema.sql").read_text())
    db.execute("INSERT INTO operations(id,type,entity,parent,body) VALUES('fixture-v','vehicle','v','','{\"name\":\"test car\"}'),"
               "('fixture-j','job','j','','{\"vehicle\":\"v\",\"name\":\"test job\"}')")
    return db

def serial(path, db):
    master, slave = pty.openpty()
    try:
        request("sc_can_start", path, b"v", b"", b"slcan:/etc/passwd", expected=400)
        request("sc_can_test_serial", path, b"missing-vehicle", slave, expected=404)
        info = request("sc_can_test_serial", path, b"v", slave)
        assert info["active"] and info["capture"]
        key = info["capture"]
        assert lib.sc_can_recover(path) == 409
        request("sc_can_test_serial", path, b"v", slave, expected=409)
        os.write(master, b"t0552A")
        os.write(master, b"ABB\rT1ABCDEFF2aBcD0123\rr1238\rR000012344\r")
        os.write(master, b"tFFF100\rt0211GG\r" + b"z"*90 + b"\rF08\r")
        for i in range(200):
            os.write(master, f"t1211{i:02x}\r".encode())
        wait_for(lambda: request("sc_can_status")["frames"] == 204)
        os.close(master); master = -1
        wait_for(lambda: not request("sc_can_status")["active"])
        result = request("sc_can_stop")
        assert result["status"] == "disconnected", result
        items = read_frames(db, key)
        f = [f for f in items if "id" in f]
        assert [(r["id"], r["ext"], r["rtr"], r["dlc"], r["len"], r["data"]) for r in f[:4]] == [
            (0x55, False, False,2,2,"AABB"), (0x1abcdeff, True, False,2,2,"ABCD"),
            (0x123,False,True,8,0,""), (0x1234,True,True,4,0,"")]
        assert f[1]["adapterMs"] == 0x123 and all(x["clock"] == "host" and len(x["ts"].split(".")[1]) == 9 for x in f)
        assert [int(x["data"],16) for x in f[4:]] == list(range(200))
        assert [m["kind"] for m in items if "kind" in m] == ["malformed"]*3 + ["dropped","disconnect"]
        assert "count" not in next(m for m in items if m.get("kind") == "dropped")
        assert metadata(db,key)["frames"] == 204 and metadata(db,key)["chunks"] >= 3
        assert db.execute("SELECT count(*) FROM current_records WHERE type='service'").fetchone() == (0,)
        backup = sqlite3.connect(":memory:")
        db.backup(backup)
        assert read_frames(backup,key) == items
        backup.close()
        return items
    finally:
        if master >= 0: os.close(master)
        os.close(slave)
        lib.sc_can_shutdown()

def crash_child():
    req = request("sc_can_test_serial", os.fsencode(sys.argv[3]), b"v", int(sys.argv[4]))
    print(req["capture"], flush=True)
    time.sleep(10)

def crash(path, db):
    master, slave = pty.openpty()
    proc = subprocess.Popen([sys.executable, __file__, sys.argv[1], "crash", os.fsdecode(path), str(slave)],
                            pass_fds=(slave,), stdout=subprocess.PIPE, text=True)
    try:
        key = proc.stdout.readline().strip()
        assert key
        os.write(master, b"t1301AA\rt1301FB\r")
        wait_for(lambda: len(read_frames(db,key)) == 2)
        proc.kill(); proc.wait(timeout=3)
        assert lib.sc_can_recover(path) == 0 and lib.sc_can_recover(path) == 0
        rows = read_frames(db,key)
        assert [r.get("data",r.get("kind")) for r in rows] == ["AA","FB","interrupted"], rows
        assert metadata(db,key)["status"] == "interrupted" and metadata(db,key)["frames"] == 2
    finally:
        if proc.poll() is None: proc.kill(); proc.wait(timeout=3)
        proc.stdout.close()
        os.close(slave); os.close(master)

def refuse_batch(path, db):
    db.execute("CREATE TRIGGER reject_test_chunk BEFORE INSERT ON operations WHEN NEW.type='chunk' BEGIN SELECT RAISE(ABORT,'fixture write rejected'); END")
    master, slave = pty.openpty()
    try:
        info = request("sc_can_test_serial", path, b"v", slave)
        os.write(master,b"t1231A1\r")
        wait_for(lambda: not request("sc_can_status")["active"])
        assert request("sc_can_stop")["status"] == "failed"
        assert not read_frames(db,info["capture"]) and metadata(db,info["capture"])["frames"] == 0
    finally:
        os.close(master); os.close(slave); lib.sc_can_shutdown()
        db.execute("DROP TRIGGER reject_test_chunk")

def vcan(path, db):
    assert os.stat("/proc/self/ns/net").st_ino != int(os.environ["SCHEDULE_TEST_PARENT_NET"])
    assert [name for _,name in socket.if_nameindex()] == ["lo"]
    subprocess.run(["ip","link","add","scvtest0","type","vcan"],check=True)
    subprocess.run(["ip","link","set","scvtest0","up"],check=True)
    assert any(i["id"]=="can:scvtest0" for i in request("sc_can_interfaces")["interfaces"])
    request("sc_can_start", path,b"v",b"other-job",b"can:scvtest0",expected=404)
    info = request("sc_can_start",path,b"v",b"j",b"can:scvtest0")
    with socket.socket(socket.AF_CAN,socket.SOCK_RAW,socket.CAN_RAW) as source:
        source.setsockopt(socket.SOL_CAN_RAW,socket.CAN_RAW_FD_FRAMES,1)
        source.bind(("scvtest0",))
        # A test-only publisher bound to the newly created virtual interface.
        source.send(struct.pack("=IBBBB8s",0x345,2,0,0,0,b"\x10\xef"))
        source.send(struct.pack("=IBBBB8s",0x80000000 | 0x1abcdef,8,0,0,13,bytes(range(8))))
        source.send(struct.pack("=IBBBB8s",0x40000000 | 0x45,7,0,0,0,bytes(8)))
        source.send(struct.pack("=IBBBB64s",0x80000000 | 0x1f101010,64,7,0,0,bytes(range(64))))
        source.send(struct.pack("=IBBBB64s",0x17,12,4,0,0,bytes(range(12))))
        source.send(struct.pack("=IBBBB8s",0x20000000 | 0x04,8,0,0,0,bytes([0,1,0,0,0,0,0,0])))
    wait_for(lambda: request("sc_can_status")["frames"] == 6)
    status = request("sc_can_stop")
    assert status["status"] == "stopped" and status["frames"] == 6
    fk = info["capture"]; items = read_frames(db,fk)
    rows = [r for r in items if "id" in r]
    assert [r["id"] for r in rows]==[0x345,0x1abcdef,0x45,0x1f101010,0x17,0x04]
    assert [r["dlc"] for r in rows]==[2,13,7,15,9,8]
    assert [r["ext"] for r in rows]==[False,True,False,True,False,False]
    assert rows[2]["rtr"] and rows[2]["len"] == 0
    assert rows[0]["data"]=="10EF" and rows[3]["data"]==bytes(range(64)).hex().upper()
    assert rows[3]["fd"] and rows[3]["flags"]==7 and rows[4]["len"]==12
    assert rows[-1]["err"] and rows[-1]["data"]=="0001000000000000"
    assert items[-1]["kind"]=="dropped" and "count" not in items[-1]
    assert all(r["clock"]=="kernel" and len(r["ts"].split(".")[1])==9 for r in rows)
    assert metadata(db,fk)["job"]=="j"
    lib.sc_can_shutdown()
    return items

if len(sys.argv) > 2 and sys.argv[2] == "crash":
    crash_child()
else:
    with tempfile.TemporaryDirectory(prefix="schedule-can-") as tmp:
        path = str(Path(tmp)/"garage.sqlite3")
        db = create_db(path)
        fixture = serial(os.fsencode(path),db)
        crash(os.fsencode(path),db)
        refuse_batch(os.fsencode(path),db)
        if "--vcan" in sys.argv:
            fixture += vcan(os.fsencode(path),db)
        if "--fixture" in sys.argv:
            name = Path(sys.argv[sys.argv.index("--fixture")+1])
            header = {"format":"schedule-can","version":1,"name":"Synthetic receiver test","interface":"fixture","started":"2000-01-01T00:00:00Z"}
            name.write_text("".join(json.dumps(x,separators=(",",":"))+"\n" for x in [header]+fixture))
        assert db.execute("PRAGMA integrity_check").fetchone()==("ok",)
        db.close()
    print("SLCAN PTY 204 frames, malformed/disconnect/overrun, SQLite backup, forced crash recovery, rejected write: PASS")
    if "--vcan" in sys.argv:
        print("Isolated real SocketCAN vcan 6 classic/extended/RTR/FD/error frames, controller loss, kernel timestamps and exact payloads: PASS")
