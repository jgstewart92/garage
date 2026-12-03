package org.jste.garage;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;
import android.webkit.JavascriptInterface;
import android.webkit.WebView;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.FutureTask;
import org.jste.recorder.RecorderService;
import org.jste.recorder.RecordingProvider;

/** The Record page's way to the recorder (recorder/), as "GarageRecorder". An answer that is a reason is a sentence, "" is success. */
final class RecordBridge {
    private static final int PIECE = 256 * 1024;   // logger.js's own size for a stored piece
    private static String name;                    // of the running recording; the service outlives the screen
    private final Activity a;
    private final WebView view;
    private volatile RecordingLog read;
    private volatile String said;
    private Thread reader;

    RecordBridge(Activity a, WebView view) {
        this.a = a;
        this.view = view;
    }

    private String live() { return RecorderService.recording() ? name : null; }
    private File folder() { return RecorderService.folder(a); }

    private interface Work { String run() throws Exception; }
    private String onScreenThread(Work w) {   // the service is driven from the main thread
        FutureTask<String> f = new FutureTask<>(w::run);
        a.runOnUiThread(f);
        try {
            return f.get();
        } catch (Exception e) {
            return "The phone refused: " + (e.getCause() == null ? e : e.getCause()).getMessage();
        }
    }

    /* ---- permissions: each asked for when its own switch goes on, and never otherwise ---- */
    private static String[] needs(String what) {
        if ("voice".equals(what)) return new String[] { Manifest.permission.RECORD_AUDIO };
        // Android 12 ignores a request for the precise location without the approximate one beside it
        if ("location".equals(what)) return new String[] { Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION };
        if ("notice".equals(what) && Build.VERSION.SDK_INT >= 33) return new String[] { Manifest.permission.POST_NOTIFICATIONS };
        return new String[0];
    }
    private boolean allowed(String what) {
        if (!"notice".equals(what)) return Sources.allowed(a, what);
        return Build.VERSION.SDK_INT < 33 || a.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED;
    }
    private static final String[] ASKED = { "voice", "location", "notice" };
    private static final int FIRST = 60;   // request codes 60 to 62

    /** True: allowed already. False: the phone asks now, and window.garageAllowed(what, yes) has the answer. */
    @JavascriptInterface
    public boolean allow(String what) {
        int k = Arrays.asList(ASKED).indexOf(what);
        if (k < 0 || allowed(what)) return true;
        a.runOnUiThread(() -> a.requestPermissions(needs(what), FIRST + k));
        return false;
    }
    void answered(int code) {
        int k = code - FIRST;
        if (k >= 0 && k < ASKED.length) view.evaluateJavascript("window.garageAllowed&&garageAllowed('" + ASKED[k] + "'," + allowed(ASKED[k]) + ")", null);
    }

    /* ---- recording ---- */
    @JavascriptInterface
    public String state() {
        boolean on = RecorderService.recording();
        return "{\"recording\":" + on + ",\"name\":" + RecordingLog.quote(on ? name : null) + ",\"report\":" + RecordingLog.quote(RecorderService.status())
            + ",\"voice\":" + allowed("voice") + ",\"location\":" + allowed("location") + ",\"notice\":" + allowed("notice")
            + ",\"askNotice\":" + (Build.VERSION.SDK_INT >= 33) + "}";
    }
    @JavascriptInterface
    public String start(boolean motion, boolean location, boolean voice) {
        return onScreenThread(() -> {
            if (RecorderService.recording()) return "A recording is already running.";
            RecorderService.Session s = new RecorderService.Session();
            s.name = new SimpleDateFormat("yyyy-MM-dd_HH-mm-ss", Locale.US).format(new Date());
            Sources.put(s, motion, location, voice);
            String wrong = RecorderService.start(a, s);
            if (wrong == null) name = s.name;
            return wrong == null ? "" : wrong;
        });
    }
    @JavascriptInterface
    public void stop() { a.runOnUiThread(RecorderService::stop); }

    /* ---- the recordings ---- */
    @JavascriptInterface
    public String list() { return RecordingFiles.list(folder(), live()); }
    @JavascriptInterface
    public String rename(String from, String to) {
        try {
            RecordingFiles.rename(folder(), from, to, live());
            return "";
        } catch (IOException e) {
            return String.valueOf(e.getMessage());
        }
    }
    @JavascriptInterface
    public String remove(String which) {
        try {
            RecordingFiles.remove(folder(), which, live());
            return "";
        } catch (IOException e) {
            return String.valueOf(e.getMessage());
        }
    }
    @JavascriptInterface
    public String share(String which) {
        return onScreenThread(() -> {
            Intent i = which.equals(live()) ? null : RecordingProvider.share(a, which);
            if (i == null) return "There is nothing to share.";
            a.startActivity(i);
            return "";
        });
    }

    /* ---- one log on its way to a run: open reads it on a thread of its own, opened is "" until then, piece gives its text ---- */
    @JavascriptInterface
    public synchronized void open(String which) {
        if (reader != null && reader.isAlive()) return;
        read = null;
        said = "";
        reader = new Thread(() -> {
            try {
                if (!which.matches(RecordingFiles.NAME) || which.equals(live())) throw new IOException("it is still running");
                RecordingLog r = RecordingLog.read(new File(folder(), which + RecordingFiles.PARTS[0]), RecordingLog.LIMIT);
                read = r;
                said = r.json();
            } catch (IOException | RuntimeException | OutOfMemoryError e) {
                said = "{\"error\":" + RecordingLog.quote("This recording's log cannot be used: " + e.getMessage() + ".") + "}";
            }
        }, "recording-reader");
        reader.start();
    }
    @JavascriptInterface
    public String opened() { return said; }
    @JavascriptInterface
    public String piece(int k) {   // "" after the last one
        RecordingLog r = read;
        if (r == null) return "";
        int from = edge(r.text, k), to = edge(r.text, k + 1);
        return new String(r.text, from, to - from, StandardCharsets.UTF_8);
    }
    private static int edge(byte[] b, int k) {   // where piece k begins: never inside a character (the phone's name may have one)
        int at = (int) Math.min((long) k * PIECE, b.length);
        while (at < b.length && (b[at] & 0xc0) == 0x80) at++;
        return at;
    }
    @JavascriptInterface
    public void close() { read = null; }
}
