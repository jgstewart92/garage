#!/usr/bin/env python3
"""The Garage variant in a fresh headless Firefox: no network controls, the guide, How to measure, the scale, the Record page
with a stand-in for the phone (record_page.py), the readable tables, and the autocross checks. --mutants also proves each check fails on its mutant."""
import argparse
import base64
import json
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "web")]
import autocross_check
import browser
import downlevel
import record_page
import today_page

LICENCES = ROOT / "third_party/licences"
HOSTILE = """# hostile <img src=x onerror=window.__pwned=1>

Part of: test topic. Generated from garage-guide.tree, edit the tree.

<script>window.__pwned=2</script> plain *(fills: camber_deg)* **<b onclick=1>SAFETY</b>**

## <svg onload=window.__pwned=3>

- **<iframe src=https://example.com>**: [javascript:alert(1)](javascript:alert(1)) [camber](03-04-camber.md)
  - deeper [nowhere](https://example.com/x) <img src=x onerror=window.__pwned=4>

## Sources

- none cited on this page yet
"""
TABS = "document.getElementById('tabs')"
DLG = "document.getElementById('dialog')"
CONTENT = "document.getElementById('content')"
GDLG = "document.getElementById('guideDialog')"
# Words a control that needs a network would carry.
NETWORK = ["Access mode", "Garage host", "Pairing key", "Apply mode", "Sync now", "Shared live", "Offline + sync", "Independent",
           "Choose receiver", "Pair receiver", "Record CAN", "Receiver", "LAN", "https://"]


class Failed(AssertionError):
    pass


