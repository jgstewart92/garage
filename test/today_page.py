"""The Today tab in garage_check.py's browser, with a stand-in for the phone (TodayBridge.java, "GarageToday").

The stand-in answers with what the app's own Java (AlarmFile, built by alarm_check.py) made of a made-up alarm file, at a fixed time
on this computer's clock and zone, as TodayBridge.read() puts it together; and writes down every call. Checked: the tab opens
first; today's alarms in time order with the next one first and marked, past ones greyed with their word; the next day's alarm when
none is left; the today file's age, greyed with the word "old" past an hour; what Android allows, said in words; the lines the page
writes for add, change, turn off and remove; an import; and that the tab asks nothing of a network."""
from datetime import datetime, timedelta
import json
import os
from pathlib import Path
import re
import tempfile

import alarm_check
import browser

TABS = "document.getElementById('tabs')"
PALETTE = browser.PALETTE   # the palette's values, not the page's own copy


def rgb(role):
    h = PALETTE[role]
    return "rgb(%d, %d, %d)" % (int(h[1:3], 16), int(h[3:5], 16), int(h[5:7], 16))
DLG = "document.getElementById('dialog')"
ALARMS = """# made-up alarms for the check
07:30  daily     Morning pills
09:59  daily     Just before now
12:00  weekdays  Lunch
15:00  mon,wed,fri  Walk
21:45  daily     Pack the bag
06:00  sat,sun   Long walk
# 13:00  daily  Turned off
10:00  daily     Exactly now
25:00  daily     Not a time
"""
NOW = datetime(2026, 12, 4, 10, 0)   # a Friday, on this computer's clock
PHONE = r"""
window.__tcalls=[];window.__tdata=__DATA;window.__tafter=null;window.__tallow=false;window.__tfile='';window.__net=[];
window.GarageToday={
 read(){return JSON.stringify(window.__tdata);},
 put(n,t){__tcalls.push(['put',n,t]);return '';},
 edit(n,o,l){__tcalls.push(['edit',n,o,l]);if(window.__tafter)window.__tdata=window.__tafter;return '';},
 allow(){__tcalls.push(['allow']);return window.__tallow;},
 settings(w){__tcalls.push(['settings',w]);},
};
if(!window.__netWrapped){window.__netWrapped=1;const f=window.fetch;window.fetch=function(){__net.push(String(new Error().stack));return f.apply(this,arguments);};
 const o=XMLHttpRequest.prototype.open;XMLHttpRequest.prototype.open=function(){__net.push(String(new Error().stack));return o.apply(this,arguments);};}
HTMLInputElement.prototype.click=function(){if(this.type!=='file')return HTMLElement.prototype.click.call(this);
 const d=new DataTransfer();d.items.add(new File([window.__tfile],'picked.txt',{type:'text/plain'}));this.files=d.files;this.dispatchEvent(new Event('change'));};
"""
made = {}


def zone():
    z = os.environ.get("TZ") or os.path.realpath("/etc/localtime").split("zoneinfo/")[-1]
    return z


def ms(t):
    return int(t.timestamp() * 1000)   # a naive time is on this computer's clock


def answer(text, now, today=None, off=None, exact=True):
    """What TodayBridge.read() gives: AlarmFile's own JSON, made by the Java, and the rest as the bridge adds it."""
    if "classes" not in made:
        t = Path(made.setdefault("tmp", tempfile.TemporaryDirectory(prefix="garage-today-")).name)
        made["dir"], made["classes"] = t, alarm_check.build(t / "build")
    f = made["dir"] / "alarms.txt"
    f.write_text(text)
    got = alarm_check.json_for(made["classes"], f, ms(now), zone())
    return {"now": ms(now), **got, "snoozed": [], "present": bool(text), "alarmError": None,
            "today": None if today is None else {"text": today}, "off": off, "exact": exact}


def run(f, base):
    results = []

    def ok(name, value, detail=""):
        results.append((name, bool(value), detail))
    try:
        checks(f, base, ok)
    except (AssertionError, RuntimeError, TypeError, KeyError) as e:
        ok("stopped: " + str(e).split("\n")[0][:200], False)
    return results


