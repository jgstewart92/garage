#!/usr/bin/env python3
"""The alarm file on this computer: the app's own Java (AlarmFile) reads every REPEAT form, refuses each kind of bad line with its
reason, finds the next time across a weekend, a month, summer time and a change of time zone, and edits one line. The times it
should give are worked out here a second way, with Python's own time zones. --mutants: each planted fault in the Java must fail its
check.

json(FILE, NOW) gives today_page.py what the Java tells the Today tab."""
from datetime import datetime, timedelta
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from zoneinfo import ZoneInfo

ROOT = Path(__file__).resolve().parents[1]
JDK = Path(os.environ.get("JAVA_HOME") or "/nonexistent")
NY = "America/New_York"
FORMS = """# a note: Garage reads past it
07:30  daily     Take the morning pills
21:45  weekdays  Pack the bag
06:00  sat,sun   Long walk
09:00  once 2026-12-24  Call the shop
# 12:00  daily  Lunch, turned off
10:15  MON,wed,Fri  Stretch
   08:00\tdaily\tTabs, and spaces before the time
10:15  daily  A second one at the same minute\r
"""
BAD = [   # line, the words its reason must have
    ("24:00  daily  x", "the time must be HH:MM"), ("7:30  daily  x", "the time must be HH:MM"), ("07:60  daily  x", "the time must be HH:MM"),
    ("07:30", "no repeat after the time"), ("07:30  hourly  x", 'the repeat must be once YYYY-MM-DD, daily, weekdays, or days such as mon,wed,fri, not "hourly"'),
    ("07:30  once  x", "once needs a date"), ("07:30  once 2026-02-30  x", "2026-02-30 is not a date"), ("07:30  once 2028-02-29", "the alarm has no text"),
    ("07:30  mon,funday  x", '"funday" is not a day'), ("07:30  mon,mon  x", "mon is named twice"), ("07:30  mon,,wed  x", "the repeat must be"),
    ("07:30  daily", "the alarm has no text"), ("lunch at noon", "the time must be HH:MM"),
]


def java(name):
    return str(JDK / "bin" / name) if (JDK / "bin" / name).exists() else name


def build(out, change=None):
    src = out / "src"
    shutil.rmtree(out, ignore_errors=True)
    src.mkdir(parents=True)
    for p in (ROOT / "android/java/org/jste/garage/AlarmFile.java", ROOT / "test/java/AlarmTest.java"):
        text = p.read_text()
        if change and change[0] == p.name:
            if text.count(change[1]) != 1:
                raise SystemExit(f"mutant does not apply to {p.name}: {change[1]}")
            text = text.replace(change[1], change[2])
        (src / p.name).write_text(text)
    subprocess.run([java("javac"), "--release", "8", "-Xlint:-options", "-nowarn", "-d", str(out / "classes"), *map(str, src.glob("*.java"))], check=True,
                   capture_output=True)
    return out / "classes"


def call(classes, *args):
    p = subprocess.run([java("java"), "-Xmx32m", "-cp", str(classes), "org.jste.garage.AlarmTest", *map(str, args)], capture_output=True, text=True, timeout=60)
    return p.stdout if p.returncode == 0 else "stopped: " + (p.stderr.strip().splitlines() or ["?"])[0]


def ms(y, mo, d, h, mi, zone=NY, fold=0):
    return int(datetime(y, mo, d, h, mi, tzinfo=ZoneInfo(zone), fold=fold).timestamp() * 1000)


def json_for(classes, path, now, zone=NY):
    return json.loads(call(classes, "json", path, now, zone))