def run_checks(f, base, server):
    """Each check's name and whether it held, in order. Stops at none, so a mutant shows which ones it broke."""
    results = []

    def ok(name, value, detail=""):
        results.append((name, bool(value)))

    def text(sel="content"):
        return f.js(f"return document.getElementById('{sel}').innerText")

    def scale(name):
        f.click("Change scale")
        f.wait(DLG + ".open")
        f.js(f"document.querySelector('#dialog [data-scale={name}]').click()")
        f.wait("!" + DLG + ".open")

    def cars():
        return f.js("return Array.from(document.getElementById('vehicleSwitch').options).map(o=>o.textContent)")

    f.js("window.__seen=[]")   # nothing
    f.wait(DLG + ".open")
    ok("the first start asks for a scale, with its four choices",
       f.js("return Array.from(document.querySelectorAll('#dialog .scale b')).map(b=>b.textContent)") ==
       ["RC", "Human scale", "Full size", "All"] and "200 lb" in text("dialog"))
    f.js("document.querySelector('#dialog [data-scale=all]').click()")
    f.wait("!" + DLG + ".open")

    # no network controls: the empty garage, every tab with a vehicle, every form that had one
    seen = [f.js("return document.body.innerText")]
    for name, lb in (("Test kart", "400"), ("Test truck", "4500"), ("Test RC", "7"), ("Edge fifty", "50"), ("Edge eight hundred", "800"),
                     ("No weight", "")):
        f.click("Add vehicle")
        f.form({"name": name, "weight_lb": lb})
    f.click("Jobs", TABS)
    f.click("Add job")
    f.form({"name": "Fixture job"})
    for tab in f.js("return Array.from(document.querySelectorAll('#tabs button')).map(b=>b.textContent)"):
        f.click(tab, TABS)
        if tab != "Guide":
            seen.append(tab + ": " + text())
    f.click("Events", TABS)
    f.click("Add event")
    f.form({"date": "2028-05-01", "club": "Link club", "results_url": "https://example.com/r"})
    ok("a results link is text, not a link", "Results: https://example.com/r" in text() and f.js("return document.links.length") == 0)
    f.click("Garage settings")
    f.wait(DLG + ".open")
    seen.append("settings: " + text("dialog"))
    ok("settings keep the backups", "Download garage backup" in seen[-1] and "Restore garage backup" in seen[-1])
    f.click("Close", "document.getElementById('formButtons')")
    found = sorted({w for w in NETWORK for s in seen if re.search(r"\b" + re.escape(w), s, 0 if w == "LAN" else re.I)})
    ok("no network control on any screen" + (": " + ", ".join(found) if found else ""), not found)
    ok("no service worker and no request outside the app's own files",
       f.js("return (await navigator.serviceWorker.getRegistrations()).length===0 && performance.getEntriesByType('resource')"
            ".every(e=>e.name.startsWith(location.origin+'/'))"))
    ok("CAN logs still come in by a file", "Import raw log" in next(s for s in seen if s.startswith("CAN:")))

    # the scale
    scale("rc")
    ok("scale RC: under 50 lb, and the vehicle without a weight", cars() == ["No weight", "Test RC"])
    ok("the hidden vehicles are counted", "Scale: RC · 4 vehicles hidden" in f.js("return document.getElementById('scaleLine').innerText"))
    scale("human")
    ok("scale human: 50 to 800 lb, edges included", cars() == ["Edge eight hundred", "Edge fifty", "No weight", "Test kart"])
    scale("full")
    ok("scale full size: over 800 lb", cars() == ["No weight", "Test truck"])
    ok("weight is stored in kg",
       f.js("const v=(await GarageStore.open()).view.all('vehicle').find(o=>o.body.name==='Test kart');return Math.abs(v.body.weight_kg-400*0.45359237)<1e-9"))
    topics = "Array.from(document.querySelectorAll('.guide summary')).map(s=>s.textContent.replace(/ \\(\\d+\\)$/,''))"
    f.click("Guide", TABS)
    full = f.js("return " + topics)
    scale("rc")
    rc = f.js("return " + topics)
    ok("the scale filters the guide", "RC car racing" not in full and "setup measurement" in full and
       "RC car racing" in rc and "setup measurement" not in rc and "materials by application" in rc and "materials by application" in full)
    f.go(base)
    ok("the scale persists over a restart, and is not asked again",
       "Scale: RC" in f.js("return document.getElementById('scaleLine').innerText") and not f.js("return " + DLG + ".open"))
    ok("after a restart the app opens on Today, not on the tab shown last (Guide)", f.js("return document.querySelector('#tabs [aria-current]').textContent") == "Today")
    f.click("Guide", TABS)
    scale("all")
    every = f.js("return " + topics)
    ok("every topic the scale names is in the guide",
       f.js("return Object.keys(garageScales.TOPIC_SCALES).every(t=>GarageGuide.topics.includes(t))") and len(every) == len(f.js("return GarageGuide.topics")))

    # the guide
    pages = len(list((ROOT / "guide/pages").glob("*.md")))
    ok(f"the guide holds all {pages} pages", f.js("return GarageGuide.pages.length") == pages and pages > 100)
    ok("the guide's list says Draft", "Draft" in text())
    ok("the guide's front page says what it is: not finished, unconfirmed numbers left out, the manual and the rule book first",
       all(w in text() for w in ("not finished", "Numbers without a confirmed source, and estimates of our own, are left out", "service manual and your event's rule book come first")))

    def find(words):
        f.js("const s=document.getElementById('guideSearch');s.value=" + json.dumps(words) + ";s.dispatchEvent(new Event('input'))")
        return f.js("return Array.from(document.querySelectorAll('.guidelist li > button')).map(b=>b.textContent)")
    titles = find("camber")
    ok("search: a title comes first", titles[:1] == ["camber"])
    ok("search: text inside a page", "hoses and fittings" in find("braided stainless"))
    ok("search: a tag (a setup field's name)", "shock clicks" in find("shock.rebound"))
    ok("search: the topic", "LiPo packs" in find("rc car racing"))
    ok("search: no match shows none", find("zzqq") == [] and "0 pages" in text())
    find("corner weights")
    f.click("corner weights", CONTENT)
    f.js("window.__keep=document.querySelector('.guide h1')")
    f.js("window.dispatchEvent(new Event('online'))")
    f.js("await new Promise(r=>setTimeout(r,600))")
    ok("a page says Draft and stays through the garage's own refresh",
       "Draft" in text() and f.js("return __keep.isConnected && __keep.textContent==='corner weights'"))
    ok("Android's Back goes from a page to the list, then is the app's", f.js("return garageBack()===true && !!document.getElementById('guideSearch') && garageBack()===false"))
    find("learning")
    f.js("const p=GarageGuide.byFile.get('01-07-tire-management.md');document.getElementById('guideSearch').value='tire management';"
         "document.getElementById('guideSearch').dispatchEvent(new Event('input'))")
    f.click("tire management", CONTENT)
    f.click("tires and wheels", CONTENT)
    ok("a See: link leads to its topic", f.js("return document.querySelector('.guide details[open] summary')?.textContent||''").startswith("tires and wheels ("))
    ok("every See: link in the guide has a place to go",
       f.js("return GarageGuide.pages.flatMap(p=>p.blocks).filter(b=>b.kind==='h'&&b.text.startsWith('See: ')).every(b=>GarageGuide.topics.includes(b.text.slice(5))||GarageGuide.pages.some(p=>p.title===b.text.slice(5)))"))
    f.js("const box=document.createElement('div');box.id='hostile';document.body.append(box);const went=[];window.__went=went;"
         "GarageGuide.render(GarageGuide.parse('99-01-x.md'," + json.dumps(HOSTILE) + "),box,{open:p=>went.push(p.file),topic:()=>{},fieldName:x=>x});"
         "Array.from(box.querySelectorAll('button')).find(b=>b.textContent==='camber').click()")
    ok("a page's HTML is text: nothing in it becomes an element or runs",
       f.js("await new Promise(r=>setTimeout(r,300));const b=document.getElementById('hostile');return !window.__pwned && !b.querySelector('img,script,svg,iframe,a,[onclick]') && b.innerText.includes('<script>window.__pwned=2</script>') && b.innerText.includes('<svg onload')"))
    ok("a link between pages opens the page", f.js("return __went.join()") == "03-04-camber.md")
    f.js("document.getElementById('hostile').remove()")

    # the row of tabs: at a phone's width it wraps (Schedule's garage.css, 680 px and under); wider, one row that scrolls sideways
    f.call("WebDriver:SetWindowRect", {"width": 500, "height": 850})
    f.click("Calendar", TABS)
    vw, row = f.js("return [innerWidth,Array.from(document.querySelectorAll('#tabs button')).map(b=>{const r=b.getBoundingClientRect();return [b.textContent,Math.round(r.top),r.left,r.right]})]")
    first = [name for name, *_ in sorted(row, key=lambda b: b[1:3])][:6]   # reading order: the first row left to right, then the next
    ok("at a phone's width every tab is on the screen; Today, then Events, Record, Tires, Guide and Databases come first, row by row",
       all(left >= -0.5 and right <= vw + 0.5 for _, _, left, right in row) and first == ["Today", "Events", "Record", "Tires", "Guide", "Databases"], str(first))
    f.call("WebDriver:SetWindowRect", {"width": 760, "height": 850})   # a phone on its side
    f.js("await new Promise(r=>setTimeout(r,800))")
    ok("turned on its side, the chosen tab comes into sight with no new choice", f.js("const r=document.getElementById('tabs').getBoundingClientRect(),"
       "b=document.querySelector('#tabs [aria-current]').getBoundingClientRect();return b.left>=r.left-1&&b.right<=r.right+1"))
    f.click("Calendar", TABS)
    ok("on its side the chosen tab is in sight", f.js("const r=document.getElementById('tabs').getBoundingClientRect(),"
       "b=document.querySelector('#tabs [aria-current]').getBoundingClientRect();return b.left>=r.left-1&&b.right<=r.right+1"))
    f.call("WebDriver:SetWindowRect", {"width": 1280, "height": 850})

    # How to measure
    def choose(name):
        f.js("const s=document.getElementById('vehicleSwitch');s.value=Array.from(s.options).find(o=>o.textContent===" + json.dumps(name) +
             ").value;s.dispatchEvent(new Event('change'))")
    choose("Test truck")
    f.click("Events", TABS)
    f.click("Add event")
    f.form({"date": "2028-06-01", "club": "Measure club"})
    f.click("New setup")
    f.wait(DLG + ".open")
    ok("How to measure is beside every setup field",
       f.js("return GarageModel.setupFields.every(([id])=>document.querySelectorAll('#dialog .measure[data-field=\"'+id+'\"]').length===1)"))
    wrong = f.js("""const out=[];for(const [id,label] of GarageModel.setupFields){
        const b=document.querySelector('#dialog .measure[data-field="'+id+'"]');if(!b){out.push(id+' has no link');continue;}b.click();
        const d=document.getElementById('guideDialog'),title=d.querySelector('.guide h1')?.textContent,p=GarageGuide.pages.find(p=>p.title===title);
        if(!d.open||!p||!p.fills.some(x=>x.fields.includes(id))||!d.innerText.includes('Draft')||!d.querySelector('h2').textContent.endsWith(label))out.push(id+' -> '+title);
        d.close();}return out;""")
    ok("each link opens a page that names its field" + (": " + "; ".join(wrong) if wrong else ""), not wrong)
    f.js("const i=document.querySelector('[name=camber_deg_LF]');i.value='-2.25';document.querySelector('#dialog .measure[data-field=camber_deg]').click()")
    best = lambda i: f.js("return GarageGuide.filling(" + json.dumps(i) + ")[0].page.title")
    ok("the first page for a field is the one about it",
       [best(i) for i in ("cold_pa", "hot_pa", "caster_deg", "ride_height_m", "shock.bump", "bar_front", "ballast_kg")] ==
       ["tire pressures hot and cold"] * 2 + ["caster", "ride height", "shock clicks", "bars", "corner weights"])
    ok("camber's link opens the camber page", f.js("return " + GDLG + ".querySelector('.guide h1').textContent") == "camber")
    f.js("garageBack()")
    ok("closing the guide leaves the form as typed", f.js("return !" + GDLG + ".open && " + DLG + ".open && document.querySelector('[name=camber_deg_LF]').value==='-2.25'"))
    f.form({"label": "Measured"})
    ok("the setup saves", "-2.25 deg" in text())
    f.click("Tires", TABS)
    f.click("Add tire set")
    f.form({"make": "Corner fixture"})
    f.click("Tread depth")
    f.form({"date": "2028-01-06", "depth_LF": "8", "depth_RF": "8", "depth_LR": "7.5"})
    f.click("Events", TABS)
    browser.corner_order(f, lambda value, name: ok(name, value), text)
    tread = ("const t=GarageTables.build((await GarageStore.open()).view).find(t=>t.name==='Tires'),c=t.columns.findIndex(c=>c.startsWith('Tread'));"
             "return [t.columns[c],t.rows.find(r=>r[1]==='Corner fixture')[c].split('; ')[0].split(': ')[1]]")
    f.js("GarageModel.setCornerOrder('side')")
    side = f.js(tread)
    f.js("GarageModel.setCornerOrder('axle')")
    ok("corner order: the tables' tread readings follow it, by side then by axle",
       side == ["Tread readings LF LR RF RR (32nds in)", "8 7.5 8 —"] and f.js(tread) == ["Tread readings LF RF LR RR (32nds in)", "8 8 7.5 —"])
    scale("rc")
    choose("Test RC")
    f.click("Events", TABS)
    f.click("Add event")
    f.form({"date": "2028-06-02"})
    f.click("New setup")
    f.wait(DLG + ".open")
    f.js("document.querySelector('#dialog .measure[data-field=camber_deg]').click()")
    ok("at RC scale, How to measure prefers the RC page", f.js("return " + GDLG + ".querySelector('.guide h1').textContent") == "chassis setup")
    f.js("garageBack();garageBack()")
    scale("all")

    # GUI 4: every colour drawn on every tab is a palette role (browser.COLOURS, against viewer/palette.h)
    script = browser.COLOURS.replace("__OK", json.dumps(sorted({browser.rgb(v) for v in browser.PALETTE.values()})))
    stray, seen = [], 0
    for name in f.js("return Array.from(document.querySelectorAll('#tabs button')).map(b=>b.textContent)"):
        f.click(name, TABS)
        k, b = f.js(script)
        seen += k
        stray += [name + ": " + x for x in b]
    ok("GUI 4: every colour drawn on every tab is a palette role", seen and not stray, f"{seen} elements; " + " | ".join(sorted(set(stray))[:8]))

    # the licences: all of them, offline, each text as it is in its file
    f.click("Garage settings")
    f.wait(DLG + ".open")
    f.click("Licences", DLG)
    f.wait(DLG + ".querySelector('.licence')")
    want = [(n, u, (LICENCES / file).read_text()) for file, n, u in
            (line.split("\t") for line in (LICENCES / "list.tsv").read_text().split("\n") if line and not line.startswith("#"))]
    got = f.js("return Array.from(document.querySelectorAll('#dialog .licence')).map(d=>[d.querySelector('summary').firstChild.data,d.querySelector('small').textContent,d.querySelector('pre').textContent,d.open])")
    ok("Licences: each one with its whole text, folded", len(got) == len(want) >= 13 and [tuple(g[:3]) for g in got] == want and not any(g[3] for g in got))
    f.js("document.querySelector('#dialog .licence summary').click()")
    ok("a licence opens and has no link", f.js("const d=document.querySelector('#dialog .licence');return d.open&&d.querySelector('pre').getBoundingClientRect().height>200&&document.links.length===0"))
    f.js("garageBack()")
    ok("Back closes the licences", f.js("return !" + DLG + ".open"))

    # the databases section, with a stand-in for the Android side
    f.click("Databases", TABS)
    f.js("window.__asked=[];window.GarageAndroid={viewer:w=>__asked.push(w),tables:()=>''}")
    f.click("Open this garage as tables")
    f.click("Choose a database file")
    f.wait("__asked.length===2")
    ok("Databases asks for the viewer: this garage, or a file", f.js("return __asked.join()") == "garage,pick")
    return results


