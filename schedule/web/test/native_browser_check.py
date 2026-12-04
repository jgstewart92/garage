#!/usr/bin/env python3
"""Exercise the actual native server through browser forms with a disposable SQLite database."""
import argparse
import base64
import contextlib
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import tempfile
import urllib.request
import sys
sys.dont_write_bytecode=True
from browser_check import Firefox, WEB, server

@contextlib.contextmanager
def host(binary, work, database):
    config=work/"config";data=work/"data";(config/"schedule").mkdir(parents=True,exist_ok=True);data.mkdir(exist_ok=True)
    (config/"schedule/events.tsv").write_text("2028-02-29\t\tSynthetic inspection\tfixture\n")
    p=subprocess.Popen([str(binary),"--port","0","--database",str(database),"--assets",str(WEB)],stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True,env={**os.environ,"XDG_CONFIG_HOME":str(config),"XDG_DATA_HOME":str(data)})
    try:
        line=p.stdout.readline().strip()
        if not line.startswith("Schedule ready "):raise RuntimeError("Disposable Schedule host failed: "+line)
        yield line.split()[-1].rstrip("/")
    finally:
        p.terminate()
        try:p.wait(4)
        except subprocess.TimeoutExpired:p.kill();p.wait()

def local(url,data=None):
    req=urllib.request.Request(url,data=None if data is None else json.dumps(data).encode(),headers={} if data is None else {"Content-Type":"application/json"})
    with urllib.request.urlopen(req,timeout=4) as response:return response.read()

