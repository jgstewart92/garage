#!/usr/bin/env python3
"""Exercise the Android APK through its own WebView, DocumentsUI, SQLite and a paired C receiver."""
import argparse
import json
import re
import sqlite3
from pathlib import Path
import tempfile

from emulator_ui import Emulator, PACKAGE, until
from paired_fixture import host, request, VCAN

FOURTH = "QA fourth vehicle"
PART = "Fixture filter"
FRAME = {"ts":"1800000000.000000123","clock":"kernel","id":0x6fb,"ext":False,
         "fd":False,"rtr":False,"err":False,"flags":0,"dlc":2,"len":2,"data":"00FF"}
MARK = {"ts":"1800000000.010000124","kind":"disconnect","message":"Synthetic adapter unplugged"}
HEADER = {"format":"schedule-can","version":1,"interface":"fixture","name":"QA imported CAN","started":"2028-01-31"}
LOG = "\n".join(json.dumps(x) for x in (HEADER,FRAME,MARK))+"\n"

def ok(condition, label):
    if not condition:raise AssertionError(label)
    print("PASS "+label,flush=True)

def content(web):return web.js("return document.getElementById('content').innerText")
def select_fourth(web):
    web.js("const s=document.getElementById('vehicleSwitch');const o=Array.from(s.options).find(x=>x.textContent==="+json.dumps(FOURTH)+");if(!o)throw Error('Fourth vehicle missing');s.value=o.value;s.dispatchEvent(new Event('change'));")

def snapshots(web):
    return web.js("const s=await GarageStore.open();return JSON.parse(await s.backup())")

def local_count(web):
    return web.js("const r=await scheduleNative.request('GET','/api/changes?after=0',null);return r.ops.filter(o=>o.type==='vehicle').length")

def oil(web,date,odometer):
    web.tab("Due")
    web.click("Log work")
    web.set_fields({"date":date,"odometer":odometer})
    web.click("Add part used")
    web.js("document.querySelector('.partsline select').selectedIndex=1")
    web.form({})

def setting(web):
    web.js("document.getElementById('garageSettings').click()")
    web.wait("document.querySelector('select[name=mode]')")

def close_setting(web):web.js("document.getElementById('closeDialog').click()")

def save_document(e,web,action):
    web.click(action)
    e.document_button(lambda a:a.get("text","").lower()=="save" and a.get("clickable")=="true")

def choose_document(e,web,action,name):
    web.click(action)
    # Stock DocumentsUI remembers its last folder. A Download search also works when
    # the initial view is Recent and the fixture was just pushed by ADB.
    e.document_button(lambda a:a.get("content-desc","") in ("Show roots","Open navigation drawer"))
    e.document_button(lambda a:a.get("text")=="Downloads" and a.get("resource-id")=="android:id/title")
    e.choose_file(name)

def spacing(web, artifacts):
    measured = web.js("""
        const buttons = [...document.querySelectorAll('#content .toolbar button')];
        const buttonBounds = label => buttons.find(b => b.textContent === label).getBoundingClientRect();
        const edit = buttonBounds('Edit vehicle');
        const csv = buttonBounds('Import vehicle CSV');
        const brand = document.querySelector('header .brand');
        const icon = brand.querySelector('.calendarMark').getBoundingClientRect();
        const title = brand.querySelector('.calendarMark + span').getBoundingClientRect();
        const divider = brand.querySelector('.divider').getBoundingClientRect();
        const range = document.createRange();
        range.selectNodeContents([...brand.childNodes].find(n => n.nodeType === Node.TEXT_NODE && n.textContent.includes('Vehicles')));
        const vehicles = range.getBoundingClientRect();
        return {
            toolbarButtons: csv.left - edit.right,
            toolbarSameRow: Math.abs(csv.top - edit.top) < 1,
            iconToTitle: title.left - icon.right,
            titleToDivider: divider.left - title.right,
            dividerToVehicles: vehicles.left - divider.right,
            viewport: window.innerWidth,
            devicePixelRatio: window.devicePixelRatio
        };
    """)
    gaps = [measured[key] for key in ("toolbarButtons", "iconToTitle", "titleToDivider", "dividerToVehicles")]
    ok(measured["toolbarSameRow"] and min(gaps) >= 7.5,
       "stock WebView separates both toolbar buttons and all masthead labels")
    print("Measured CSS pixels " + json.dumps(measured, sort_keys=True), flush=True)
    (artifacts / "android-spacing.json").write_text(json.dumps(measured, indent=2) + "\n")