MUTANTS = [
    ("a colour of its own", "garage-app.css", "  border: 2px solid var(--link);\n  border-top-width: 6px;\n  border-bottom: 0;",
     "  border: 2px solid #85b7eb;\n  border-top-width: 6px;\n  border-bottom: 0;", "GUI 4: every colour drawn"),
    ("offline off", "garage.js", "offline: true", "offline: false", "no network control on any screen"),
    ("host controls back", "app.js", "if (!offline) hostControls(f, current)", "hostControls(f, current)", "no network control on any screen"),
    ("results as a link", "app.js", "if (offline && b.results_url)", "if (false)", "a results link is text, not a link"),
    ("RC edge at 60", "garage.js", "RC_UNDER_LB = 50", "RC_UNDER_LB = 60", "scale RC"),
    ("human edge not included", "garage.js", "lb <= FULL_OVER_LB", "lb < FULL_OVER_LB", "scale human"),
    ("no weight hidden", "garage.js", "pounds(car) === null || ", "pounds(car) !== null && ", "scale RC"),
    ("scale not kept", "garage.js", 'localStorage.setItem("garage." + name, v)', 'window["p" + name] = v', None),
    ("guide not filtered", "garage.js", "return !only || ", "return true || ", "the scale filters the guide"),
    ("search titles only", "guide.js", "p.hay.includes(w)", "fold(p.title).includes(w)", "search: text inside a page"),
    ("search loses tags", "guide.js", "...page.tags, page.text", 'page.text.replace(/shock\\.\\w+/g, "")', "search: a tag"),
    ("page as HTML", "guide.js", "box.append(text.slice(at))", "box.insertAdjacentHTML('beforeend', text.slice(at))", "a page's HTML is text"),
    ("heading as HTML", "guide.js", 'h.append(go ? "See: " : b.text)', 'h.innerHTML = go ? "See: " : b.text', "a page's HTML is text"),
    ("links go nowhere", "guide.js", "() => open(to)", "() => {}", "a link between pages"),
    ("wrong field's page", "guide.js", "f.fields.includes(field)", 'f.fields.includes("caster_deg")', "each link opens a page that names its field"),
    ("link missing on text fields", "garage.js", "if (!Guide.filling(path).length) return;", 'if (path.startsWith("bar")) return;', "How to measure is beside"),
    ("chosen tab out of sight", "garage.js", "if (on) row.scrollLeft =", "if (on) row.unused =", "on its side the chosen tab"),
    ("any page first", "guide.js", "(own.heading ? 2 : 0)", "0", "the first page for a field"),
    ("draft not said", "garage.js", 'ui.el("b", "Draft, not finished")', 'ui.el("b", "")', "the guide's list says Draft"),
    ("left-out numbers not said", "garage.js", "Numbers without a confirmed source, and estimates of our own, are left out. ", "", "the guide's front page"),
    ("tread form by axle always", "app.js", "for (const i of M.shownCorners()) x[M.corners[i]]", "for (const i of [0, 1, 2, 3]) x[M.corners[i]]",
     "corner order by side: the tread form"),
    ("tread table by axle always", "tables.js", "order.map((i) => round(", "[0, 1, 2, 3].map((i) => round(", "corner order: the tables"),
    ("a licence without its text", "garage.js", 'ui.el("pre", one.text)', 'ui.el("pre", one.text.slice(0, 200))', "Licences: each one"),
    ("Today not first", "garage-app.css", "nav button:nth-child(13) {\n  order: -6;", "nav button:nth-child(13) {\n  order: 6;", "at a phone's width"),
    ("opens on the tab shown last", "garage.js", '      tools.sectionFor("Today"); // the app opens on Today, whichever tab was shown last\n', "",
     "after a restart the app opens on Today"),
    ("in sight only after a new choice", "garage.js", '      window.addEventListener("resize", inSight);\n', "", "turned on its side"),
]
# What an old engine lacks, taken away before enginecheck.js runs: (what it is, the script that takes it away, what the page must name)
BREAKS = [
    ("an engine without Element.replaceChildren", "delete Element.prototype.replaceChildren;", "Element.replaceChildren"),
    ("an engine without WebAssembly", "delete window.WebAssembly;", "WebAssembly"),
    ("an engine without async functions", "const F=window.Function;window.Function=function(s){if(/async/.test(String(s)))throw new SyntaxError('no async');"
     "return F.apply(this,arguments);};", "async functions"),
]
ENGINE_MUTANTS = [
    ("replaceChildren not looked for", "enginecheck.js",
     '  if (!window.Element || typeof Element.prototype.replaceChildren !== "function") missing.push("Element.replaceChildren");\n', "",
     "an engine without Element.replaceChildren"),
    ("no version named", "enginecheck.js", '"This device\'s web engine is too old for Garage (it needs version " + NEED + " or newer)."',
     '"This device\'s web engine is too old for Garage."', "an engine without WebAssembly"),
]