def check(classes, tmp):
    rows = []

    def ok(name, value, detail=""):
        rows.append((name, bool(value), detail))

    forms = tmp / "forms.txt"
    forms.write_text(FORMS)
    now = ms(2026, 12, 4, 9, 50)   # a Friday
    nexts = dict(line.split("\t") for line in call(classes, "next", forms, now, NY).split("\n") if line)
    want = {"2": ms(2026, 12, 5, 7, 30), "3": ms(2026, 12, 4, 21, 45), "4": ms(2026, 12, 5, 6, 0), "5": ms(2026, 12, 24, 9, 0), "6": -1,
            "7": ms(2026, 12, 4, 10, 15), "8": ms(2026, 12, 5, 8, 0), "9": ms(2026, 12, 4, 10, 15)}
    got = {k: int(v) for k, v in nexts.items()}
    ok("every REPEAT form is read: daily, weekdays, days, once, an alarm turned off, upper case, tabs, a Windows line end", got == want,
       f"{got} != {want}")
    j = json_for(classes, forms, now)
    shown = {a["line"]: (a["on"], a["repeat"], a["days"], a["date"], a["text"]) for a in j["alarms"]}
    ok("each alarm's parts, as the Today tab gets them", shown == {
        2: (True, "daily", "mon,tue,wed,thu,fri,sat,sun", None, "Take the morning pills"), 3: (True, "weekdays", "mon,tue,wed,thu,fri", None, "Pack the bag"),
        4: (True, "days", "sat,sun", None, "Long walk"), 5: (True, "once", "", "2026-12-24", "Call the shop"),
        6: (False, "daily", "mon,tue,wed,thu,fri,sat,sun", None, "Lunch, turned off"), 7: (True, "days", "mon,wed,fri", None, "Stretch"),
        8: (True, "daily", "mon,tue,wed,thu,fri,sat,sun", None, "Tabs, and spaces before the time"),
        9: (True, "daily", "mon,tue,wed,thu,fri,sat,sun", None, "A second one at the same minute")} and j["bad"] == [], str(shown))
    today = {a["line"]: a["todayAt"] for a in j["alarms"]}
    ok("today's alarms: when each rings today, and none for the ones that do not ring today", today == {
        2: ms(2026, 12, 4, 7, 30), 3: ms(2026, 12, 4, 21, 45), 4: None, 5: None, 6: ms(2026, 12, 4, 12, 0), 7: ms(2026, 12, 4, 10, 15),
        8: ms(2026, 12, 4, 8, 0), 9: ms(2026, 12, 4, 10, 15)}, str(today))
    ok("an alarm turned off never rings", got["6"] == -1 and json_for(classes, forms, now)["alarms"][4]["next"] is None)
    ok("the time to arm is the first alarm after now", call(classes, "first", forms, now, NY) == str(ms(2026, 12, 4, 10, 15)))
    t = ms(2026, 12, 4, 10, 15)
    ok("two alarms at the same minute ring together, and no other", call(classes, "due", forms, t, NY).split() == ["7", "9"])
    after = dict(line.split("\t") for line in call(classes, "next", forms, t, NY).split("\n") if line)
    ok("after it rings, each rings next on its next day, not again now",
       int(after["7"]) == ms(2026, 12, 7, 10, 15) and int(after["9"]) == ms(2026, 12, 5, 10, 15) and call(classes, "first", forms, t, NY) == str(ms(2026, 12, 4, 21, 45)))
    weekend = dict(line.split("\t") for line in call(classes, "next", forms, ms(2026, 12, 4, 21, 46), NY).split("\n") if line)
    ok("weekdays across a weekend: Friday night, then Monday", int(weekend["3"]) == ms(2026, 12, 7, 21, 45))
    ok("mon,wed,fri: Monday, Wednesday and Friday, each in turn",
       [int(dict(line.split("\t") for line in call(classes, "next", forms, s, NY).split("\n") if line)["7"]) for s in
        (ms(2026, 12, 4, 10, 16), ms(2026, 12, 7, 10, 16), ms(2026, 12, 9, 10, 16))] == [ms(2026, 12, 7, 10, 15), ms(2026, 12, 9, 10, 15), ms(2026, 12, 11, 10, 15)])
    ok("once: on its date, then never again", int(dict(line.split("\t") for line in call(classes, "next", forms, ms(2026, 12, 24, 9, 0), NY).split("\n") if line)["5"]) == -1)
    end = dict(line.split("\t") for line in call(classes, "next", forms, ms(2026, 12, 31, 23, 0), NY).split("\n") if line)
    ok("over the end of a month and a year", int(end["2"]) == ms(2027, 1, 1, 7, 30) and int(end["4"]) == ms(2027, 1, 2, 6, 0))
    summer = dict(line.split("\t") for line in call(classes, "next", forms, ms(2027, 7, 1, 0, 0), NY).split("\n") if line)
    ok("in summer time 07:30 is 07:30 on the summer clock", int(summer["2"]) == ms(2027, 7, 1, 7, 30))
    gap = tmp / "gap.txt"
    gap.write_text("02:30  daily  In the hour that summer time skips\n01:30  daily  In the hour that comes twice\n")
    spring = int(dict(line.split("\t") for line in call(classes, "next", gap, ms(2027, 3, 14, 0, 0), NY).split("\n") if line)["1"])
    ok("02:30 on the night summer time begins rings once, at 03:30 on the new clock", spring == ms(2027, 3, 14, 3, 30) and
       int(dict(line.split("\t") for line in call(classes, "next", gap, ms(2027, 3, 14, 3, 30), NY).split("\n") if line)["1"]) == ms(2027, 3, 15, 2, 30))
    rings, at = [], ms(2026, 11, 1, 0, 0)
    for _ in range(4):   # a fault that never moves on stops here
        at = int(dict(line.split("\t") for line in call(classes, "next", gap, at, NY).split("\n") if line)["2"])
        if at >= ms(2026, 11, 2, 0, 0) or at < 0:
            break
        rings.append(at)
    ok("01:30 on the night summer time ends rings once, at one of the two 01:30s", len(rings) == 1 and rings[0] in (ms(2026, 11, 1, 1, 30, fold=0), ms(2026, 11, 1, 1, 30, fold=1)),
       str(rings))
    west = dict(line.split("\t") for line in call(classes, "next", forms, now, "America/Los_Angeles").split("\n") if line)
    ok("another time zone: 07:30 on that zone's clock (still to come there today), so a change of zone must arm again",
       int(west["2"]) == ms(2026, 12, 4, 7, 30, "America/Los_Angeles") and int(west["2"]) != int(got["2"]))

    bad = tmp / "bad.txt"
    bad.write_text("# notes are not bad lines\n#!/not an alarm either\n" + "\n".join(b for b, _ in BAD) + "\n")
    jb = json_for(classes, bad, now)
    said = {b["line"]: b["why"] for b in jb["bad"]}
    missing = [f"{n + 3} {line!r}: {said.get(n + 3)!r}" for n, (line, words) in enumerate(BAD) if words not in (said.get(n + 3) or "")]
    ok(f"each of {len(BAD)} bad lines is refused with its line number and its reason, notes are not", not missing and len(said) == len(BAD) and not jb["alarms"],
       "; ".join(missing[:4]))

    def edit(text, n, old, line):
        f = tmp / "edit.txt"
        f.write_text(text)
        return call(classes, "edit", f, n, old, line)
    first = edit("", 0, "", "07:45  mon,wed,fri  Stretch")
    ok("the first alarm makes the file, with the header that explains it", first.startswith("# Garage alarms") and first.endswith("\n07:45  mon,wed,fri  Stretch\n"))
    two = "# note\n07:30  daily  Pills\n21:45  weekdays  Bag\n"
    ok("change, turn off, turn on and remove one line, the rest as it was",
       edit(two, 2, "07:30  daily  Pills", "08:00  daily  Pills later") == "# note\n08:00  daily  Pills later\n21:45  weekdays  Bag\n" and
       edit(two, 3, "21:45  weekdays  Bag", "#21:45  weekdays  Bag") == "# note\n07:30  daily  Pills\n# 21:45  weekdays  Bag\n" and
       edit("# 21:45  weekdays  Bag\n", 1, "# 21:45  weekdays  Bag", "21:45  weekdays  Bag") == "21:45  weekdays  Bag\n" and
       edit(two, 2, "07:30  daily  Pills", "") == "# note\n21:45  weekdays  Bag\n")
    ok("an edit of a line that changed since it was shown is refused", edit(two, 2, "07:30  daily  Old pills", "") .startswith("refused: the alarm file changed"))
    ok("a bad alarm is not written", edit(two, 0, "", "25:00  daily  x").startswith("refused: the time must be HH:MM") and
       edit(two, 0, "", "07:00  daily  one\n08:00  daily  two").startswith("refused: an alarm is one line"))
    return rows


