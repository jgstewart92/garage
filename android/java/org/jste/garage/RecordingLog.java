package org.jste.garage;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;

/**
 * A recorder log (dlog, logger/DLOG.md) made ready for a run, read in a stream: an hour of motion is 60 MB and more, and
 * never in memory at once. Everything said about the log (markers, length, top speed, samples lost) is counted on every row.
 * A log of up to LIMIT goes to the run as it is. A longer one goes thinned: channels of FAST_HZ and more as their means over
 * steps of `step` seconds, slower ones at most once a step, and every row with a marker or a count as it stands. The
 * recording itself is never changed. Plain Java, so test/recording_check.py runs it on this computer.
 */
final class RecordingLog {
    static final long LIMIT = 4L << 20;         // 4 MB: about 6 minutes of acceleration, 3 with rotation
    private static final double FAST_HZ = 20;   // motion is far above it, GPS far below
    private static final double[] STEPS = { 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10 };

    final List<Double> markers = new ArrayList<>();
    String start, source, state;
    long bytes, rows;
    double last, top = Double.NaN, lost = Double.NaN, step;   // step 0: the log as it is
    boolean ended;                                            // "# end": the recording was stopped, not cut off
    byte[] text;

    private String[] names, units;
    private boolean[] fast;
    private final List<String> head = new ArrayList<>();
    private String header;
    private long eventBytes, fastRows, fastBytes, slowRows, slowBytes;

    private interface Row {
        boolean take(byte[] b, int n, double t, int[] at) throws IOException;   // at[k]: where cell k begins; false: enough
    }

    static RecordingLog read(File log, long limit) throws IOException {
        RecordingLog r = new RecordingLog();
        r.bytes = log.length();
        long whole = r.pass(log, r.new Count());
        if (whole <= limit) {
            r.text = new byte[(int) whole];
            try (InputStream in = new FileInputStream(log)) {
                for (int n = 0, k; n < r.text.length; n += k)
                    if ((k = in.read(r.text, n, r.text.length - n)) < 0) throw new IOException("the log became shorter");
            }
            return r;
        }
        for (double step : STEPS) {
            double bins = Math.ceil(r.last / step) + 1;   // a guess on the safe side, so that one pass is enough
            double size = r.eventBytes + Math.min(r.fastRows, bins) * (1.7 * r.fastBytes / Math.max(1, r.fastRows))
                + Math.min(r.slowRows, bins) * (1.1 * r.slowBytes / Math.max(1, r.slowRows));
            if (size > limit && step != STEPS[STEPS.length - 1]) continue;
            Thin t = r.new Thin(step, limit);
            r.pass(log, t);
            if (t.finish()) return r;
        }
        throw new IOException("it cannot be made shorter than " + (limit >> 20) + " MB");
    }

    /* Every whole row in turn; what is cut off at the end (no line end: the app was killed) is left out. Returns the bytes of whole lines. */
    private long pass(File log, Row to) throws IOException {
        boolean first = names == null;
        try (InputStream in = new FileInputStream(log)) {
            byte[] buf = new byte[1 << 16], line = new byte[4096];
            int[] at = null;
            int n = 0;
            long whole = 0, row = 0;
            double before = Double.NEGATIVE_INFINITY;
            boolean columns = false;
            for (int got; (got = in.read(buf)) > 0; )
                for (int i = 0; i < got; i++) {
                    byte c = buf[i];
                    if (c != '\n') {
                        if (n == line.length) line = Arrays.copyOf(line, 2 * n);
                        line[n++] = c;
                        continue;
                    }
                    whole += n + 1;
                    int len = n;
                    n = 0;
                    if (len == 0) continue;
                    if (line[0] == '#') {
                        if (first) note(new String(line, 0, len, StandardCharsets.UTF_8), columns);
                        continue;
                    }
                    if (!columns) {
                        columns = true;
                        if (first) columns(new String(line, 0, len, StandardCharsets.UTF_8));
                        at = new int[names.length + 1];
                        continue;
                    }
                    row++;
                    int cells = 1;
                    for (int k = 0; k < len; k++) if (line[k] == ',') { if (cells < names.length) at[cells] = k + 1; cells++; }
                    if (cells != names.length) throw new IOException("row " + row + " of the log has " + cells + " cells, not " + names.length);
                    at[cells] = len + 1;
                    double t = number(line, 0, at[1] - 1);
                    if (!(t >= before)) throw new IOException("time goes backwards at row " + row + " of the log");
                    before = t;
                    if (!to.take(line, len, t, at)) return whole;
                }
            if (!columns) throw new IOException("it is not a whole dlog file");
            return whole;
        }
    }