def engine(web):
    """enginecheck.js: on this Firefox the app opens; with one of the things Garage needs taken away first, the page says the engine
    is too old, names the version it needs and what it lacks, and the garage does not show."""
    rows = []
    with tempfile.TemporaryDirectory(prefix="garage-engine-") as tmp:
        (Path(tmp) / "profile").mkdir()
        f = browser.Firefox(Path(tmp) / "profile")
        try:
            for name, js, lacks in [("this engine opens the app", "", None)] + BREAKS:
                w = Path(tmp) / "web"
                shutil.rmtree(w, ignore_errors=True)
                shutil.copytree(web, w)
                if js:
                    (w / "break.js").write_text(js + "\n")
                    h = (w / "index.html").read_text()
                    (w / "index.html").write_text(h.replace('<script src="./enginecheck.js">', '<script src="./break.js"></script>\n    <script src="./enginecheck.js">', 1))
                browser.WEB = w
                with browser.server(True) as s:
                    f.call("WebDriver:Navigate", {"url": f"http://127.0.0.1:{s.server_port}/"})
                    for _ in range(40):
                        said = f.js("const t=document.getElementById('tooOld');return [t?t.innerText:'',!!document.getElementById('tabs')&&document.getElementById('tabs').children.length]")
                        if said[0] or said[1]:
                            break
                        time.sleep(0.1)
                if not js:
                    rows.append((name, not said[0] and said[1] > 5))
                else:
                    rows.append((name + ": it says so, names version 86 and what it lacks", "too old for Garage (it needs version 86 or newer)" in said[0] and
                                 lacks in said[0] and not said[1]))
        finally:
            f.stop()
    return rows