MUTANTS = [
    ("weekdays with Saturday", "AlarmFile.java", "WEEKDAYS = 0x3e", "WEEKDAYS = 0x7e", "weekdays across a weekend"),
    ("only the last day of a list", "AlarmFile.java", "a.days |= 1 << k;", "a.days = 1 << k;", "every REPEAT form"),
    ("rings again at the same minute", "AlarmFile.java", "if (c.getTimeInMillis() > after) return", "if (c.getTimeInMillis() >= after) return", "after it rings"),
    ("an alarm turned off rings", "AlarmFile.java", "if (!a.on) return -1;", "", "every REPEAT form"),
    ("24:00 taken", "AlarmFile.java", "Integer.parseInt(t[0].substring(0, 2)) > 23", "Integer.parseInt(t[0].substring(0, 2)) > 24", "each of"),
    ("30 February taken", "AlarmFile.java", "a.day > new GregorianCalendar(a.year, a.month - 1, 1).getActualMaximum(Calendar.DAY_OF_MONTH)", "a.day > 31", "each of"),
    ("summer time ignored", "AlarmFile.java", "Calendar c = new GregorianCalendar(zone, Locale.US);\n        if (a.repeat",
     "Calendar c = new GregorianCalendar(new java.util.SimpleTimeZone(zone.getRawOffset(), \"fixed\"), Locale.US);\n        if (a.repeat", "in summer time"),
    ("a changed file edited anyway", "AlarmFile.java", " || !all.get(n - 1).equals(old)", "", "an edit of a line that changed"),
    ("bad lines kept quiet", "AlarmFile.java", "f.bad.add(b);", "", "each of"),
    ("another day's alarm shown as today's", "AlarmFile.java", "today < tomorrow ?", "today < tomorrow + 86400000L ?", "today's alarms"),
]


def main(args):
    bad = 0
    with tempfile.TemporaryDirectory(prefix="garage-alarms-") as t:
        tmp = Path(t)
        rows = check(build(tmp / "build"), tmp)
        for name, good, detail in rows:
            print(("PASS " if good else "FAIL ") + name + (f" ({detail})" if detail and not good else ""), flush=True)
            bad += not good
        print(f"alarm checks: {len(rows) - bad} PASS, {bad} FAIL")
        if "--mutants" in args:
            caught = 0
            for name, file, old, new, want in MUTANTS:
                try:
                    broke = [n for n, good, _ in check(build(tmp / "mutant", (file, old, new)), tmp) if not good]
                except (subprocess.CalledProcessError, ValueError, KeyError) as e:
                    broke = ["stopped: " + str(e)[:100]]
                hit = [b for b in broke if b.startswith(want)]
                caught += bool(hit)
                print(f"caught {name}: {hit[0]}" if hit else f"SURVIVED {name} (broke: {broke})", flush=True)
            print(f"alarm mutants: {caught} of {len(MUTANTS)} caught")
            bad += len(MUTANTS) - caught
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
