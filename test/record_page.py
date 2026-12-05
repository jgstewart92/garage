"""The Record page, the readable tables and the CSV weight, in garage_check.py's browser, with a stand-in for the phone's side.

The stand-in answers with what the app's own Java said about the recorder's real files (recording_check.py), and writes down
every call. What the page shows and stores is judged against a second reading of those files."""
from decimal import ROUND_HALF_UP, Decimal
import json
from pathlib import Path
import tempfile

import recording_check

MPH = 0.44704   # m/s, by definition


def fixed(v, digits):
    """A number as the page's toFixed writes it: the exact binary value, a tie away from zero."""
    return str(Decimal(v).quantize(Decimal(1).scaleb(-digits), rounding=ROUND_HALF_UP))


TABS = "document.getElementById('tabs')"
DLG = "document.getElementById('dialog')"
CONTENT = "document.getElementById('content')"
PHONE = r"""
window.__calls=[];window.__perm=__PERM;window.__files=__FILES;window.__on=null;window.__read='';window.__piece=[];
const report=(s,n)=>'state\t'+s+'\nelapsed_s\t75.500\nrows\t15100\nlost\t'+n+'\n'+(__on&&__on[2]?'markers\t2\naudio_gaps\t1\naudio_gap_s\t0.500\n':'')+
 'channel\tname\tunit\trate_hz\twritten\tearly\tlate\tbad\tfull\n'+(__on&&__on[0]?'channel\tacceleration_x\tm/s^2\t200\t15100\t0\t0\t0\t0\n':'')+
 (__on&&__on[1]?'channel\tlatitude\tdeg\t1\t0\t0\t0\t0\t0\n':'');
window.__last='';
window.GarageRecorder={
 allow(w){if(__perm[w])return true;__calls.push('ask '+w);return false;},
 state(){return JSON.stringify({recording:!!__on,name:__on?'now':null,report:__on?report('recording',7):__last,voice:__perm.voice,location:__perm.location,notice:__perm.notice,askNotice:true});},
 start(m,l,v){__calls.push('start '+[m,l,v]);__on=[m,l,v];return '';},
 stop(){__calls.push('stop');__last=report('stopped',7);__on=null;},
 list(){return JSON.stringify(__files.list);},
 rename(a,b){__calls.push('rename '+a+' '+b);if(b==='kill')return 'There is already a recording kill.';__files.list.find(r=>r.name===a).name=b;return '';},
 remove(a){__calls.push('remove '+a);__files.list=__files.list.filter(r=>r.name!==a);return '';},
 share(a){__calls.push('share '+a);return '';},
 open(a){__read='';setTimeout(()=>{const g=__files.logs[a];__read=JSON.stringify(g[0]);__piece=g[1];},150);},
 opened(){return __read;},piece(k){return __piece[k]||'';},close(){__calls.push('close');__piece=[];},
};"""
NO = {"voice": False, "location": False, "notice": False}
made = {}


def phone_files():
    """The stand-in's files, made once: the Java's list and its answers, and the logs they came from."""
    if not made:
        t = Path(made.setdefault("tmp", tempfile.TemporaryDirectory(prefix="garage-page-")).name)
        d, classes = recording_check.data(t), recording_check.build(t / "build")
        made["dir"], made["answers"] = d, {}
        for p in sorted(d.glob("*.dlog.csv")):
            name = p.name[:-9]
            made["answers"][name] = (json.loads(recording_check.call(classes, "read", p, t / "text")), (t / "text").read_text(), p.read_text())
        made["list"] = json.loads(recording_check.call(classes, "list", d))
    logs = {n: [got, [text[i:i + 262144] for i in range(0, len(text), 262144)]] for n, (got, text, _) in made["answers"].items()}
    return json.dumps({"list": made["list"], "logs": logs})


def run(f, base):
    """Each check's name and whether it held, in order. Starts on a fresh, empty garage."""
    results = []

    def ok(name, value, detail=""):
        results.append((name, bool(value), detail))
    try:
        checks(f, base, ok)
    except (AssertionError, RuntimeError, TypeError) as e:
        ok("stopped: " + str(e).split("\n")[0][:200], False)
    return results


