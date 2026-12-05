package org.jste.garage;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Calendar;
import java.util.GregorianCalendar;
import java.util.List;
import java.util.Locale;
import java.util.TimeZone;

/** The alarm file, synced/alarms.txt: one alarm a line, "HH:MM  REPEAT  TEXT", REPEAT one of once YYYY-MM-DD, daily, weekdays, or
 *  days such as mon,wed,fri. A line that starts with # is a note, and # before an alarm turns it off. Times are the phone's own
 *  clock and time zone. Plain Java: test/alarm_check.py runs it on this computer. */
final class AlarmFile {
    static final String[] DAYS = { "sun", "mon", "tue", "wed", "thu", "fri", "sat" };   // bit k is DAYS[k], Calendar.DAY_OF_WEEK - 1
    static final int EVERY = 0x7f, WEEKDAYS = 0x3e;
    static final int LIMIT = 64 * 1024;   // characters; a longer file is refused (a chosen limit: about 1500 alarms)
    static final String HEAD = "# Garage alarms, one a line: HH:MM  REPEAT  TEXT\n"
        + "# REPEAT is once YYYY-MM-DD, daily, weekdays, or days such as mon,wed,fri. A # before an alarm turns it off.\n";

    static final class Alarm {
        int line, hour, minute, days, year, month, day;   // days: bits by DAYS; year, month, day: a once alarm's date
        boolean on;
        String raw, repeat, text;   // repeat: once, daily, weekdays or days
        /** the same for the same line, on or off: names its notification and its snooze */
        int id() { return (repeat + " " + hour + ":" + minute + " " + days + " " + year + "-" + month + "-" + day + " " + text).hashCode(); }
        String at() { return two(hour) + ":" + two(minute); }
    }
    static final class Bad {
        int line;
        String raw, why;
    }

    final List<Alarm> alarms = new ArrayList<>();
    final List<Bad> bad = new ArrayList<>();

    static String two(int v) { return v < 10 ? "0" + v : String.valueOf(v); }

    static List<String> lines(String text) {
        List<String> out = new ArrayList<>(Arrays.asList(text.split("\n", -1)));
        if (out.get(out.size() - 1).isEmpty()) out.remove(out.size() - 1);
        for (int i = 0; i < out.size(); i++) {   // a file written on Windows
            String s = out.get(i);
            if (s.endsWith("\r")) out.set(i, s.substring(0, s.length() - 1));
        }
        return out;
    }

    static AlarmFile parse(String text) {
        AlarmFile f = new AlarmFile();
        List<String> all = lines(text);
        for (int i = 0; i < all.size(); i++) {
            String s = all.get(i), body = s.trim();
            if (body.isEmpty()) continue;
            boolean on = !body.startsWith("#");
            if (!on) body = body.replaceFirst("^#+\\s*", "");
            try {
                Alarm a = alarm(body);
                a.line = i + 1;
                a.raw = s;
                a.on = on;
                f.alarms.add(a);
            } catch (IllegalArgumentException e) {
                if (!on) continue;   // a note
                Bad b = new Bad();
                b.line = i + 1;
                b.raw = s;
                b.why = e.getMessage();
                f.bad.add(b);
            }
        }
        return f;
    }