    private void note(String l, boolean after) throws IOException {
        if (after) {
            ended |= l.equals("# end");
            return;
        }
        if (head.isEmpty() && !l.startsWith("# dlog 1.")) throw new IOException("it is not a dlog file");
        head.add(l);
        if (l.startsWith("# start: ")) start = l.substring(9);
        if (l.startsWith("# source: ")) source = l.substring(10);
        if (l.startsWith("# state: ")) state = l.substring(9);
    }

    private void columns(String l) throws IOException {
        if (head.isEmpty() || !l.startsWith("time [s],")) throw new IOException("it is not a dlog file");
        header = l;
        String[] c = l.split(",");
        names = new String[c.length];
        units = new String[c.length];
        fast = new boolean[c.length];
        String rates = "";
        for (String h : head) if (h.startsWith("# rates: ")) rates = ", " + h.substring(9) + ",";
        for (int k = 0; k < c.length; k++) {
            int b = c[k].lastIndexOf(" [");
            if (b < 0 || !c[k].endsWith("]")) throw new IOException("column " + c[k] + " has no unit");
            names[k] = c[k].substring(0, b);
            units[k] = c[k].substring(b + 2, c[k].length() - 1);
            int r = rates.indexOf(", " + names[k] + " ");
            if (r >= 0) {
                String v = rates.substring(r + names[k].length() + 3);
                fast[k] = Double.parseDouble(v.substring(0, v.indexOf(' '))) >= FAST_HZ;
            }
        }
    }

    private boolean event(int k) { return k > 0 && units[k].isEmpty(); }   // a marker or a count: a channel without a unit