def local_flow(e,tmp,artifacts):
    e.reset()
    web=e.launch()
    # The first three are intentional stand-ins for private vehicles. The fourth is
    # initialized using the shipped Add Vehicle UI, starting with a blank form.
    web.js("const s=await GarageStore.open();await s.save([1,2,3].map(i=>({id:'qa-seed-'+i,type:'vehicle',key:'qa-seed-'+i,parent:'',body:{name:'QA seed '+i,segment:'original'}})))")
    e.stop(web)
    web=e.launch()
    ok(local_count(web)==3,"three fixture vehicles loaded from native SQLite")
    web.click("Add vehicle")
    web.form({"name":FOURTH,"year":"2004","make":"Fixture","model":"Test","date":"2027-01-01","miles":"1000"})
    select_fourth(web)
    ok(local_count(web)==4,"fourth vehicle initialized in the APK Add Vehicle form")
    web.tab("Parts")
    web.click("Add part")
    web.form({"name":PART,"number":"TEST-04","count":"3"})
    web.tab("Due")
    web.click("Add task")
    web.form({"name":"Oil change","months":"1","miles":"500","baselineDate":"2028-01-01","baselineMiles":"1000"})
    oil(web,"2028-01-31","1200")
    ok(all(n in content(web) for n in ("2028-02-29","1,700 mi","2028-01-31","1,200 mi")),
       "due date, mileage and source service based on January oil change")
    spacing(web, artifacts)
    web.tab("Parts")
    ok("2 ea" in content(web) and "1 used" in content(web),"one filter deducted from three")
    web.tab("History")
    ok(all(n in content(web) for n in ("Oil change","Completed",PART,"2028-01-31")),"completed oil change and filter in history")
    e.capture(artifacts/"android-history.png")
    web.tab("Jobs")
    web.click("Add job")
    web.form({"name":"Fixture repair","checks":"Inspect test sensor"})
    web.tab("CAN")
    raw=tmp/"schedule-fixture.jsonl"
    raw.write_text(LOG)
    e.adb("push",raw,"/sdcard/Download/"+raw.name)
    choose_document(e,web,"Import raw log",raw.name)
    web.wait("document.querySelector('#frameView')?.innerText.includes('DISCONNECT')")
    ok("00 FF" in content(web) and FRAME["ts"] in content(web),"Android DocumentsUI raw log import preserves timestamp, bytes and disconnect")
    ok("Physical capture · UNVERIFIED" in content(web),"imported synthetic log leaves physical capture UNVERIFIED")
    web.click("Replay in viewer")
    web.wait("document.querySelector('#frameView')?.innerText.includes('DISCONNECT')")
    save_document(e,web,"Export raw log")
    data=snapshots(web)
    cap=next(o for o in data["ops"] if o["type"]=="capture")
    exported="schedule-can-"+cap["key"]+".jsonl"
    out=e.adb("exec-out","cat","/sdcard/Download/"+exported)
    lines=[json.loads(line) for line in out.splitlines()]
    ok(lines==[HEADER,FRAME,MARK],"Android DocumentsUI export and replay round-trip all fields and markers")
    setting(web)
    save_document(e,web,"Download garage backup")
    basename="schedule-"+data["garage"][:12]+".json"
    actual=json.loads(e.adb("exec-out","cat","/sdcard/Download/"+basename))
    ok({o["id"] for o in actual["ops"]}=={o["id"] for o in data["ops"]},"backed up all native records and recording chunks")
    close_setting(web)
    e.stop(web)
    # SQLite checked outside the app after process death. WAL is disabled in the
    # native bridge, and the host copy is read only inside the disposable directory.
    dbfile=tmp/"android-closed.sqlite3"
    dbfile.write_bytes(e.adb("exec-out","run-as",PACKAGE,"cat","databases/garage.sqlite3",binary=True))
    with sqlite3.connect(dbfile) as db:
        ok(db.execute("PRAGMA integrity_check").fetchone()[0]=="ok" and
           db.execute("SELECT count(*) FROM operations WHERE type='vehicle'").fetchone()[0]==4,
           "force-stopped Android SQLite database contains four vehicles and passes integrity check")
    web=e.launch()
    select_fourth(web)
    web.tab("Due")
    ok("1,700 mi" in content(web),"cold restart retains due task and service")
    e.stop(web)
    e.reset()
    web=e.launch()
    ok(local_count(web)==0,"fresh application storage starts empty before recovery")
    setting(web)
    choose_document(e,web,"Restore garage backup",basename)
    web.wait("!document.getElementById('dialog').open")
    select_fourth(web)
    web.tab("Parts")
    ok(local_count(web)==4 and "2 ea" in content(web),"DocumentsUI backup restored to empty native SQLite with correct stock")
    web.tab("CAN")
    web.click("View log")
    web.wait("document.querySelector('#frameView')?.innerText.includes('DISCONNECT')")
    ok("00 FF" in content(web),"backup restore returns the original recording in Android viewer")
    return web