    /** One alarm without its #, or the reason it is not one. */
    static Alarm alarm(String s) {
        String[] t = s.trim().split("[ \t]+", 3);
        Alarm a = new Alarm();
        if (!t[0].matches("\\d\\d:\\d\\d") || Integer.parseInt(t[0].substring(0, 2)) > 23 || Integer.parseInt(t[0].substring(3)) > 59)
            throw new IllegalArgumentException("the time must be HH:MM, from 00:00 to 23:59, not \"" + t[0] + "\"");
        a.hour = Integer.parseInt(t[0].substring(0, 2));
        a.minute = Integer.parseInt(t[0].substring(3));
        if (t.length < 2) throw new IllegalArgumentException("no repeat after the time: once YYYY-MM-DD, daily, weekdays, or days such as mon,wed,fri");
        String r = t[1].toLowerCase(Locale.US), rest = t.length > 2 ? t[2] : "";
        if (r.equals("daily")) {
            a.repeat = r;
            a.days = EVERY;
        } else if (r.equals("weekdays")) {
            a.repeat = r;
            a.days = WEEKDAYS;
        } else if (r.equals("once")) {
            String[] u = rest.trim().split("[ \t]+", 2);
            if (!u[0].matches("\\d{4}-\\d\\d-\\d\\d")) throw new IllegalArgumentException("once needs a date YYYY-MM-DD after it");
            a.repeat = r;
            a.year = Integer.parseInt(u[0].substring(0, 4));
            a.month = Integer.parseInt(u[0].substring(5, 7));
            a.day = Integer.parseInt(u[0].substring(8));
            if (a.month < 1 || a.month > 12 || a.day < 1 || a.day > new GregorianCalendar(a.year, a.month - 1, 1).getActualMaximum(Calendar.DAY_OF_MONTH))
                throw new IllegalArgumentException(u[0] + " is not a date");
            rest = u.length > 1 ? u[1] : "";
        } else if (r.matches("[a-z]+(,[a-z]+)*") && (r.indexOf(',') >= 0 || Arrays.asList(DAYS).contains(r))) {
            a.repeat = "days";
            for (String d : r.split(",")) {
                int k = Arrays.asList(DAYS).indexOf(d);
                if (k < 0) throw new IllegalArgumentException("\"" + d + "\" is not a day: the days are mon tue wed thu fri sat sun");
                if ((a.days & 1 << k) != 0) throw new IllegalArgumentException(d + " is named twice");
                a.days |= 1 << k;
            }
        } else {
            throw new IllegalArgumentException("the repeat must be once YYYY-MM-DD, daily, weekdays, or days such as mon,wed,fri, not \"" + t[1] + "\"");
        }
        a.text = rest.trim();
        if (a.text.isEmpty()) throw new IllegalArgumentException("the alarm has no text");
        return a;
    }

    /** When it rings next, strictly after `after` (ms since 1970), on this zone's clock; -1: never again. A time that a change to
     *  summer time skips rings at the same time on the moved clock (02:30 becomes 03:30). */
    static long next(Alarm a, long after, TimeZone zone) {
        if (!a.on) return -1;
        Calendar c = new GregorianCalendar(zone, Locale.US);
        if (a.repeat.equals("once")) {
            c.clear();
            c.set(a.year, a.month - 1, a.day, a.hour, a.minute, 0);
            return c.getTimeInMillis() > after ? c.getTimeInMillis() : -1;
        }
        c.setTimeInMillis(after);
        int y = c.get(Calendar.YEAR), m = c.get(Calendar.MONTH), d = c.get(Calendar.DAY_OF_MONTH);
        for (int k = 0; k <= 7; k++) {
            c.clear();
            c.set(y, m, d + k, 12, 0, 0);
            if ((a.days & 1 << c.get(Calendar.DAY_OF_WEEK) - 1) == 0) continue;
            c.clear();
            c.set(y, m, d + k, a.hour, a.minute, 0);
            if (c.getTimeInMillis() > after) return c.getTimeInMillis();
        }
        return -1;
    }

    /** It rings at t. */
    static boolean due(Alarm a, long t, TimeZone zone) { return next(a, t - 1, zone) == t; }

    /** The first time any alarm rings after `from`, or -1. */
    long first(long from, TimeZone zone) {
        long best = -1;
        for (Alarm a : alarms) {
            long t = next(a, from, zone);
            if (t >= 0 && (best < 0 || t < best)) best = t;
        }
        return best;
    }