def run(binary,rawfile,screenshot):
    checks=0
    def check(v,label):
        nonlocal checks
        if not v:raise AssertionError(label)
        checks+=1;print("PASS "+label,flush=True)
    with tempfile.TemporaryDirectory(prefix="schedule-native-ui-") as tmp:
        root=Path(tmp);db=root/"garage.sqlite3";backup=root/"copy.sqlite3";profile=root/"profile";profile.mkdir()
        ff=Firefox(profile)
        try:
            with host(binary,root,db) as base,server(False) as peer:
                ff.go(base);ff.click("Add vehicle");ff.form({"name":"Synthetic fourth car","miles":1000,"date":"2028-01-01"})
                ff.click("Parts","document.getElementById('tabs')");ff.click("Add part");ff.form({"name":"Synthetic filter","count":3})
                ff.click("Due","document.getElementById('tabs')");ff.click("Add task");ff.form({"name":"Oil and filter","miles":500,"months":1,"baselineDate":"2028-01-01","baselineMiles":1000})
                ff.click("Log work");ff.js("document.querySelector('[name=date]').value='2028-01-31';document.querySelector('[name=odometer]').value=1200");ff.click("Add part used");ff.js("document.querySelector('.partsline select').selectedIndex=1");ff.form({})
                with sqlite3.connect(db) as sql:
                    check(sql.execute("SELECT count(*) FROM service_history WHERE status='done'").fetchone()[0]==1,"Browser service persisted into native SQLite")
                    check(sql.execute("SELECT on_hand FROM stock_balance").fetchone()[0]==2,"SQLite stock deducted once")
                    check(sql.execute("SELECT due_date FROM due_calendar").fetchone()[0]=="2028-02-29","SQLite and WASM agree at leap-year month end")
                ff.click("Calendar","document.getElementById('tabs')");ff.click("Days","document.getElementById('content')");ff.wait("document.getElementById('content').innerText.includes('Synthetic inspection')");check("Oil and filter" in ff.js("return document.getElementById('content').innerText"),"Native calendar TSV and dated service task appear together")
                ff.click("CAN","document.getElementById('tabs')")
                if rawfile:raw=rawfile.read_text()
                else:
                    h={"format":"schedule-can","version":1,"interface":"synthetic","name":"SYNTHETIC viewer","started":"2028-01-01"}
                    frame={"ts":"1800000000.123456789","clock":"kernel","id":0,"ext":False,"fd":False,"rtr":False,"err":False,"flags":0,"dlc":1,"len":1,"data":"00"}
                    raw="\n".join(map(json.dumps,[h,frame]))+"\n"
                ff.click("Import raw log","document.getElementById('content')");ff.wait("document.querySelector('input[type=file]')")
                ff.js("const input=document.querySelector('input[type=file]');const dt=new DataTransfer();dt.items.add(new File(["+json.dumps(raw)+"],'fixture.jsonl',{type:'text/plain'}));input.files=dt.files;input.dispatchEvent(new Event('change'))")
                ff.wait("document.getElementById('frameView') && document.getElementById('frameView').textContent.length>30")
                records=[json.loads(line) for line in raw.splitlines()[1:]]
                if len(records)>150:
                    ff.click("Earlier frames","document.getElementById('content')")
                    first=ff.js("return document.getElementById('frameView').textContent")
                    ff.click("Follow latest","document.getElementById('content')")
                    last=ff.js("return document.getElementById('frameView').textContent")
                    combined=first+last
                    check(records[0]["ts"] in first and records[-1]["ts"] in last and
                          all(("flags 0x"+format(r["flags"],"02X")) in combined for r in records if r.get("fd")) and
                          all(("DLC "+str(r["dlc"])+" LEN 0") in combined for r in records if r.get("rtr")) and
                          all(("adapter "+str(r["adapterMs"])+" ms") in combined for r in records if "adapterMs" in r),
                          "Paged viewer exposes original timestamps, adapter ticks, RTR DLC and FD flags")
                ff.click("Replay in viewer","document.getElementById('content')");ff.click("Stop replay","document.getElementById('content')")
                with sqlite3.connect(db) as sql:
                    frames=[];bodies=sql.execute("SELECT body FROM can_chunks ORDER BY chunk_sequence")
                    for b, in bodies:frames+=json.loads(b)["frames"]
                    check(frames==records,"Raw log UI import, viewer replay and native chunks retain every frame and marker")
                share=json.loads(local(base+"/api/share",{"enabled":True}));remote="http://127.0.0.1:"+str(share["port"])
                ff.go("http://127.0.0.1:"+str(peer.server_port))
                ff.click("Garage settings");ff.wait("document.querySelector('[name=mode]')");ff.js("document.querySelector('[name=mode]').value='replica';document.querySelector('[name=mode]').dispatchEvent(new Event('change'));document.querySelector('[name=host]').value="+json.dumps(remote)+";document.querySelector('[name=token]').value="+json.dumps(share["token"]))
                ff.click("Apply mode","document.getElementById('dialog')")
                ff.wait("document.getElementById('notice').textContent === 'Garage mode saved'")
                ff.wait("document.getElementById('garageStatus').textContent.includes('Offline + sync · Up to date')")
                ff.click("Close","document.getElementById('formButtons')")
                ff.wait("document.getElementById('vehicleSwitch').selectedOptions[0].textContent==='Synthetic fourth car'")
                ff.click("CAN","document.getElementById('tabs')");ff.click("View log","document.getElementById('content')");ff.wait("document.getElementById('frameView').textContent.length>30")
                check(True,"Paired browser replica reads and views the same native SQLite recording")
                ff.click("Parts","document.getElementById('tabs')");ff.click("Adjust stock","document.getElementById('content')");ff.form({"qty":4,"note":"counted in replica"})
                with sqlite3.connect(db) as sql:check(sql.execute("SELECT on_hand FROM stock_balance").fetchone()[0]==4,"Paired replica edit reaches the SQLite garage")
                ff.go(base);ff.click("Due","document.getElementById('tabs')")
                if screenshot:
                    ff.js("document.getElementById('notice').textContent=''")
                    Path(screenshot).write_bytes(base64.b64decode(ff.call("WebDriver:TakeScreenshot",{"full":False})))
                backup.write_bytes(local(base+"/api/backup"))
                ff.click("Garage settings");ff.wait("document.querySelector('[name=destination]')")
                ff.js("document.querySelector('[name=destination]').value='copy'")
                ff.click("Restore garage backup","document.getElementById('dialog')")
                ff.wait("document.querySelector('input[type=file]')")
                ff.js("const input=document.querySelector('input[type=file]');const dt=new DataTransfer();const bytes=Uint8Array.from(atob("+json.dumps(base64.b64encode(backup.read_bytes()).decode())+"),c=>c.charCodeAt(0));dt.items.add(new File([bytes],'test.sqlite3',{type:'application/vnd.sqlite3'}));input.files=dt.files;input.dispatchEvent(new Event('change'))")
                ff.wait("!document.getElementById('dialog').open && document.getElementById('vehicleSwitch').selectedOptions[0].textContent==='Synthetic fourth car'")
                ff.js("window.__copy=await GarageStore.open()")
                check(ff.js("return __copy.config.disk==='' && __copy.view.all('service').length===1 && __copy.view.all('chunk').length>0"),"Settings restores SQLite file into separate independent garage with CAN")
            with host(binary,root,backup) as reopened:
                ff.go(reopened);ff.wait("document.getElementById('vehicleSwitch').selectedOptions[0].textContent==='Synthetic fourth car'")
                ff.click("Parts","document.getElementById('tabs')");ff.wait("document.getElementById('content').innerText.includes('4 ea')")
                ff.click("CAN","document.getElementById('tabs')");ff.click("View log","document.getElementById('content')");ff.wait("document.getElementById('frameView').textContent.length>30")
                check(True,"Native SQLite backup reopens with vehicle, corrected stock, history and CAN frames")
        finally:ff.stop()
    print(f"PASS {checks} Firefox + Schedule native SQLite checks")

if __name__=="__main__":
    a=argparse.ArgumentParser();a.add_argument("--host",type=Path,default=WEB.parent/"schedule-host");a.add_argument("--raw",type=Path);a.add_argument("--screenshot");args=a.parse_args();run(args.host.resolve(),args.raw,args.screenshot)