def checks(f, base, ok):
    f.js("localStorage.setItem('garage.scale','all')")
    f.go(base)
    for name, lb in (("Test kart", "400"), ("Test truck", "4500")):
        f.click("Add vehicle")
        f.form({"name": name, "weight_lb": lb})
    f.click("Events", TABS)
    f.click("Add event")
    f.form({"date": "2028-06-01", "club": "Setup club"})
    f.click("New setup")
    f.form({"label": "Base", "camber_deg_LF": "-2.25"})
    text = lambda sel="content": f.js(f"return document.getElementById('{sel}').innerText")
    calls = lambda: f.js("return __calls.splice(0)")
    put = lambda perm=NO: f.js(PHONE.replace("__PERM", json.dumps(perm), 1).replace("__FILES", phone_files(), 1))
    states = lambda: f.js("return Array.from(document.querySelectorAll('.record .switch')).map(b=>b.dataset.source+' '+b.querySelector('.state').textContent+' '+b.getAttribute('aria-checked')).join()")
    flip = lambda name: f.js(f"document.querySelector('.switch[data-source={name}]').click()")
    go = lambda: f.js("document.querySelector('.record .go').click()")
    off = "motion OFF false,location OFF false,voice OFF false,notice OFF false"

    def choose(name):
        f.js("const s=document.getElementById('vehicleSwitch');s.value=Array.from(s.options).find(o=>o.textContent===" + json.dumps(name) +
             ").value;s.dispatchEvent(new Event('change'))")

    again = f.js("window.__syncs=0;const P=GarageStore.Store.prototype,was=P.sync;P.sync=function(){window.__syncs++;return was.call(this)};"
                 "window.dispatchEvent(new Event('online'));await new Promise(r=>setTimeout(r,300));P.sync=was;return __syncs")
    ok("the garage is not read again when nothing can have changed it", again == 0, str(again))

    put()
    f.click("Record", TABS)
    f.wait("document.querySelector('.record .go')")
    ok("Record: every switch is off at first, and opening the page asks for no permission", states() == off and calls() == [])
    sizes = f.js("""const lum=c=>{const v=c.match(/\\d+/g).slice(0,3).map(x=>{x/=255;return x<=.04045?x/12.92:((x+.055)/1.055)**2.4});return .2126*v[0]+.7152*v[1]+.0722*v[2]},
        ratio=e=>{const s=getComputedStyle(e),a=lum(s.color),b=lum(s.backgroundColor);return (Math.max(a,b)+.05)/(Math.min(a,b)+.05)},go=document.querySelector('.record .go');
        return [go.offsetHeight,parseFloat(getComputedStyle(go).fontSize),Math.min(...Array.from(document.querySelectorAll('.record .switch')).map(b=>b.offsetHeight)),ratio(go),
        Math.min(...Array.from(document.querySelectorAll('.record .switch')).map(ratio))]""")
    ok("Record: large buttons, strong contrast: " + ", ".join(f"{v:.1f}" for v in sizes), sizes[0] >= 100 and sizes[1] >= 28 and sizes[2] >= 70 and min(sizes[3:]) >= 7)
    go()
    ok("Record: nothing starts with every switch off", calls() == [] and "Turn on motion, location or voice first" in text("notice"))
    flip("motion")
    ok("Record: motion needs no permission and asks for none", states().startswith("motion ON true,location OFF") and calls() == [])
    go()
    f.wait("document.querySelector('.record .clock')")
    now = text()
    ok("Record: while it runs, the time, what is recorded and the samples lost show; only the sources that are on", calls() == ["start true,false,false"] and
       "1:15" in now and "Acceleration: 15,100 samples" in now and "7 samples lost" in now and "Voice:" not in now and "Location:" not in now and
       f.js("return document.querySelector('.record .go').textContent") == "Stop" and f.js("return Array.from(document.querySelectorAll('.record .switch')).every(b=>b.disabled)"))
    f.click("Guide", TABS)
    f.wait("document.getElementById('recordingNow')")
    line = f.js("return (document.getElementById('recordingNow')||{}).textContent")
    f.js("document.getElementById('recordingNow').click()")
    f.wait("document.querySelector('.record .go.stop')")
    ok("Record: other pages say that a recording runs, and lead back", line == "Recording 1:15")
    go()
    f.wait("document.querySelector('.record .go').textContent==='Start recording'")
    ok("Record: Stop stops it, and what was recorded and lost stays to read", calls() == ["stop"] and "Recorded 1:15." in text() and "7 samples lost" in text() and
       f.js("return !document.getElementById('recordingNow')"))

    # permissions
    flip("voice")
    asked, before = calls(), states()
    f.js("garageAllowed('voice',false)")
    ok("Record: the microphone is asked for when its own switch goes on, and only it", asked == ["ask voice"] and "voice OFF" in before)
    ok("Record: a refusal turns that switch off, says so, and leaves the others", states() == off.replace("motion OFF false", "motion ON true") and
       "The microphone was not allowed" in text() and "Settings" in text())
    go()
    f.wait("document.querySelector('.record .clock')")
    ok("Record: after a refusal the other sources record", calls() == ["start true,false,false"])
    go()
    f.wait("document.querySelector('.record .go').textContent==='Start recording'")
    calls()
    flip("location")
    asked = calls()
    f.js("__perm.location=true;garageAllowed('location',true)")
    flip("notice")
    asked += calls()
    f.js("garageAllowed('notice',false)")
    ok("Record: location and notifications are asked for the same way", asked == ["ask location", "ask notice"] and states() ==
       "motion ON true,location ON true,voice OFF false,notice OFF false")
    f.js("__perm.voice=true")
    flip("voice")
    go()
    f.wait("document.querySelector('.record .clock')")
    ok("Record: all three on: voice markers, missing sound and a wait for the first fix are said", calls() == ["start true,true,true"] and
       all(w in text() for w in ("Voice: 2 markers", "sound missing for 0.5 s", "Location: no fix yet")))
    go()
    f.wait("document.querySelector('.record .go').textContent==='Start recording'")
    f.go(base)
    put({"voice": True, "location": False, "notice": False})
    f.click("Events", TABS)
    f.click("Record", TABS)
    f.wait("document.querySelector('.record .go')")
    ok("Record: the switches are remembered over a restart; one whose permission is gone is off and is not asked for", states() ==
       "motion ON true,location OFF false,voice ON true,notice OFF false" and calls() == [])

    # onto a run
    choose("Test kart")
    f.click("Events", TABS)
    f.click("Add event")
    f.form({"date": "2028-07-01", "club": "Recording club"})
    f.click("Log run")
    f.form({"raw_s": "41.5"})

    def shown_markers(name, run):
        want = recording_check.facts(made["answers"][name][2])["markers"]
        cell = f.js("return Array.from(document.querySelectorAll('#content tbody tr')).filter(r=>r.cells[0].textContent===" + json.dumps(str(run)) + ").map(r=>r.cells[5].innerText).join()")
        said = f"{len(want)} voice marker{'' if len(want) == 1 else 's'}" + (": " + ", ".join(fixed(t, 2) for t in want) + " s" if want else "")
        return said in cell, cell

    def attach(name, run):
        f.click("Record", TABS)
        f.wait("document.querySelector('.recording')")
        f.js("const b=document.querySelector('.recording[data-name=" + json.dumps(name) + "] .toolbar button');b.click()")
        f.wait(DLG + ".open")
        f.js("const e=document.querySelector('#dialog [name=event]');e.value=Array.from(e.options).find(o=>o.textContent.includes('Recording club')).value;e.dispatchEvent(new Event('change'));"
             "const r=document.querySelector('#dialog [name=run]');r.value=Array.from(r.options).find(o=>o.textContent.startsWith(" + json.dumps(run) + ")).value;"
             "document.querySelector('#formButtons button[type=submit]').click()")
        for _ in range(3):   # reading and storing a long log takes its time on a busy computer
            try:
                f.wait("!" + DLG + ".open")
                break
            except AssertionError:
                pass
        f.wait(CONTENT + ".innerText.includes('Recording club')")
    f.click("Record", TABS)
    f.wait("document.querySelector('.recording')")
    ok("recordings on no run are listed, the newest first, the cut-off one said to be so", "Not on a run" in text() and "Cut off: the app or the phone stopped" in text() and
       f.js("return Array.from(document.querySelectorAll('.recording')).map(b=>b.dataset.name)[0]") == "long" and f.js("return document.querySelectorAll('.recording').length") == 5)
    attach("synthetic", "A new run")
    good, cell = shown_markers("synthetic", 2)
    ok("a recording on a new run: the number and the times of its voice markers are the log's own", good, cell)
    length, top = float(recording_check.report(made["dir"] / "synthetic.rec.tsv")["elapsed_s"]), recording_check.facts(made["answers"]["synthetic"][2])["top_speed_ms"]
    ok("its summary: length and top speed, and no invented ones", fixed(length, 2) + " s" in cell and fixed(top / MPH, 1) + " mph" in cell and "— ft" in cell and
       "lat — G" in cell, cell)
    attach("long", "Run 1 ")
    good, cell = shown_markers("long", 1)
    ok("a recording over the limit, on an existing run: markers and times are the whole log's", good and "3600.00 s" in cell, cell)
    ok("its run keeps its time, and the thinning is said", "41.500 s" in text() and "thinned copy" in text("notice") and "keeps every sample" in text("notice"))
    f.js("window.__out=[];window.scheduleFiles={saveFile:(n,t)=>{__out.push([n,t])}}")
    exports = {}
    for run, name in ((1, "long"), (2, "synthetic")):
        f.js("Array.from(document.querySelectorAll('#content tbody tr')).find(r=>r.cells[0].textContent==='" + str(run) +
             "').querySelectorAll('button').forEach(b=>{if(b.textContent==='Export run')b.click()})")
        f.wait("__out.length===1")
        exports[name] = f.js("return __out.pop()[1]")
    f.js("delete window.scheduleFiles")
    fine = []
    for name, out in exports.items():
        head, cols, rows = recording_check.rows(out)
        fine.append(recording_check.facts(out)["markers"] == recording_check.facts(made["answers"][name][2])["markers"] and sum(c.startswith("voice_onset") for c in cols) == 1 and
                    all(len(r) == len(cols) for r in rows) and f"# audio: {name}.wav" in head and rows == recording_check.rows(made["answers"][name][1])[2])
    ok("Export run carries voice_onset once, at the log's own times, and the log's rows as they were put on the run", fine == [True, True], str(fine))
    both = f.js("return GarageLogger.exportRun('# dlog 1.0.0\\ntime [s],voice_onset []\\n1,\\n2,1\\n# end\\n',[],0,[1.5])")
    ok("a log that has the channel gets no second voice_onset from the run", both.split("\n")[-5:] == ["time [s],voice_onset []", "1,", "2,1", "# end", ""], both)
    f.click("Record", TABS)
    f.wait("document.querySelector('.recording')")
    entry = lambda n: f.js("return document.querySelector('.recording[data-name=" + json.dumps(n) + "]').innerText")
    ok("the list says which run a recording is on", "On run 2 of 2028-07-01 · Recording club · Test kart" in entry("synthetic") and "On run 1 of" in entry("long") and "Not on a run" in entry("gap"))

    # share, rename, delete
    press = lambda n, b: f.js("Array.from(document.querySelectorAll('.recording[data-name=" + json.dumps(n) + "] button')).find(b=>b.textContent===" + json.dumps(b) + ").click()")
    calls()
    press("gap", "Share")
    press("gap", "Rename")
    f.wait(DLG + ".open")
    f.js("document.querySelector('#dialog [name=name]').value='kill';document.querySelector('#formButtons button[type=submit]').click()")
    f.wait("document.getElementById('formError').textContent")
    taken = text("formError")
    f.js("document.querySelector('#dialog [name=name]').value='Wet run 4';document.querySelector('#formButtons button[type=submit]').click()")
    f.wait("!" + DLG + ".open")
    ok("share and rename: a taken name is refused with its reason, a space becomes a dash", calls() == ["share gap", "rename gap kill", "rename gap Wet-run-4"] and
       "already a recording kill" in taken and "Wet-run-4" in text())
    press("synthetic", "Delete")
    f.js("await new Promise(r=>setTimeout(r,200))")
    early = calls()
    ok("delete asks first", early == [] and f.js("return " + DLG + ".open") and "cannot be undone" in text("dialog") and "Run 2 keeps the copy" in text("dialog"), str(early))
    if f.js("return " + DLG + ".open"):
        f.click("Cancel", "document.getElementById('formButtons')")
        kept = calls() == [] and "synthetic" in text()
        press("synthetic", "Delete")
        f.wait(DLG + ".open")
        f.js("document.querySelector('#formButtons button[type=submit]').click()")
        f.wait("!" + DLG + ".open")
        ok("Cancel keeps the recording, Delete deletes that one; its run keeps the log", kept and calls() == ["remove synthetic"] and
           f.js("return !document.querySelector('.recording[data-name=synthetic]')"))
    f.click("Events", TABS)
    ok("the deleted recording's run still has its markers", shown_markers("synthetic", 2)[0])

    # the readable tables
    f.click("Databases", TABS)
    f.js("window.__asked=[];window.__tables=null;window.GarageAndroid={viewer:w=>__asked.push(w),tables:j=>{window.__tables=JSON.parse(j);return ''}}")
    f.click("Open this garage as tables")
    f.wait("__asked.length===1")
    tables = {t["name"]: t for t in json.loads(f.js("return JSON.stringify(__tables)"))}
    rows = lambda n: [dict(zip(tables[n]["columns"], r)) for r in tables.get(n, {"columns": [], "rows": []})["rows"]]
    kart = [r for r in rows("Vehicles") if r["Name"] == "Test kart"]
    ok("tables: the first table is one of the garage's, with names and US units", sorted(tables, key=str.lower)[0] == "Events" and kart and kart[0]["Weight (lb)"] == 400 and
       any(r["Vehicle"] == "Test kart" and r["Club"] == "Recording club" and r["Runs"] == 2 and r["Best official (s)"] == 41.5 for r in rows("Events")))
    marks = [(r["Run"], r["Time in the recording (s)"]) for r in rows("Voice markers")]
    ok("tables: one row a voice marker", sorted(marks) == sorted([(1, t) for t in recording_check.MARKS] + [(2, t) for t in recording_check.facts(made["answers"]["synthetic"][2])["markers"]]))
    ok("tables: a setup's values in US units, by corner", any(r["Vehicle"] == "Test truck" and r["Camber LF (deg)"] == -2.25 and r["Camber RF (deg)"] is None for r in rows("Setups")))
    lost = f.js("""const v=(await GarageStore.open()).view,body={name:'Odd',made_up_field:'kept 17'};
        const t=GarageTables.build({all:k=>k==='vehicle'?[{key:'x',body}]:[],get:()=>null}).find(t=>t.name==='Vehicles');return t.columns.slice(-1)+' '+t.rows[0].slice(-1)""")
    ok("tables: a field without a column is not left out", lost == "Other made_up_field: kept 17", str(lost))
    f.click("Garage settings")
    f.wait("document.querySelector('#dialog [name=garage]')")
    first = f.js("return document.querySelector('#dialog [name=garage]').value")
    f.click("Create another garage")
    f.wait("(document.querySelector('#dialog [name=garage]')||{value:" + json.dumps(first) + "}).value!==" + json.dumps(first))
    f.click("Close", "document.getElementById('formButtons')")
    f.click("Add vehicle")
    f.form({"name": "Second garage car", "weight_lb": "500"})
    f.click("Databases", TABS)
    f.click("Open this garage as tables")
    f.wait("__asked.length===2")
    tables = {t["name"]: t for t in json.loads(f.js("return JSON.stringify(__tables)"))}
    ok("tables: a second garage made in the app shows its own records", [r["Name"] for r in rows("Vehicles")] == ["Second garage car"])

    # the CSV's weight
    csv = f.js("return GarageModel.template(scheduleVariant.templateRows)")
    got = f.js("""const t=__T,make=(w,u)=>{try{const r=GarageModel.vehicleImport(t.replace('vehicle,vehicle,name,,','vehicle,vehicle,name,CSV car,').replace('vehicle,vehicle,weight,,lb','vehicle,vehicle,weight,'+w+','+u));
        return r.ops.find(o=>o.type==='vehicle').body.weight_kg}catch(e){return e.message}};return [make('400','lb'),make('12.5','kg'),make('400',''),make('','lb')??null,make('-3','lb'),make('4','stone')]""".replace("__T", json.dumps(csv)))
    ok("CSV: the template has a weight, in lb or kg; a bad one is refused with its row", "vehicle,vehicle,weight,,lb," in csv and abs(got[0] - 181.436948) < 1e-9 and got[1] == 12.5 and
       got[2] == got[0] and got[3] is None and got[4] == "Invalid number on row 7." and got[5] == "Weight is in lb or kg on row 7.", str(got))