def checks(f, base, ok):
    f.js("localStorage.setItem('garage.scale','all')")
    f.go(base)
    tabs = f.js("return Array.from(document.querySelectorAll('#tabs button')).sort((a,b)=>a.getBoundingClientRect().top-b.getBoundingClientRect().top||"
                "a.getBoundingClientRect().left-b.getBoundingClientRect().left).map(b=>b.textContent)")
    ok("Today is the first tab, and the app opens on it", tabs[:1] == ["Today"] and f.js("return document.querySelector('#tabs [aria-current]').textContent") == "Today",
       str(tabs[:3]))

    def put(data, **more):
        f.js(PHONE.replace("__DATA", json.dumps(data), 1) + "".join(f"window.{k}={json.dumps(v)};" for k, v in more.items()))
        f.click("Events", TABS)
        f.click("Today", TABS)
        f.wait("document.querySelector('.today h2')")

    def text():
        return f.js("return document.querySelector('.today').innerText")

    def rows():
        return f.js("return Array.from(document.querySelectorAll('.today .part')[0].querySelectorAll('.alarm')).map(r=>[r.querySelector('.when').textContent,"
                    "r.querySelector('.what').textContent,r.className,(r.querySelector('.tag')||{}).textContent||'',getComputedStyle(r).color])")

    def calls():
        return f.js("return __tcalls")

    stamp = lambda t: "updated " + t.strftime("%Y-%m-%d %H:%M")
    day = "Made-up day plan\n  12:00 Lunch\n"
    put(answer(ALARMS, NOW, day + stamp(NOW - timedelta(minutes=14)) + "\n"))
    r = rows()
    ok("today's alarms: the next one first, then the later ones in time order, then the past ones",
       [x[1] for x in r] == ["Lunch", "Walk", "Pack the bag", "Morning pills", "Just before now", "Exactly now"], str([x[1] for x in r]))
    ok("the next alarm is marked next and in bold; the others are not", r[0][3] == "next" and "next" in r[0][2] and
       f.js("return getComputedStyle(document.querySelector('.today .alarm.next')).fontWeight") in ("700", "bold") and
       all(x[3] != "next" for x in r[1:]))
    grey, plain = rgb("secondary"), f.js("return getComputedStyle(document.querySelector('.today .alarm.next')).color")
    ok("past alarms are greyed and say past", all(x[3] == "past" and "past" in x[2] and x[4] == grey for x in r[3:]) and plain != grey and
       all(x[4] != grey for x in r[:3]), str([x[3:] for x in r]))
    ok("an alarm that does not ring today, and one turned off, are not in today's list",
       not any(x[1] in ("Long walk", "Turned off") for x in r))
    ok("a line that is not an alarm is shown with its line number and its reason", "Line 10, \"25:00 daily Not a time\": the time must be HH:MM" in text(), text()[:400])
    ok("the today file is shown, with its age: updated 14 min ago, not greyed", "updated 14 min ago" in text() and "Made-up day plan" in text() and
       not f.js("return document.querySelector('.todayfile').classList.contains('old')") and " old" not in text().split("Today file")[1])
    look = lambda sel: f.js("const e=document.querySelector(" + json.dumps(sel) + "),b=getComputedStyle(e,'::before');return [getComputedStyle(e).color,getComputedStyle(e).fontFamily,b.content,b.color]")
    when, fresh = look(".today .alarm.next .when"), look(".today .age")
    ok("GUI 4: the next alarm's time is a reading: green, in monospace; the fresh age has a green lamp and its number green",
       when[0] == rgb("reading") and "Mono" in when[1] and "\u25cf" in fresh[2] and fresh[3] == rgb("reading") and
       f.js("return getComputedStyle(document.querySelector('.today .age .mono')).color") == rgb("reading"), str([when, fresh]))
    ok("GUI 4: the tab says the time it was drawn", re.search(r"drawn \d\d:\d\d", text()) is not None, text()[:120])
    late = NOW.replace(hour=22)
    put(answer(ALARMS, late, day + stamp(late - timedelta(minutes=60)) + "\n"))
    ok("none left today: says so, and names the next one, tomorrow", "No more alarms today. Next: Sat, Dec 5 at 06:00, Long walk." in text(), text()[:300])
    ok("an hour old exactly is not old yet", "updated 1 h 0 min ago" in text() and not f.js("return document.querySelector('.todayfile').classList.contains('old')"))
    put(answer(ALARMS, late, day + stamp(late - timedelta(minutes=61)) + "\n"))
    old = f.js("const p=document.querySelector('.todayfile'),a=document.querySelector('.today .age');return [p.classList.contains('old'),getComputedStyle(p).color,a.innerText]")
    ok("older than an hour: greyed, with the word old", old[0] and old[1] == grey and old[2].startswith("updated 1 h 1 min ago") and old[2].rstrip().endswith("old"), str(old))
    stale = look(".today .age")
    ok("GUI 4: an old today file's age is amber behind a triangle, with its limit", stale[0] == rgb("warning") and "\u25b2" in stale[2] and
       stale[3] == rgb("warning") and "over its 60 min limit" in old[2], str([stale, old[2]]))
    put(answer(ALARMS, late, day))
    ok("a today file without its updated line: its age is not known, greyed", "its time is not known" in text() and
       f.js("return document.querySelector('.todayfile').classList.contains('old')"))
    unknown = look(".today .age")
    ok("GUI 4: an unknown age has the hollow lamp, in grey, and no limit", unknown[0] == grey and "\u25cb" in unknown[2] and "limit" not in text(), str(unknown))

    # what Android allows
    put(answer(ALARMS, NOW, None, off="permission", exact=False))
    ok("notifications not allowed: alarms are off, and why, with a way to allow them", "Alarms are off until notifications are allowed for Garage." in text() and
       "No today file yet" in text())
    ok("exact alarms not allowed: they may come late, and why", "Alarms may come up to 10 minutes late" in text())
    f.click("Allow exact alarms")
    f.click("Allow notifications")
    f.js("garageAlarmsAllowed(false)")
    ok("Allow asks Android; a refusal is said, and the tab then says they were not allowed",
       calls() == [["settings", "exact"], ["allow"]] and "were not allowed" in f.js("return document.getElementById('notice').textContent") and
       "notifications were not allowed for Garage" in text())
    put(answer(ALARMS, NOW, None, off=None, exact=True))
    ok("notifications and exact alarms allowed: no warning", "Alarms are off" not in text() and "late" not in text())

    # the first alarm: the form's line, and Android asked once
    f.js("localStorage.removeItem('garage.today.asked')")
    put(answer("", NOW, None, off="permission"), __tafter=answer("07:45  mon,wed,fri  Stretch\n", NOW, None, off="permission"))
    ok("no alarm file yet: says so", "No alarms yet." in text())
    f.click("Add alarm")
    f.wait(DLG + ".open")
    f.js("const q=(n)=>document.querySelector('#dialog [name='+n+']');q('time').value='07:45';q('repeat').value='days';q('repeat').dispatchEvent(new Event('change'));"
         "for(const d of ['mon','wed','fri'])q('day_'+d).checked=true;q('text').value='Stretch';document.getElementById('form').requestSubmit()")
    f.wait("!" + DLG + ".open")
    ok("Add alarm writes HH:MM  REPEAT  TEXT, and Android is asked for notifications at the first alarm",
       calls() == [["edit", 0, "", "07:45  mon,wed,fri  Stretch"], ["allow"]], str(calls()))
    f.js("__tcalls.length=0")
    f.click("Add alarm")
    f.wait(DLG + ".open")
    f.js("const q=(n)=>document.querySelector('#dialog [name='+n+']');q('time').value='09:00';q('repeat').value='once';q('repeat').dispatchEvent(new Event('change'));"
         "q('date').value='2026-12-24';q('text').value='Call the shop';document.getElementById('form').requestSubmit()")
    f.wait("!" + DLG + ".open")
    ok("a second alarm: once on a date, and not asked again", calls() == [["edit", 0, "", "09:00  once 2026-12-24  Call the shop"]], str(calls()))

    # change, turn off, remove: each names its line as the page showed it
    put(answer(ALARMS, NOW, None))
    f.click("All alarms")
    f.wait(DLG + ".open")
    listed = f.js("return Array.from(document.querySelectorAll('#dialog .alarm .what')).map(x=>x.textContent)")
    ok("All alarms lists every alarm, the one turned off too, and the bad line", listed == ["Morning pills", "Just before now", "Lunch", "Walk", "Pack the bag",
       "Long walk", "Turned off", "Exactly now", "25:00  daily     Not a time"], str(listed))
    f.js("Array.from(document.querySelectorAll('#dialog .alarm')).find(r=>r.innerText.includes('Walk')&&!r.innerText.includes('Long')).querySelectorAll('button')[1].click()")
    f.js("Array.from(document.querySelectorAll('#dialog .alarm')).find(r=>r.innerText.includes('Lunch')).querySelectorAll('button')[0].click()")
    f.wait(DLG + ".open && document.getElementById('dialogTitle').textContent==='Change alarm'")
    f.js("const q=(n)=>document.querySelector('#dialog [name='+n+']');q('time').value='12:30';document.getElementById('form').requestSubmit()")
    f.wait("!" + DLG + ".open")
    f.click("All alarms")
    f.wait(DLG + ".open")
    f.js("Array.from(document.querySelectorAll('#dialog .alarm')).find(r=>r.innerText.includes('Morning')).querySelectorAll('button')[2].click()")
    f.wait("document.getElementById('dialogTitle').textContent==='Remove alarm?'")
    f.click("Remove", "document.getElementById('formButtons')")
    f.wait("!" + DLG + ".open")
    ok("turn off, change and remove each send the line as shown and the line that replaces it",
       calls() == [["edit", 5, "15:00  mon,wed,fri  Walk", "# 15:00  mon,wed,fri  Walk"], ["edit", 4, "12:00  weekdays  Lunch", "12:30  weekdays  Lunch"],
                   ["edit", 2, "07:30  daily     Morning pills", ""]], str(calls()))
    f.js("__tcalls.length=0;window.__tfile='08:00  daily  From elsewhere\\n'")
    f.click("Import alarm file")
    f.js("await new Promise(r=>setTimeout(r,300))")
    f.js("window.__tfile='Made-up day\\nupdated 2026-12-04 09:50\\n'")
    f.click("Import today file")
    f.js("await new Promise(r=>setTimeout(r,300))")
    ok("Import alarm file and Import today file keep the picked text under their own names",
       calls() == [["put", "alarms.txt", "08:00  daily  From elsewhere\n"], ["put", "today.txt", "Made-up day\nupdated 2026-12-04 09:50\n"]], str(calls()))
    ok("the Today tab asks nothing of a network (it works with no other computer on)",
       not [s for s in f.js("return __net") if "today.js" in s], str(f.js("return __net"))[:200])