    /** Line n (from 1) of `text` replaced by `line`, removed when `line` is empty, or `line` added when n is 0. `old` is what the
     *  page showed on line n: another text there means the file changed since. Throws with the reason. */
    static String edit(String text, int n, String old, String line) {
        List<String> all = lines(text.isEmpty() ? HEAD : text);
        String now = line == null ? "" : line.trim();
        if (now.indexOf('\n') >= 0 || now.indexOf('\r') >= 0) throw new IllegalArgumentException("an alarm is one line");
        if (!now.isEmpty()) {
            alarm(now.replaceFirst("^#+\\s*", ""));
            if (now.startsWith("#")) now = "# " + now.replaceFirst("^#+\\s*", "");
        }
        if (n == 0) {
            if (now.isEmpty()) throw new IllegalArgumentException("there is no alarm to add");
            all.add(now);
        } else {
            if (n < 1 || n > all.size() || !all.get(n - 1).equals(old)) throw new IllegalArgumentException("the alarm file changed since it was shown: look again");
            if (now.isEmpty()) all.remove(n - 1);
            else all.set(n - 1, now);
        }
        StringBuilder b = new StringBuilder();
        for (String s : all) b.append(s).append('\n');
        return b.toString();
    }

    static String quote(String s) {
        if (s == null) return "null";
        StringBuilder b = new StringBuilder("\"");
        for (char c : s.toCharArray()) {
            if (c == '"' || c == '\\') b.append('\\').append(c);
            else if (c < 0x20 || c == 0x2028 || c == 0x2029) b.append(String.format(Locale.US, "\\u%04x", (int) c));
            else b.append(c);
        }
        return b.append('"').toString();
    }
    private static String time(long t) { return t < 0 ? "null" : String.valueOf(t); }

    /** For the Today tab: each alarm with when it rings today (todayAt, ms; null when not today) and next (ms; null: never again),
     *  and each line that is not an alarm with its reason. */
    String json(long now, TimeZone zone) {
        Calendar c = new GregorianCalendar(zone, Locale.US);
        c.setTimeInMillis(now);
        c.set(Calendar.HOUR_OF_DAY, 0);
        c.set(Calendar.MINUTE, 0);
        c.set(Calendar.SECOND, 0);
        c.set(Calendar.MILLISECOND, 0);
        long midnight = c.getTimeInMillis();
        c.add(Calendar.DAY_OF_MONTH, 1);
        long tomorrow = c.getTimeInMillis();
        StringBuilder b = new StringBuilder("{\"alarms\":[");
        for (int i = 0; i < alarms.size(); i++) {
            Alarm a = alarms.get(i);
            boolean was = a.on;
            a.on = true;   // when it would ring, even if it is off
            long today = next(a, midnight - 1, zone);
            a.on = was;
            StringBuilder days = new StringBuilder();
            for (int k = 1; k <= 7; k++) if ((a.days & 1 << k % 7) != 0) days.append(days.length() > 0 ? "," : "").append(DAYS[k % 7]);
            b.append(i > 0 ? "," : "").append("{\"line\":").append(a.line).append(",\"raw\":").append(quote(a.raw)).append(",\"on\":").append(a.on)
                .append(",\"at\":").append(quote(a.at())).append(",\"repeat\":").append(quote(a.repeat))
                .append(",\"date\":").append(a.repeat.equals("once") ? quote(a.year + "-" + two(a.month) + "-" + two(a.day)) : "null")
                .append(",\"days\":").append(quote(days.toString())).append(",\"text\":").append(quote(a.text)).append(",\"id\":").append(a.id())
                .append(",\"todayAt\":").append(today >= midnight && today < tomorrow ? String.valueOf(today) : "null")
                .append(",\"next\":").append(time(next(a, now, zone))).append('}');
        }
        b.append("],\"bad\":[");
        for (int i = 0; i < bad.size(); i++) {
            Bad x = bad.get(i);
            b.append(i > 0 ? "," : "").append("{\"line\":").append(x.line).append(",\"raw\":").append(quote(x.raw)).append(",\"why\":").append(quote(x.why)).append('}');
        }
        return b.append("]}").toString();
    }
}