def paired_flow(e,web,tmp,artifacts):
    with host(tmp) as (port,fixtures):
        share=request(port,"/api/share",{"enabled":True})
        setting(web)
        web.set_fields({"mode":"replica","host":"http://10.0.2.2:"+str(share["port"]),"token":share["token"],"copy":"copy"})
        web.click("Apply mode")
        web.wait("document.getElementById('garageStatus').innerText.includes('Offline + sync')")
        close_setting(web)
        select_fourth(web)
        info=request(port,"/api/info")
        before=request(port,"/api/changes?after=0")["ops"]
        part=next(x["key"] for x in before if x["type"]=="part")
        ok(len([o for o in before if o["type"]=="vehicle"])==4,"paired native C LAN listener received the four-vehicle garage")
        web.tab("Jobs")
        web.click("Record CAN","document.querySelector('#content')")
        web.wait("document.querySelector('[name=interface]')?.innerText.includes('"+VCAN+"')")
        ok(web.js("return document.querySelector('[name=job]').selectedOptions[0].textContent")=="Fixture repair",
           "repair-attached receive-only recording offers the receiver's isolated vcan device")
        web.form({"interface":"can:"+VCAN})
        fixtures.write("one\n")
        fixtures.flush()
        until(lambda:request(port,"/api/can/status").get("frames")==1,"First kernel CAN frame")
        request(port,"/api/share",{"enabled":False})
        fixtures.write("two\n")
        fixtures.flush()
        until(lambda:request(port,"/api/can/status").get("frames")==2,"Persist second kernel frame without Android client")
        # Both peers edit while disconnected.
        oil(web,"2028-02-29","1700")
        ok("pending" in web.js("return document.getElementById('garageStatus').innerText"),"offline Android oil change queued")
        request(port,"/api/changes",{"garage":info["garage"],"ops":[{
            "id":"qa-host-restock","type":"stock","key":"qa-host-restock","parent":"",
            "body":{"part":part,"qty":2,"date":"2028-02-29","note":"Synthetic peer restock"}}]})
        request(port,"/api/share",{"enabled":True})
        # The page's own periodic reconnect must complete even without a manual sync.
        web.wait("document.getElementById('garageStatus').innerText.includes('Up to date')",24)
        web.tab("CAN")
        web.click("Stop recording")
        web.wait("!Array.from(document.querySelectorAll('#content button')).some(b=>b.textContent==='Stop recording')",12)
        captures=request(port,"/api/changes?after=0")["ops"]
        current=next(o for o in captures if o["type"]=="capture" and o["body"].get("interface")=="can:"+VCAN)
        css="Array.from(document.querySelectorAll('#content tr')).find(r=>r.innerText.includes('"+VCAN+"')).querySelector('button')"
        web.wait(css)
        web.js(css+".click()")
        web.wait("document.querySelector('#frameView')?.innerText.includes('1F101010')")
        web.click("Replay in viewer")
        web.wait("document.querySelector('#frameView')?.innerText.includes('1F101010')")
        e.capture(artifacts/"android-can-replay.png")
        ok("00 81 FE" in content(web) and "00 01 02 03 04 05 06 07 08 09 0A 0B" in content(web),
           "WebView replays kernel Classic and extended FD frames saved through client disconnect")
        ok("Physical capture · UNVERIFIED" in content(web),"kernel vcan capture leaves the fourth vehicle physically UNVERIFIED")
        for _ in range(2):
            request(port,"/api/share",{"enabled":False})
            request(port,"/api/share",{"enabled":True})
            setting(web)
            web.click("Sync now")
            web.wait("document.querySelector('#fields .statusline')?.innerText.includes('Up to date')")
            close_setting(web)
        web.tab("Parts")
        ok("3 ea" in content(web) and "2 used" in content(web),"two reconnections preserve both edits and exact on-hand count")
        web.tab("Due")
        ok("2028-03-29" in content(web) and "2,200 mi" in content(web),"offline oil change advances both deadlines after sync")
        web.tab("History")
        ok(content(web).count("Completed")==2,"exactly two completed services on Android")
        op=request(port,"/api/changes?after=0")["ops"]
        cap=current["key"]
        frames=[f for o in op if o["type"]=="chunk" and o["body"]["capture"]==cap for f in o["body"]["frames"]]
        ok([f["id"] for f in frames]==[0x345,0x1f101010] and [f["data"] for f in frames]==["0081FE","000102030405060708090A0B"] and all(re.fullmatch(r"\d+\.\d{9}",f["ts"]) and f["clock"]=="kernel" for f in frames) and frames[1]["ext"] and frames[1]["fd"] and frames[1]["flags"]==5,
           "peer backup keeps exact frame order, bytes, IDE, FD flags and kernel nanoseconds")
        ok(sum(o["type"]=="service" for o in op)==2 and len({o["id"] for o in op})==len(op),
           "receiver contains two unique services with no duplicate operations")
        data=snapshots(web)
        ok(any(o["type"]=="job" and o["body"].get("status")!="done" for o in data["ops"]) and
           any(o["type"]=="capture" and o["key"]==cap and o["body"].get("job") for o in data["ops"]),
           "paired recording in backup linked to an open repair")
        setting(web)
        web.set_fields({"mode":"direct","host":"http://10.0.2.2:"+str(share["port"]),"token":share["token"]})
        web.click("Apply mode")
        web.wait("document.getElementById('garageStatus').innerText.includes('Shared live')")
        close_setting(web)
        select_fourth(web)
        web.tab("Parts")
        ok("3 ea" in content(web),"shared live mode reads the verified receiver balance")
        (artifacts/"synthetic-android-backup.json").write_text(json.dumps(data))
        with sqlite3.connect(tmp/"host.sqlite3") as db:
            ok(db.execute("SELECT on_hand,used FROM stock_balance").fetchone()==(3,2),"receiver SQLite stock independently matches the APK")
        setting(web)
        web.set_fields({"mode":"independent"})
        web.click("Apply mode")
        web.wait("document.getElementById('garageStatus').innerText.includes('Independent')")
        close_setting(web)
        select_fourth(web)
        web.tab("Due")
        return data

if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--serial",default="emulator-5582")
    parser.add_argument("--adb-port",type=int,default=5043)
    parser.add_argument("--evidence",required=True,type=Path)
    args=parser.parse_args()
    args.evidence.mkdir(parents=True,exist_ok=True)
    emulator=Emulator(args.adb_port,args.serial)
    with tempfile.TemporaryDirectory(prefix="schedule-android-qa-") as folder:
        work=Path(folder)
        web=local_flow(emulator,work,args.evidence)
        try: paired_flow(emulator,web,work,args.evidence)
        finally: emulator.stop(web)
    print("Android acceptance PASS",flush=True)
