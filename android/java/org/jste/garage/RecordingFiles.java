package org.jste.garage;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.Map;
import java.util.TreeMap;

/**
 * The recordings in a folder: NAME.dlog.csv, NAME.wav and NAME.rec.tsv (recorder/recorder.h). `live` is the one being written
 * now, or null: it is not in the list and nothing here touches it. Plain Java, tested on a desktop.
 */
final class RecordingFiles {
    static final String[] PARTS = { ".dlog.csv", ".wav", ".rec.tsv" };
    static final String NAME = "[A-Za-z0-9_-][A-Za-z0-9._-]{0,79}";   // what RecordingProvider shares

    private static String head(File f) throws IOException {   // the first 4 KB hold a log's head
        byte[] b = new byte[4096];
        int n = 0;
        try (InputStream in = new FileInputStream(f)) {
            for (int k; n < b.length && (k = in.read(b, n, b.length - n)) > 0; ) n += k;
        }
        return new String(b, 0, n, StandardCharsets.UTF_8);
    }

    private static String value(String text, String key) {   // of "key value" at a line's start, or null
        for (String l : text.split("\n")) if (l.startsWith(key)) return l.substring(key.length());
        return null;
    }

    /* the time of the last whole row: how long a recording ran that was cut off before its report */
    private static String last(File log) throws IOException {
        try (RandomAccessFile f = new RandomAccessFile(log, "r")) {
            byte[] b = new byte[(int) Math.min(8192, f.length())];
            f.seek(f.length() - b.length);
            f.readFully(b);
            String[] l = new String(b, StandardCharsets.UTF_8).split("\n", -1);
            for (int i = l.length - 2; i > 0; i--) if (l[i].matches("[0-9]+\\.[0-9]+,.*")) return l[i].substring(0, l[i].indexOf(','));
        }
        return null;
    }

    private static String number(String s) { return s != null && s.matches("[0-9]+(\\.[0-9]+)?") ? s : "null"; }

    /** A JSON array, newest last. */
    static String list(File dir, String live) {
        Map<String, File> found = new TreeMap<>();
        File[] all = dir.listFiles();
        if (all != null)
            for (File f : all) {
                for (String p : PARTS)
                    if (f.getName().endsWith(p)) found.put(f.getName().substring(0, f.getName().length() - p.length()), f);
                if (f.getName().endsWith(".new")) f.delete();   // a rename that was cut off; the recording itself is whole
            }
        StringBuilder out = new StringBuilder("[");
        for (String name : found.keySet()) {
            if (name.equals(live) || !name.matches(NAME)) continue;
            File log = new File(dir, name + PARTS[0]), wav = new File(dir, name + PARTS[1]), rep = new File(dir, name + PARTS[2]);
            String start = null, report = "", elapsed = null;
            try {
                if (rep.isFile()) report = head(rep);
                if (log.isFile()) {
                    start = value(head(log), "# start: ");
                    elapsed = rep.isFile() ? value(report, "elapsed_s\t") : last(log);
                }
                if (!rep.isFile() && wav.length() > 44) {   // cut off: the sound is 16 kHz, 2 bytes, from the log's time 0, and may run on after the last row
                    double sound = (wav.length() - 44) / 32000.0;
                    if (elapsed == null || Double.parseDouble(elapsed) < sound) elapsed = String.format(java.util.Locale.ROOT, "%.3f", sound);
                }
            } catch (IOException e) { /* shown without them */ }
            out.append(out.length() == 1 ? "" : ",").append("{\"name\":").append(RecordingLog.quote(name))
                .append(",\"log\":").append(log.isFile() ? log.length() : -1).append(",\"sound\":").append(wav.isFile() ? wav.length() : -1)
                .append(",\"start\":").append(RecordingLog.quote(start)).append(",\"state\":").append(RecordingLog.quote(value(report, "state\t")))
                .append(",\"reason\":").append(RecordingLog.quote(value(report, "reason\t"))).append(",\"elapsed_s\":").append(number(elapsed))
                .append(",\"lost\":").append(number(value(report, "lost\t"))).append(",\"markers\":").append(number(value(report, "markers\t"))).append('}');
        }
        return out.append(']').toString();
    }

    private static void usable(File dir, String name, String live) throws IOException {
        if (!name.matches(NAME)) throw new IOException("A name has letters, digits, dots, dashes and underscores, 80 at most.");
        if (name.equals(live)) throw new IOException("This recording is still running. Stop it first.");
    }
    private static boolean any(File dir, String name) {
        for (String p : PARTS) if (new File(dir, name + p).exists()) return true;
        return false;
    }

    /** All three files, and the log's own line that names its sound file. Cut off at any moment, nothing recorded is lost. */
    static void rename(File dir, String from, String to, String live) throws IOException {
        usable(dir, from, live);
        usable(dir, to, live);
        if (from.equals(to)) return;
        if (!any(dir, from)) throw new IOException("There is no recording " + from + ".");
        if (any(dir, to)) throw new IOException("There is already a recording " + to + ".");
        File log = new File(dir, from + PARTS[0]), part = new File(dir, to + PARTS[0] + ".new");
        if (log.isFile()) {
            if (dir.getUsableSpace() < log.length() + (16L << 20)) throw new IOException("There is not enough room on the phone to rename it.");
            byte[] was = ("# audio: " + from + ".wav\n").getBytes(StandardCharsets.UTF_8), is = ("# audio: " + to + ".wav\n").getBytes(StandardCharsets.UTF_8);
            int at = head(log).indexOf("\n" + new String(was, StandardCharsets.UTF_8)) + 1;   // the head is ASCII up to here but for the phone's name
            at = at > 0 ? head(log).substring(0, at).getBytes(StandardCharsets.UTF_8).length : 0;
            try (InputStream in = new FileInputStream(log); FileOutputStream out = new FileOutputStream(part)) {
                byte[] b = new byte[1 << 16];
                long done = 0;
                for (int n; (n = in.read(b, 0, at > 0 && done < at ? (int) Math.min(b.length, at - done) : b.length)) > 0; ) {
                    out.write(b, 0, n);
                    done += n;
                    if (at > 0 && done == at) {
                        for (long skip = was.length; skip > 0; ) skip -= in.skip(skip);
                        out.write(is);
                    }
                }
                out.getFD().sync();
            } catch (IOException e) {
                part.delete();
                throw e;
            }
        }
        for (int k = 1; k < PARTS.length; k++) {
            File f = new File(dir, from + PARTS[k]);
            if (f.exists() && !f.renameTo(new File(dir, to + PARTS[k]))) throw new IOException("The phone would not rename " + f.getName() + ".");
        }
        if (log.isFile()) {
            if (!part.renameTo(new File(dir, to + PARTS[0]))) throw new IOException("The phone would not rename " + log.getName() + ".");
            log.delete();
        }
    }

    static void remove(File dir, String name, String live) throws IOException {
        usable(dir, name, live);
        for (String p : PARTS) {
            File f = new File(dir, name + p);
            if (f.exists() && !f.delete()) throw new IOException("The phone would not delete " + f.getName() + ".");
        }
    }
}