MUTANTS = [
    ("the whole garage read every 10 s", "app.js", "if (offline && store && !store.pending) {", "if (false) {", "the garage is not read again"),
    ("a permission asked at the start", "record.js", "    const s = state(), rows = new Map()", "    phone().allow(\"voice\");\n    const s = state(), rows = new Map()", "Record: every switch is off at first"),
    ("both permissions with one switch", "record.js", 'if (name === "motion" || phone().allow(name))', 'if (name === "voice") phone().allow("location");\n    if (name === "motion" || phone().allow(name))', "Record: the microphone is asked for"),
    ("a refusal kept on", "record.js", "    set(name, yes);\n", "    set(name, true);\n", "Record: a refusal turns"),
    ("a refusal turns all off", "record.js", "if (!yes) say(REFUSED[name] + SETTINGS);", 'if (!yes) set("motion", false);\n    if (!yes) say(REFUSED[name] + SETTINGS);', "Record: a refusal turns"),
    ("voice on by default", "record.js", 'ui.pref("record." + name) === "1"', 'ui.pref("record." + name) !== "0"', "Record: every switch is off at first"),
    ("location recorded unasked", "record.js", 'phone().start(on("motion"), on("location"), on("voice"))', 'phone().start(on("motion"), true, on("voice"))', "Record: while it runs"),
    ("losses not shown", "record.js", 'count(r.lost || 0, "sample") + " lost"', 'count(0, "sample") + " lost"', "Record: while it runs"),
    ("one marker too few", "record.js", "markers: rec.sound >= 0 || got.markers.length ? got.markers : null,", "markers: got.markers.slice(1),", "a recording on a new run"),
    ("marker times rounded", "app.js", "m.slice(0, most).map((t) => fx(t, 2))", "m.slice(0, most).map((t) => fx(Math.round(t), 2))", "a recording over the limit"),
    ("voice_onset twice", "logger.js", ' && !d.cols.some((c) => c.name === "voice_onset")', "", "a log that has the channel"),
    ("the last piece of a log lost", "record.js", "    phone().close();\n", "    phone().close();\n    if (pieces.length > 1) pieces.pop();\n", "stopped: Timed out __out"),
    ("delete without asking", "record.js", "  function remove(rec, at) {\n", "  function remove(rec, at) {\n    phone().remove(rec.name);\n", "delete asks first"),
    ("a field left out of the tables", "tables.js", "const more = other.some((v) => v !== null);", "const more = false;", "tables: a field without"),
    ("the first garage's tables for every garage", "garage.js", "GarageTables.build(ui.store().view)", "window.__first = window.__first || GarageTables.build(ui.store().view)", "tables: a second garage"),
    ("the CSV weight in kg", "model.js", 'val = u === "kg" ? Number(val) : units.lbmToKg(Number(val));', "val = Number(val);", "CSV: the template"),
]
