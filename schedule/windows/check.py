#!/usr/bin/env python3
"""Run the packaged Windows executable in Wine against files and a serial port created by this check."""
from contextlib import contextmanager
import argparse
import json
import os
from pathlib import Path
import platform
import pty
import re
import selectors
import sqlite3
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import zipfile

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root/"web/test"))

def wpath(p):
    return "Z:"+str(Path(p).resolve()).replace("/", "\\")

def call(base, path, data=None, token=None, binary=False):
    h = {"Content-Type":"application/json"}
    if token: h["Authorization"] = "Bearer "+token
    req = urllib.request.Request(base+path, data=None if data is None else json.dumps(data).encode(), headers=h)
    with urllib.request.urlopen(req, timeout=8) as response:
        b=response.read()
        return b if binary else json.loads(b)

@contextmanager
def host(exe, dbpath, env):
    p = subprocess.Popen(["wine",str(exe),"--no-open","--database",wpath(dbpath),"--port","0"],
                         cwd=exe.parent,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    try:
        with selectors.DefaultSelector() as sel:
            sel.register(p.stdout,selectors.EVENT_READ)
            if not sel.select(18):
                raise RuntimeError("Windows host did not report its local port")
            line=p.stdout.readline().decode(errors="replace")
        if not re.fullmatch(r"Schedule ready http://127\.0\.0\.1:(\d+)/\s*",line):
            if p.poll() is not None: line += " " + p.stderr.read().decode(errors="replace")[-1000:]
            raise RuntimeError("Windows host startup failed: "+line)
        yield re.search(r"http://[^/]+",line).group()
    finally:
        if p.poll() is None: p.terminate()
        try: p.wait(timeout=4)
        except subprocess.TimeoutExpired: p.kill();p.wait(timeout=4)
        p.stdout.close();p.stderr.close()

def op(i,t,k,b,parent=""):
    return {"id":i,"type":t,"key":k,"parent":parent,"body":b}

def accepted(port, garage, ops, key=None):
    result=call(port,"/api/changes",{"garage":garage,"ops":ops},token=key)
    assert result["garage"]==garage

def wait_count(url, n):
    for _ in range(75):
        got=call(url,"/api/can/status")
        if got["frames"]==n: return got
        if not got["active"]: raise AssertionError(got)
        time.sleep(.04)
    raise AssertionError("CAN frame count did not reach "+str(n))

def install(exe, prefix, env):
    def run_program(command, *args):
        subprocess.run(["wine",str(command),*args],env=env,timeout=35,check=True,
                       stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    run_program(exe,"--install","--no-open")
    copies=list((prefix/"drive_c/users").glob("*/AppData/Local/Programs/Schedule/*/Schedule.exe"))
    installed,=[item for item in copies if item.read_bytes()==exe.read_bytes()]
    menu,=list((prefix/"drive_c/users").glob("*/AppData/Roaming/Microsoft/Windows/Start Menu/Programs/Schedule/Schedule.lnk"))
    assert menu.read_bytes().startswith(b"L\x00\x00\x00")
    assert installed.parent.name.encode("utf-16le") in menu.read_bytes()
    for name in (root/"windows/assets.txt").read_text().splitlines():
        assert (installed.parent/"web"/name).read_bytes()==(exe.parent/"web"/name).read_bytes(),name
    run_program(installed,"--init")
    default=installed.parents[3]/"Schedule/garage.sqlite3"
    assert default.is_file()
    with sqlite3.connect(default) as db:
        identity,=db.execute("SELECT value FROM meta WHERE key='garage'").fetchone()
    run_program(exe,"--install","--no-open")
    with sqlite3.connect(default) as db:
        assert db.execute("SELECT value FROM meta WHERE key='garage'").fetchone()==(identity,)
    return installed

def check_reader(f, raw_path):
    header={"format":"schedule-can","version":1,"name":"Synthetic FD","interface":"fixture","started":"2028-01-31"}
    frames=[{"ts":"1800000000.009000001","clock":"kernel","id":0x1fffffff,"ext":True,
             "fd":True,"rtr":False,"err":False,"flags":3,"dlc":9,"len":12,"data":"000102030405060708090AFF"},
            {"ts":"1800000000.009000002","kind":"dropped","count":7}]
    data=raw_path.read_text() if raw_path else "\n".join(json.dumps(r) for r in [header,*frames])+"\n"
    originals=list(map(json.loads,data.splitlines()))
    result=f.js("const log=ScheduleCAN.parseLog("+json.dumps(data)+");"
                "return ScheduleCAN.encodeLog(log.header, log.frames)")
    assert list(map(json.loads,result.splitlines()))==originals
    assert f.js("const f="+json.dumps(frames[0])+";f.len=10;"
                "try{ScheduleCAN.validateFrame(f);return false;}catch{return true;}")

def check_calendar_feed(exe, url):
    feed=exe.parents[4]/"Roaming/Schedule/events.tsv"
    feed.parent.mkdir(parents=True,exist_ok=True)
    with feed.open("x",encoding="utf-8") as f:
        f.write("2028-02-29\t17:12\tSynthetic local event\tWindows fixture\n")
    try:
        events=call(url,"/api/events")
        assert events["badLines"]==0 and [e["title"] for e in events["events"]]==["Synthetic local event"]
    finally:feed.unlink()

def read_backup(url, content):
    request=urllib.request.Request(url+"/api/read-backup",data=content,headers={"Content-Type":"application/vnd.sqlite3"})
    with urllib.request.urlopen(request,timeout=8) as response:return json.load(response)

def test(rootdir, exe, package, prefix, browser, raw_path):
    rootdir=Path(rootdir)
    dbpath=rootdir/"garage # 80%.sqlite3"
    env={**os.environ,"WINEPREFIX":str(prefix),"WINEDEBUG":"-all","WINEARCH":"win64",
         "WINEDLLOVERRIDES":"mscoree,mshtml=;winemenubuilder.exe=d","LIBGL_ALWAYS_SOFTWARE":"1"}
    env.pop("DISPLAY",None);env.pop("WAYLAND_DISPLAY",None)
    assert exe.read_bytes()[:2]==b"MZ"
    with zipfile.ZipFile(package) as z:
        assert z.testzip() is None
        for name in z.namelist():
            relative=Path(name).relative_to("Schedule")
            assert (exe.parent/relative).read_bytes()==z.read(name)
            if relative.parts[0]=="web":assert (root/relative).read_bytes()==z.read(name),str(relative)
    subprocess.run(["wine",str(exe),"--init","--database",wpath(dbpath)],env=env,timeout=40,check=True,
                   stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    with sqlite3.connect(dbpath) as db:
        assert db.execute("pragma integrity_check").fetchone()==("ok",)
    exe=install(exe,prefix,env)
    master,slave=pty.openpty()
    point=prefix/"dosdevices"/"com241"
    if point.is_symlink() or point.exists():raise RuntimeError("Synthetic COM241 is already assigned in the dedicated test prefix.")
    point.symlink_to(os.ttyname(slave))
    try:
        with host(exe,dbpath,env) as url:
            info=call(url,"/api/info"); garage=info["garage"]
            assert info["local"]
            check_calendar_feed(exe,url)
            assert b"Schedule" in call(url,"/",binary=True)
            accepted(url,garage,[op("v"+str(i),"vehicle","v"+str(i),{"name":"Fixture car "+str(i)}) for i in range(1,4)])
            sh=call(url,"/api/share",{"enabled":True}); key=sh["token"]; remote="http://127.0.0.1:"+str(sh["port"])
            try: call(remote,"/api/info");raise AssertionError("Unpaired caller accepted")
            except urllib.error.HTTPError as e:assert e.code==401
            assert not call(remote,"/api/info",token=key)["local"]
            if browser:
                from browser_check import Firefox
                profile=rootdir/"firefox";profile.mkdir()
                f=Firefox(profile)
                try:
                    f.go(url);f.click("Add vehicle");f.form({"name":"Fourth vehicle","year":"2004","make":"Fixture","model":"Port","miles":"1000","date":"2028-01-01"})
                    f.click("Parts","document.getElementById('tabs')");f.click("Add part");f.form({"name":"Port filter","number":"TEST","count":"3"})
                    f.click("Due","document.getElementById('tabs')");f.click("Add task");f.form({"name":"Oil change","months":"1","miles":"500","baselineDate":"2028-01-01","baselineMiles":"1000"})
                    f.click("Log work");f.js("document.querySelector('[name=date]').value='2028-01-31';document.querySelector('[name=odometer]').value='1200'")
                    f.click("Add part used");f.js("document.querySelector('.partsline select').selectedIndex=1");f.form({})
                    f.wait("document.getElementById('content').innerText.includes('2028-02-29')")
                    assert "1,700 mi" in f.js("return document.getElementById('content').innerText")
                    f.click("Parts","document.getElementById('tabs')");f.wait("document.getElementById('content').innerText.includes('2 ea')")
                    check_reader(f,raw_path)
                finally:f.stop()
            else:
                accepted(url,garage,[op("v-four","vehicle","v-four",{"name":"Fourth vehicle"}),
                     op("t1","task","task",{"vehicle":"v-four","name":"Oil change","months":1,"miles":500}),
                     op("p1","part","part",{"name":"Port filter","number":"TEST","unit":"ea"}),
                     op("s1","stock","stock",{"part":"part","qty":3}),
                     op("svc","service","svc",{"vehicle":"v-four","work":"Oil change","date":"2028-01-31","odometer":1200,"segment":"original","task":"task","status":"done","parts":[{"part":"part","qty":1}]})])
            saved=call(url,"/api/changes?after=0")["ops"]
            vehicle=next(o["key"] for o in saved if o["type"]=="vehicle" and o["body"]["name"]=="Fourth vehicle")
            a=op("offline-a","spec","item-a",{"vehicle":vehicle,"name":"A"})
            b=op("offline-b","spec","item-b",{"vehicle":vehicle,"name":"B"})
            for _ in range(2):
                accepted(remote,garage,[a],key)
                accepted(remote,garage,[b],key)
            start=call(url,"/api/can/start",{"vehicle":vehicle,"interface":"slcan:COM241","job":""})
            assert start["active"],start
            os.write(master,b"t5A52BEEF\rT1ABCDFA12beef0A10\rr2228\r")
            wait_count(url,3)
            stop=call(url,"/api/can/stop",{})
            assert stop["frames"]==3 and stop["status"]=="stopped",stop
            body=call(remote,"/api/changes?after=0",token=key)
            frames=[f for o in body["ops"] if o["type"]=="chunk" for f in o["body"]["frames"]]
            assert [(x["id"],x["data"]) for x in frames]==[(0x5a5,"BEEF"),(0x1abcdfa1,"BEEF"),(0x222,"")]
            assert frames[1]["adapterMs"]==0x0a10 and frames[2]["rtr"]
            backup=call(url,"/api/backup",binary=True)
            assert backup.startswith(b"SQLite format 3\0") and backup[18:20]==b"\x01\x01"
            decoded=read_backup(url,backup)
            assert decoded["garage"]==garage and len(decoded["ops"])==len(body["ops"]), (
                decoded["garage"]==garage,type(decoded["ops"]).__name__,len(decoded["ops"]),len(body["ops"]))
            assert [f for o in decoded["ops"] if o["type"]=="chunk" for f in o["body"]["frames"]]==frames
            legacy=rootdir/"legacy.sqlite3";legacy.write_bytes(backup)
            old=sqlite3.connect(legacy)
            try:assert old.execute("PRAGMA journal_mode=WAL").fetchone()==("wal",)
            finally:old.close()
            old_bytes=legacy.read_bytes()
            assert old_bytes[18:20]==b"\x02\x02" and read_backup(url,old_bytes)==decoded
            try:read_backup(url,old_bytes[:64]);raise AssertionError("Truncated SQLite backup accepted")
            except urllib.error.HTTPError as e:assert e.code==400
            assert not list(rootdir.glob(dbpath.name+".read-*")) and not list(rootdir.glob(dbpath.name+".bak-*"))
            restored=rootdir/"restored.sqlite3";restored.write_bytes(backup)
        with host(exe,restored,env) as url:
            assert call(url,"/api/info")["garage"]==garage
            history=call(url,"/api/changes?after=0")["ops"]
            assert len([o for o in history if o["id"] in ("offline-a","offline-b")])==2
            frames2=[f for o in history if o["type"]=="chunk" for f in o["body"]["frames"]]
            assert frames2==frames
            if browser:
                profile=rootdir/"restored-firefox";profile.mkdir()
                f=Firefox(profile)
                try:
                    f.go(url);f.wait("document.querySelectorAll('#vehicleSwitch option').length===4")
                    f.js("const s=document.getElementById('vehicleSwitch');s.value="+json.dumps(vehicle)+";s.dispatchEvent(new Event('change'));")
                    f.click("CAN","document.getElementById('tabs')");f.click("View log")
                    f.wait("document.getElementById('content').innerText.includes('Physical capture · UNVERIFIED')")
                    f.wait("document.getElementById('frameView')?.textContent.includes('BE EF')")
                    f.click("Replay in viewer")
                    f.wait("document.getElementById('frameView')?.textContent.includes('STD 222')")
                    display=f.js("return document.getElementById('frameView').textContent")
                    assert display.index("STD 5A5")<display.index("EXT 1ABCDFA1")<display.index("STD 222") and "RTR" in display
                finally:f.stop()
            with sqlite3.connect(restored) as db:
                assert db.execute("select count(*) from vehicles").fetchone()==(4,)
                assert db.execute("select count(*) from service_history where status='done'").fetchone()==(1,)
                assert db.execute("select on_hand,used from stock_balance").fetchone()==(2,1)
                assert db.execute("select due_date from due_calendar").fetchone()==("2028-02-29",)
                assert db.execute("select basis_miles,reading_miles,due_miles,due_date from maintenance_due").fetchone()==(1200,1200,1700,"2028-02-29")
                assert db.execute("select physical_capture,count(*) from vehicle_capture_status group by physical_capture").fetchall()==[("UNVERIFIED",4)]
                assert db.execute("pragma integrity_check").fetchone()==("ok",)
    finally:
        point.unlink(missing_ok=True);os.close(master);os.close(slave)
    print("PASS Windows x64 PE under Wine: per-user install/reinstall and Start menu shortcut, default garage preservation, live local calendar feed, fourth vehicle, service/due/stock, paired and rejected unpaired access, two-client double retry, classic/extended/RTR frames through a Windows COM port mapped to a synthetic PTY, binary SQLite backup read and restored after restart, legacy WAL backup and truncated read leave no temporary files, ZIP and installed asset parity.")
    print("User interface: "+("shipped pages in Linux Firefox against Windows host, full raw round trip and replay of restored frames" if browser else "HTTP API only"))
    versions=[" ".join(platform.uname()[i] for i in (0,2,4)),subprocess.check_output(["wine","--version"],text=True).strip()]
    if browser:versions.append(subprocess.check_output(["firefox","--version"],text=True).strip())
    print("Environment: "+", ".join(versions))
    print("Not covered here: Windows 11 itself, and a real CAN bus.")

if __name__=="__main__":
    ap=argparse.ArgumentParser()
    ap.add_argument("--browser",action="store_true")
    ap.add_argument("--raw-fixture",type=Path,help="Additional made-up raw CAN log for the shipped browser reader")
    ap.add_argument("--out",type=Path,default=root/"build/windows")
    ap.add_argument("--prefix",type=Path,default=root/"build/windows-test/prefix")
    args=ap.parse_args()
    args.prefix.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="schedule-win-") as tmp:
        test(tmp,args.out.resolve()/"Schedule/Schedule.exe",args.out.resolve()/"Schedule-Windows11-x64.zip",args.prefix.resolve(),args.browser,args.raw_fixture)