    /* A cell's number, NaN when empty. Up to 18 digits in a long and a power of ten; anything else goes to Java's own reader. */
    private static final double[] TEN = { 1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    static double number(byte[] b, int from, int to) throws IOException {
        if (from == to) return Double.NaN;
        int i = from, digits = 0, point = -1;
        boolean minus = b[i] == '-';
        if (minus) i++;
        long m = 0;
        for (; i < to; i++) {
            if (b[i] == '.' && point < 0) point = i;
            else if (b[i] >= '0' && b[i] <= '9' && digits < 15) { m = 10 * m + b[i] - '0'; if (m > 0) digits++; }
            else break;
        }
        int places = point < 0 ? 0 : i - point - 1;
        if (i == to && places < TEN.length && to - from > (minus ? 1 : 0) && b[to - 1] != '.') return (minus ? -1 : 1) * (m / TEN[places]);
        try {
            return Double.parseDouble(new String(b, from, to - from, StandardCharsets.US_ASCII));
        } catch (NumberFormatException e) {
            throw new IOException("the log has a cell that is no number");
        }
    }

    private final class Count implements Row {
        @Override public boolean take(byte[] b, int n, double t, int[] at) throws IOException {
            rows++;
            last = t;
            boolean any = false, quick = false, slow = false;
            for (int k = 1; k < names.length; k++) {
                int from = at[k], to = at[k + 1] - 1;
                if (names[k].equals("samples_lost") && Double.isNaN(lost)) lost = 0;
                if (from == to) continue;
                if (event(k)) any = true; else if (fast[k]) quick = true; else slow = true;
                if (names[k].equals("voice_onset") && number(b, from, to) != 0) markers.add(t);
                else if (names[k].equals("samples_lost")) lost = number(b, from, to);
                else if (names[k].equals("speed") && units[k].equals("m/s")) {
                    double v = number(b, from, to);
                    if (!(v <= top)) top = v;
                }
            }
            if (any) eventBytes += n + 1;
            if (quick) { fastRows++; fastBytes += n + 1; }
            if (slow) { slowRows++; slowBytes += n + 1; }
            return true;
        }
    }

    private final class Thin implements Row {
        final ByteArrayOutputStream out = new ByteArrayOutputStream(1 << 20);
        final double over;
        final long limit;
        final double[] sum = new double[names.length];
        final int[] count = new int[names.length];
        final long[] kept = new long[names.length];
        final List<Object[]> bin = new ArrayList<>();
        long now = -1;
        double times;
        int samples;

        Thin(double step, long limit) throws IOException {
            over = step;
            this.limit = limit;
            Arrays.fill(kept, -1);
            StringBuilder means = new StringBuilder(), rates = new StringBuilder();
            for (int k = 1; k < names.length; k++) if (fast[k]) means.append(means.length() == 0 ? "" : ", ").append(names[k]);
            for (String h : head) {
                if (h.startsWith("# rates: "))
                    for (String r : h.substring(9).split(", ")) {
                        String name = r.substring(0, r.indexOf(' '));
                        boolean mean = fast[Arrays.asList(names).indexOf(name)];
                        rates.append(rates.length() == 0 ? "# rates: " : ", ").append(mean ? name + " " + trim(1 / over) + " Hz" : r);
                    }
                else put(h);
            }
            if (rates.length() > 0) put(rates.toString());
            put("# note: thinned for the run from " + rows + " rows to fit " + (limit >> 20) + " MB" + (means.length() == 0 ? "" : ": means over "
                + trim(over) + " s of " + means) + "; slower channels at most once in " + trim(over) + " s; every marker kept; the recording keeps every sample");
            put(header);
        }
        void put(String l) throws IOException { out.write((l + "\n").getBytes(StandardCharsets.UTF_8)); }

        @Override public boolean take(byte[] b, int n, double t, int[] at) throws IOException {
            long k0 = (long) Math.floor(t / over);
            if (k0 != now) { flush(); now = k0; }
            boolean keep = false, quick = false;
            for (int k = 1; k < names.length; k++) {
                if (at[k] == at[k + 1] - 1) continue;
                if (event(k)) keep = true;
                else if (!fast[k]) { if (kept[k] != now) { keep = true; kept[k] = now; } }
                else {
                    sum[k] += number(b, at[k], at[k + 1] - 1);
                    count[k]++;
                    quick = true;
                }
            }
            if (quick) { times += t; samples++; }
            if (keep) {
                StringBuilder l = new StringBuilder(new String(b, 0, at[1] - 1, StandardCharsets.US_ASCII));
                for (int k = 1; k < names.length; k++)
                    l.append(',').append(fast[k] ? "" : new String(b, at[k], at[k + 1] - 1 - at[k], StandardCharsets.US_ASCII));
                bin.add(new Object[] { t, l.toString() });
            }
            return out.size() <= limit;
        }
        private void flush() throws IOException {
            if (samples > 0) {
                double t = times / samples;
                StringBuilder l = new StringBuilder(micros(t));
                for (int k = 1; k < names.length; k++) l.append(',').append(count[k] > 0 ? Float.toString((float) (sum[k] / count[k])) : "");
                bin.add(new Object[] { Double.parseDouble(micros(t)), l.toString() });
                Arrays.fill(sum, 0);
                Arrays.fill(count, 0);
                times = samples = 0;
            }
            bin.sort(Comparator.comparingDouble(o -> (Double) o[0]));   // stable: rows of one moment keep their order
            for (Object[] o : bin) put((String) o[1]);
            bin.clear();
        }
        boolean finish() throws IOException {
            flush();
            if (ended) put("# end");
            if (out.size() > limit) return false;
            text = out.toByteArray();
            step = over;
            return true;
        }
    }

    private static String micros(double t) {
        long u = Math.round(t * 1e6);
        String f = Long.toString(1000000 + u % 1000000);
        return u / 1000000 + "." + f.substring(1);
    }
    private static String trim(double v) {
        String s = Double.toString(Math.round(v * 1000) / 1000.0);
        return s.endsWith(".0") ? s.substring(0, s.length() - 2) : s;
    }

    static String quote(String s) {
        if (s == null) return "null";
        StringBuilder b = new StringBuilder("\"");
        for (char c : s.toCharArray())
            if (c == '"' || c == '\\') b.append('\\').append(c);
            else if (c < 32 || c > 126) b.append(String.format("\\u%04x", (int) c));
            else b.append(c);
        return b.append('"').toString();
    }
    private static String json(double v) { return Double.isNaN(v) ? "null" : Double.toString(v); }

    /** What the page needs beside the text. */
    String json() {
        StringBuilder m = new StringBuilder();
        for (double t : markers) m.append(m.length() == 0 ? "" : ",").append(t);
        return "{\"bytes\":" + bytes + ",\"kept\":" + text.length + ",\"rows\":" + rows + ",\"last_s\":" + json(last) + ",\"top_speed_ms\":" + json(top)
            + ",\"lost\":" + json(lost) + ",\"step_s\":" + json(step) + ",\"ended\":" + ended + ",\"start\":" + quote(start) + ",\"source\":" + quote(source)
            + ",\"state\":" + quote(state) + ",\"markers\":[" + m + "]}";
    }
}
