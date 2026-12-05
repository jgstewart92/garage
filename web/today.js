"use strict";
// The Today tab: today's alarms in time order with the next one first, and the today file with its age. The phone's side is
// TodayBridge.java (GarageToday): the files in the app's own folder synced/ (whatever brings them there) and the alarms, armed with
// Android's AlarmManager. Nothing here uses a network, so all of it works with no other computer on.
window.GarageTodayPage = (() => {
  const OLD_MS = 3600 * 1000; // the today file is made again every 10 minutes; older than an hour is old
  const NAMES = { mon: "Mon", tue: "Tue", wed: "Wed", thu: "Thu", fri: "Fri", sat: "Sat", sun: "Sun" };
  const WEEK = ["mon", "tue", "wed", "thu", "fri", "sat", "sun"];
  const SETTINGS = " To allow them later: Android's Settings, Apps, Garage, Notifications.";
  const phone = () => window.GarageToday;
  let ui = null, box = null, last = null;

  const two = (v) => String(v).padStart(2, "0");
  const day = (ms) => new Date(ms).toLocaleDateString("en-US", { weekday: "short", month: "short", day: "numeric" });
  const clock = (ms) => two(new Date(ms).getHours()) + ":" + two(new Date(ms).getMinutes());
  function dateWords(iso) {
    const [y, m, d] = iso.split("-").map(Number);
    return new Date(y, m - 1, d).toLocaleDateString("en-US", { weekday: "short", month: "short", day: "numeric", year: "numeric" });
  }
  function repeatWords(a) {
    if (a.repeat === "daily") return "every day";
    if (a.repeat === "weekdays") return "weekdays";
    if (a.repeat === "once") return "once, " + dateWords(a.date);
    return a.days.split(",").map((d) => NAMES[d]).join(", ");
  }

  // The today file's own time, its last "updated YYYY-MM-DD HH:MM" line, on this phone's clock: ms, or null when it has none.
  function updated(text) {
    const lines = String(text).split("\n").reverse();
    for (const line of lines) {
      const m = /^updated (\d{4})-(\d\d)-(\d\d) (\d\d):(\d\d)\s*$/.exec(line);
      if (m) return new Date(Number(m[1]), Number(m[2]) - 1, Number(m[3]), Number(m[4]), Number(m[5])).getTime();
    }
    return null;
  }
  // [words, old]: its age in words, and whether it is older than an hour (or its age is not known)
  function age(at, now) {
    if (at === null) return ["its time is not known (no updated line)", true];
    const min = Math.floor((now - at) / 60000);
    if (min < -1) return ["its time, " + clock(at) + ", is later than this phone's clock", true];
    const words = min < 1 ? "just now" : min < 60 ? min + " min ago" : min < 2880 ? Math.floor(min / 60) + " h " + (min % 60) + " min ago" :
      Math.floor(min / 1440) + " days ago";
    return ["updated " + words, now - at > OLD_MS];
  }

  // ---- the alarms of today: those still to come in time order, the next one first, then those already past
  function todays(d) {
    const today = d.alarms.filter((a) => a.on && a.todayAt !== null).sort((a, b) => a.todayAt - b.todayAt || a.line - b.line);
    return today.filter((a) => a.todayAt > d.now).concat(today.filter((a) => a.todayAt <= d.now));
  }
  function row(a, d, first) {
    const past = a.todayAt <= d.now, r = ui.el("div", null, "alarm" + (past ? " past" : first ? " next" : ""));
    r.append(ui.el("span", a.at, "when"), ui.el("span", a.text, "what"), ui.el("small", repeatWords(a)));
    if (past) r.append(ui.el("span", "past", "tag"));
    else if (first) r.append(ui.el("span", "next", "tag"));
    return r;
  }
  function warnings(d) {
    const out = [], any = d.alarms.some((a) => a.on);
    const line = (text, label, go) => {
      const p = ui.el("p", null, "warn");
      p.append(text + " ");
      if (label) p.append(ui.act(label, go, "linebutton"));
      out.push(p);
    };
    if (any && d.off === "permission") {
      line(ui.pref("today.asked") ? "Alarms are off: notifications were not allowed for Garage, so an alarm cannot show." :
        "Alarms are off until notifications are allowed for Garage.", "Allow notifications", ask);
    }
    if (any && d.off === "settings") line("Alarms are off: notifications are turned off for Garage in Android's settings.", "Open the setting", () => phone().settings("notifications"));
    if (any && d.off === "channel") line("Alarms are off: Garage's Alarms notifications are turned off in Android's settings.", "Open the setting", () => phone().settings("notifications"));
    if (any && !d.exact) {
      line("Alarms may come up to 10 minutes late: Android lets Garage ring at the exact minute only with Alarms & reminders allowed.",
        "Allow exact alarms", () => phone().settings("exact"));
    }
    if (d.alarmError) line(d.alarmError);
    return out;
  }
  function alarmsPart(d) {
    const part = ui.el("section", null, "part");
    part.append(ui.el("h2", "Alarms today"), ...warnings(d));
    for (const s of d.snoozed) part.append(ui.el("p", "Snoozed: " + s.when + " " + s.text + ", rings again at " + clock(s.at) + ".", "snoozed"));
    const list = todays(d);
    list.forEach((a, i) => part.append(row(a, d, i === 0)));
    if (!list.some((a) => a.todayAt > d.now)) {
      const next = d.alarms.filter((a) => a.next !== null).sort((a, b) => a.next - b.next)[0];
      if (!d.alarms.length) part.append(ui.el("p", "No alarms yet. Add one, or import an alarm file.", "empty"));
      else part.append(ui.el("p", (list.length ? "No more alarms today. " : "No alarms today. ") +
        (next ? "Next: " + day(next.next) + " at " + next.at + ", " + next.text + "." : "No alarm is set to ring again."), "nextday"));
    }
    if (d.bad.length) {
      part.append(ui.el("p", (d.bad.length === 1 ? "1 line" : d.bad.length + " lines") + " of the alarm file could not be read, so " +
        (d.bad.length === 1 ? "it does" : "they do") + " not ring:", "warn"));
      const ul = ui.el("ul", null, "badlines");
      d.bad.forEach((b) => ul.append(ui.el("li", "Line " + b.line + ", \"" + b.raw.trim() + "\": " + b.why + ".")));
      part.append(ul);
    }
    part.append(ui.toolbar(ui.act("Add alarm", () => form(null), "primary"), ui.act("All alarms", all), ui.act("Import alarm file", () => take("alarms.txt"))));
    return part;
  }
  function filePart(d) {
    const part = ui.el("section", null, "part");
    part.append(ui.el("h2", "Today file"));
    if (d.today && d.today.error) part.append(ui.el("p", d.today.error, "warn"));
    else if (!d.today) part.append(ui.el("p", "No today file yet. The computer that makes it writes it every 10 minutes; Import today file takes a copy.", "empty"));
    else {
      const at = updated(d.today.text), [words, old] = age(at, d.now);
      const a = ui.el("p", null, "age" + (at === null ? " unknown" : old ? " old" : " fresh"));
      a.append(ui.el("span", words, "mono"));
      if (old && at !== null) a.append(ui.el("small", ", over its " + OLD_MS / 60000 + " min limit"));
      if (old) a.append(" ", ui.el("span", "old", "tag"));
      part.append(a, ui.el("pre", d.today.text, "todayfile" + (old ? " old" : "")));
    }
    part.append(ui.toolbar(ui.act("Import today file", () => take("today.txt"))));
    return part;
  }

  function show() {
    if (!box || !box.isConnected) return;
    if (!phone()) {
      box.replaceChildren(ui.el("h1", "Today"), ui.note("Alarms and the today file are kept by the Android app, on the phone."));
      return;
    }
    const d = JSON.parse(phone().read());
    last = d;
    const date = ui.el("p", new Date(d.now).toLocaleDateString("en-US", { weekday: "long", month: "long", day: "numeric", year: "numeric" }) + ", drawn ", "date");
    date.append(ui.el("span", clock(d.now), "mono"));
    box.replaceChildren(ui.el("h1", "Today"), date, alarmsPart(d), filePart(d));
    if (window.garageDialogRedraw) window.garageDialogRedraw();
  }

  // ---- asking for notifications: when the first alarm is made, and when the person presses Allow
  function ask() {
    ui.pref("today.asked", "1");
    if (phone().allow()) show();
  }
  window.garageAlarmsAllowed = (yes) => {
    show();
    if (!yes) ui.notice("Notifications were not allowed, so alarms cannot show." + SETTINGS);
  };
  function saved(wrong, wasNone) {
    if (wrong) throw Error(wrong);
    show();
    if (wasNone && last.off === "permission" && !ui.pref("today.asked")) ask();
  }

  // ---- one alarm: the form makes its line; TodayBridge reads it with the one parser (AlarmFile.java) before it is kept
  function form(a) {
    const wasNone = !last.alarms.some((x) => x.on);
    const f = ui.openDialog(a ? "Change alarm" : "Add alarm", "Save", async () => {
      const time = v.time.value, text = v.text.value.trim(), how = v.repeat.value;
      const days = WEEK.filter((d) => checks[d].checked);
      if (!time) throw Error("Choose a time.");
      if (!text) throw Error("Write what the alarm should say.");
      if (how === "once" && !v.date.value) throw Error("Choose the date.");
      if (how === "days" && !days.length) throw Error("Choose at least one day.");
      const repeat = how === "once" ? "once " + v.date.value : how === "days" ? days.join(",") : how;
      const line = (a && !a.on ? "# " : "") + time + "  " + repeat + "  " + text;
      saved(a ? phone().edit(a.line, a.raw, line) : phone().edit(0, "", line), !a && wasNone);
    });
    const g = ui.formGrid(f), v = {};
    v.time = ui.field(g, "Time", "time", a ? a.at : "", "time", { required: true });
    v.repeat = ui.field(g, "Repeat", "repeat", a ? a.repeat : "daily", "select",
      { items: [["daily", "Every day"], ["weekdays", "Weekdays, Monday to Friday"], ["days", "Some days of the week"], ["once", "Once, on a date"]] });
    v.date = ui.field(g, "Date", "date", a && a.date ? a.date : "", "date");
    const pick = ui.el("fieldset", null, "days"), checks = {};
    pick.append(ui.el("legend", "Days"));
    for (const d of WEEK) {
      const l = ui.el("label"), c = ui.el("input");
      c.type = "checkbox";
      c.name = "day_" + d;
      c.checked = !!(a && a.repeat === "days" && a.days.split(",").includes(d));
      checks[d] = c;
      l.append(c, " " + NAMES[d]);
      pick.append(l);
    }
    g.append(pick);
    v.text = ui.field(g, "Text", "text", a ? a.text : "", "text", { wide: true, required: true, help: "What the notification says." });
    const shown = () => {
      v.date.parentElement.hidden = v.repeat.value !== "once";
      pick.hidden = v.repeat.value !== "days";
    };
    v.repeat.onchange = shown;
    shown();
  }

  // ---- every alarm in the file, on or off, with its line; and the lines that could not be read
  function all() {
    const f = ui.openDialog("All alarms");
    const draw = () => {
      f.replaceChildren(ui.note("The alarm file: one alarm a line, HH:MM, then once YYYY-MM-DD, daily, weekdays or days such as mon,wed,fri, then the text."));
      if (!last.alarms.length && !last.bad.length) f.append(ui.el("p", "No alarms yet.", "empty"));
      for (const a of last.alarms) {
        const r = ui.el("div", null, "alarm" + (a.on ? "" : " past"));
        r.append(ui.el("span", a.at, "when"), ui.el("span", a.text, "what"), ui.el("small", repeatWords(a) + (a.on ? "" : " · off")));
        const go = (line) => () => {
          const wrong = phone().edit(a.line, a.raw, line);
          if (wrong) throw Error(wrong);
          show();
        };
        r.append(ui.toolbar(
          ui.act("Change", () => form(a), "linebutton"),
          ui.act(a.on ? "Turn off" : "Turn on", go(a.on ? "# " + a.raw.trim() : a.raw.trim().replace(/^#+\s*/, "")), "linebutton"),
          ui.act("Remove", () => remove(a.line, a.raw, a.at + "  " + a.text), "linebutton"),
        ));
        f.append(r);
      }
      for (const b of last.bad) {
        const r = ui.el("div", null, "alarm");
        r.append(ui.el("span", "Line " + b.line, "when"), ui.el("span", b.raw.trim(), "what"), ui.el("small", b.why));
        r.append(ui.toolbar(ui.act("Remove", () => remove(b.line, b.raw, b.raw.trim()), "linebutton")));
        f.append(r);
      }
    };
    window.garageDialogRedraw = () => {
      if (document.getElementById("dialog").open && document.getElementById("dialogTitle").textContent === "All alarms") draw();
    };
    draw();
  }

  function remove(n, raw, what) {
    const f = ui.openDialog("Remove alarm?", "Remove", async () => {
      const wrong = phone().edit(n, raw, "");
      if (wrong) throw Error(wrong);
      show();
    });
    f.append(ui.el("p", what, "mono"), ui.el("p", "This takes the line out of the alarm file on this phone."));
  }

  // ---- a file from the phone's own picker, kept in synced/ under the name it is for
  function take(name) {
    const input = ui.el("input");
    input.type = "file";
    input.accept = ".txt,text/plain";
    input.onchange = async () => {
      const file = input.files[0];
      if (!file) return;
      const wrong = phone().put(name, await file.text());
      if (wrong) ui.notice(wrong);
      else {
        show();
        if (name === "alarms.txt" && last.alarms.some((a) => a.on) && last.off === "permission" && !ui.pref("today.asked")) ask();
      }
    };
    input.click();
  }

  return {
    draw(section) {
      box = ui.el("div", null, "today");
      section.append(box);
      show();
    },
    start(tools) {
      ui = tools;
      setInterval(() => {
        if (!document.hidden) show();
      }, 60000);
      document.addEventListener("visibilitychange", () => {
        if (!document.hidden) show();
      });
    },
    updated,
    age,
  };
})();