MUTANTS = [
    ("the next time not a reading", "garage-app.css", ".today .alarm.next .when {\n  color: var(--reading);", ".today .alarm.next .when {\n  color: inherit;",
     "GUI 4: the next alarm's time"),
    ("an old age without its triangle", "garage-app.css", '.today .age.old::before {\n  content: "\\25B2\\00A0";\n}\n', "", "GUI 4: an old today file"),
    ("an unknown age shown as old", "today.js", '"age" + (at === null ? " unknown" : old ? " old" : " fresh")', '"age" + (old ? " old" : " fresh")',
     "GUI 4: an unknown age"),
    ("the time drawn left out", "today.js", '    date.append(ui.el("span", clock(d.now), "mono"));\n', "", "GUI 4: the tab says the time"),
    ("past ones first", "today.js", "return today.filter((a) => a.todayAt > d.now).concat(today.filter((a) => a.todayAt <= d.now));", "return today;",
     "today's alarms: the next one first"),
    ("the next one not marked", "today.js", '    else if (first) r.append(ui.el("span", "next", "tag"));\n', "", "the next alarm is marked"),
    ("past ones not greyed", "today.js", '"alarm" + (past ? " past" : first ? " next" : "")', '"alarm" + (first ? " next" : "")', "past alarms are greyed"),
    ("old after two hours", "today.js", "now - at > OLD_MS", "now - at > 2 * OLD_MS", "older than an hour"),
    ("old without its word", "today.js", '      if (old) a.append(" ", ui.el("span", "old", "tag"));\n', "", "older than an hour"),
    ("hours shown as minutes", "today.js", 'min < 60 ? min + " min ago"', 'min < 600 ? min + " min ago"', "an hour old exactly"),
    ("an unknown age shown as fresh", "today.js", '["its time is not known (no updated line)", true]', '["its time is not known (no updated line)", false]',
     "a today file without its updated line"),
    ("a refusal not said", "today.js", 'if (any && d.off === "permission") {', "if (false) {", "notifications not allowed"),
    ("asked at every alarm", "today.js", 'if (wasNone && last.off === "permission" && !ui.pref("today.asked")) ask();', 'if (last.off === "permission") ask();',
     "a second alarm"),
    ("days written with spaces", "today.js", 'how === "days" ? days.join(",")', 'how === "days" ? days.join(", ")', "Add alarm writes"),
    ("a fetch of the today file", "today.js", "    const d = JSON.parse(phone().read());\n",
     '    fetch("/today.txt").catch(() => {});\n    const d = JSON.parse(phone().read());\n', "the Today tab asks nothing of a network"),
    ("the bad lines kept quiet", "today.js", "    if (d.bad.length) {", "    if (false) {", "a line that is not an alarm"),
]