def build(out, change=None):
    """The app's pages in OUT; change: (file, old, new) applied to the sources first."""
    tree = ROOT
    if change:
        name, old, new = change
        tree = out.parent / "src"
        shutil.rmtree(tree, ignore_errors=True)
        shutil.copytree(ROOT / "web", tree / "web", ignore=shutil.ignore_patterns("__pycache__"))
        shutil.copytree(ROOT / "guide/pages", tree / "guide/pages")
        shutil.copytree(LICENCES, tree / "third_party/licences")
        shutil.copy(ROOT / "VERSION", tree)
        s = (tree / "web" / name).read_text()
        if s.count(old) != 1:
            raise SystemExit(f"mutant does not apply to {name}: {old}")
        (tree / "web" / name).write_text(s.replace(old, new))
    subprocess.run([sys.executable, "-B", str(tree / "web/build-web.py"), str(out)], check=True, stdout=subprocess.DEVNULL)


def session(web, work):
    """work(f, base, server) on a fresh profile and an empty synthetic garage, serving WEB."""
    browser.WEB = web
    with tempfile.TemporaryDirectory(prefix="garage-browser-") as tmp, browser.server(True) as s:
        f = browser.Firefox(Path(tmp))
        try:
            base = "http://127.0.0.1:" + str(s.server_port)
            f.go(base)
            return work(f, base, s)
        finally:
            f.stop()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mutants", action="store_true")
    ap.add_argument("--only-record", action="store_true", help="stop after the Record page's checks")
    ap.add_argument("--screenshot", help="a folder for pictures at a phone's width")
    a = ap.parse_args()
    bad = 0
    with tempfile.TemporaryDirectory(prefix="garage-web-") as t:
        web = Path(t) / "web"
        build(web)
        results = session(web, run_checks)
        for name, good in results:
            print(("PASS " if good else "FAIL ") + name, flush=True)
            bad += not good
        print(f"garage web checks: {len(results) - bad} PASS, {bad} FAIL")
        recorded, missed = session(web, lambda f, base, s: record_page.run(f, base)), 0
        for name, good, detail in recorded:
            print(("PASS " if good else "FAIL ") + name + (f" ({detail})" if detail and not good else ""), flush=True)
            missed += not good
        print(f"garage record page checks: {len(recorded) - missed} PASS, {missed} FAIL")
        bad += missed
        today, missed = session(web, lambda f, base, s: today_page.run(f, base)), 0
        for name, good, detail in today:
            print(("PASS " if good else "FAIL ") + name + (f" ({detail})" if detail and not good else ""), flush=True)
            missed += not good
        print(f"garage today page checks: {len(today) - missed} PASS, {missed} FAIL")
        bad += missed
        engines, missed = engine(web), 0
        for name, good in engines:
            print(("PASS " if good else "FAIL ") + name, flush=True)
            missed += not good
        print(f"garage engine checks: {len(engines) - missed} PASS, {missed} FAIL")
        bad += missed
        if "--only-record" in sys.argv:
            return 1 if bad else 0

        # the autocross pages: events, runs, setups, tires, what comes due
        n = [0]

        def okay(value, name):
            if not value:
                raise Failed(name)
            n[0] += 1
            print("PASS autocross: " + name, flush=True)

        def autocross(f, base, s):
            f.js("localStorage.setItem('garage.scale','all')")
            f.go(base)
            f.click("Add vehicle")
            f.form({"name": "Test road car", "miles": "1000", "date": "2027-01-01"})
            browser.autocross(f, okay, lambda: f.js("return document.getElementById('content').innerText"))
        session(web, autocross)
        with tempfile.TemporaryDirectory(prefix="garage-model-") as p:
            f = browser.Firefox(Path(p))
            try:
                f.call("WebDriver:Navigate", {"url": "about:blank"})
                rows = autocross_check.run(f, (web / "model.js").read_text())
            finally:
                f.stop()
        for name, good in rows:
            okay(good, "model: " + name)
        print(f"garage autocross checks: {n[0]} PASS")

        if a.mutants:
            caught = 0
            for name, file, old, new, want in record_page.MUTANTS:
                mutant = Path(t) / "mutant"
                shutil.rmtree(mutant, ignore_errors=True)
                build(mutant, (file, old, new))
                broke = [n for n, good, _ in session(mutant, lambda f, base, s: record_page.run(f, base)) if not good]
                hit = [b for b in broke if b.startswith(want)]
                caught += bool(hit)
                print((f"caught {name}: {hit[0]}" if hit else f"SURVIVED {name} (broke: {broke})"), flush=True)
            for name, file, old, new, want in MUTANTS:
                mutant = Path(t) / "mutant"
                shutil.rmtree(mutant, ignore_errors=True)
                build(mutant, (file, old, new))
                try:
                    broke = [n for n, good in session(mutant, run_checks) if not good]
                except (AssertionError, RuntimeError) as e:
                    broke = ["stopped: " + str(e).split("\n")[0][:110]]
                hit = [b for b in broke if want is None or b.startswith(want)]
                caught += bool(hit)
                print((f"caught {name}: {hit[0]}" if hit else f"SURVIVED {name} (broke: {broke})"), flush=True)
            for name, file, old, new, want in today_page.MUTANTS:
                mutant = Path(t) / "mutant"
                shutil.rmtree(mutant, ignore_errors=True)
                build(mutant, (file, old, new))
                broke = [n for n, good, _ in session(mutant, lambda f, base, s: today_page.run(f, base)) if not good]
                hit = [b for b in broke if b.startswith(want)]
                caught += bool(hit)
                print((f"caught {name}: {hit[0]}" if hit else f"SURVIVED {name} (broke: {broke})"), flush=True)
            for name, file, old, new, want in ENGINE_MUTANTS:
                mutant = Path(t) / "mutant"
                shutil.rmtree(mutant, ignore_errors=True)
                build(mutant, (file, old, new))
                broke = [n for n, good in engine(mutant) if not good]
                hit = [b for b in broke if b.startswith(want)]
                caught += bool(hit)
                print((f"caught {name}: {hit[0]}" if hit else f"SURVIVED {name} (broke: {broke})"), flush=True)
            every = len(MUTANTS) + len(record_page.MUTANTS) + len(today_page.MUTANTS) + len(ENGINE_MUTANTS)
            print(f"garage web mutants: {caught} of {every} caught")
            bad += every - caught
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
