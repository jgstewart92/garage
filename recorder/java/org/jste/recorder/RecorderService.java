package org.jste.recorder;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import java.io.File;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * Keeps a recording going with the screen off, behind a notification with a Stop button. start, stop, recording and
 * status are the whole interface; call them on the main thread. Start only while the app is on the screen: Android
 * refuses a microphone or location service started from behind.
 */
public final class RecorderService extends Service {
    /** What to record. Every source is off until asked for. */
    public static final class Session {
        public boolean accelerometer, gyroscope, location, voice;
        public String subject, state = "MEASURED";
        public String name; // null: the date and time
        public final List<Source> extra = new ArrayList<>();
    }

    private static final String STOP = "org.jste.recorder.STOP", CHANNEL = "recording";
    private static final int NOTE = 7301, NOTE_FAILED = 7302;

    private static Session wanted;
    private static volatile RecorderService live;
    private static volatile String last = "";
    private static final StringBuffer notes = new StringBuffer();

    public static File folder(Context c) { return new File(c.getFilesDir(), "recordings"); }
    public static boolean recording() { return live != null || wanted != null; }

    /** The recorder's report, then one "note TAB text" line for each source that could not be recorded. */
    public static String status() {
        RecorderService s = live;
        String now = s != null ? s.now() : null;
        return (now != null ? now : last) + notes;
    }

    /** Null when started, or why not. */
    public static String start(Context c, Session s) {
        if (recording()) return "A recording is already running.";
        notes.setLength(0);
        last = "";
        wanted = s;
        Intent i = new Intent(c, RecorderService.class);
        try {
            if (Build.VERSION.SDK_INT >= 26) c.startForegroundService(i); else c.startService(i);
        } catch (RuntimeException e) {
            wanted = null;
            return "Android would not start the recording: " + e.getMessage();
        }
        return null;
    }
    public static void stop() { RecorderService s = live; if (s != null) s.finish(); }

    private final Handler main = new Handler(Looper.getMainLooper());
    private final List<Source> sources = new ArrayList<>();
    private Recorder rec;
    private HandlerThread thread;
    private Thread writer;
    private volatile boolean run;
    private PowerManager.WakeLock wake;

    @Override public IBinder onBind(Intent i) { return null; }

    @Override public int onStartCommand(Intent i, int flags, int startId) {
        if (i != null && STOP.equals(i.getAction())) {
            finish();
            stopSelf();
            return START_NOT_STICKY;
        }
        Session s = wanted;
        wanted = null;
        if (s == null || live != null) {
            if (live == null) stopSelf();
            return START_NOT_STICKY;
        }
        live = this;
        try {
            foreground(s);
            begin(s);
        } catch (Exception e) {
            note(e.getMessage());
            finish();
        }
        return START_NOT_STICKY; // a killed recording is whole up to its last second; starting a new one is for the person to choose
    }

    private static void note(String s) { notes.append("note\t").append(s).append('\n'); }

    /* Android 14 wants each type's permission held when the service starts, and only types it will use: so they come from
       what is on and allowed now. A phone with only its motion sensors on has no type of its own: special use. */
    private void foreground(Session s) {
        int type = 0;
        if (Build.VERSION.SDK_INT >= 29 && s.location && LocationSource.allowed(this)) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION;
        if (Build.VERSION.SDK_INT >= 30 && s.voice && AudioSource.allowed(this)) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE;
        if (Build.VERSION.SDK_INT >= 34 && type == 0) type = ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE;
        Notification n = notification("Recording", true);
        if (Build.VERSION.SDK_INT < 29) {
            startForeground(NOTE, n);
            return;
        }
        try {
            startForeground(NOTE, n, type);
        } catch (RuntimeException e) { // a service that never gets to the foreground takes the whole app down
            note("Android allows only the motion sensors with the screen off: " + e.getMessage());
            startForeground(NOTE, n, Build.VERSION.SDK_INT >= 34 ? ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE : 0);
        }
    }

    private Notification notification(String text, boolean running) {
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= 26) // low: it shows, without a sound or a popup
            nm.createNotificationChannel(new NotificationChannel(CHANNEL, "Recording", NotificationManager.IMPORTANCE_LOW));
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(this, CHANNEL) : new Notification.Builder(this);
        b.setSmallIcon(android.R.drawable.ic_btn_speak_now).setContentTitle(text).setOngoing(running).setOnlyAlertOnce(true);
        Intent open = getPackageManager().getLaunchIntentForPackage(getPackageName());
        if (open != null) b.setContentIntent(PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE));
        if (running) {
            PendingIntent stop = PendingIntent.getService(this, 1, new Intent(this, RecorderService.class).setAction(STOP), PendingIntent.FLAG_IMMUTABLE);
            b.setUsesChronometer(true).setWhen(System.currentTimeMillis())
             .addAction(new Notification.Action.Builder(null, "Stop", stop).build());
            if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        }
        return b.build();
    }

    private void begin(Session s) throws Exception {
        List<Source> all = new ArrayList<>();
        if (s.accelerometer) all.add(SensorSource.accelerometer());
        if (s.gyroscope) all.add(SensorSource.gyroscope());
        if (s.location) all.add(new LocationSource());
        if (s.voice) all.add(new AudioSource());
        all.addAll(s.extra);
        boolean audio = false;
        for (Source q : all) audio |= q.audio() && !(q instanceof AudioSource && !AudioSource.allowed(this));
        File dir = folder(this);
        if (!dir.isDirectory() && !dir.mkdirs()) throw new Exception("The recordings folder could not be made.");
        String name = s.name != null ? s.name : new SimpleDateFormat("yyyy-MM-dd_HH-mm-ss", Locale.US).format(new Date());
        PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
        wake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, getPackageName() + ":recording");
        wake.acquire(37L * 3600 * 1000); // the WAV's own limit
        rec = new Recorder(dir, name, s.subject, Build.MANUFACTURER + " " + Build.MODEL + ", Android " + Build.VERSION.RELEASE, s.state, audio);
        for (Source q : all)
            try {
                q.open(this, rec);
                sources.add(q);
            } catch (Exception e) {
                note(q.name() + " is not recorded: " + e.getMessage() + ".");
            }
        if (sources.isEmpty()) throw new Exception("Nothing to record.");
        if (!rec.begin()) throw new Exception("The recording could not start."); // the report has the reason
        thread = new HandlerThread("recorder-sensors", android.os.Process.THREAD_PRIORITY_MORE_FAVORABLE);
        thread.start();
        Handler h = new Handler(thread.getLooper());
        int started = 0;
        for (Source q : sources)
            try {
                q.start(h);
                started++;
            } catch (Exception e) {
                note(q.name() + " is not recorded: " + e.getMessage() + ".");
            }
        if (started == 0) throw new Exception("Nothing could be recorded.");
        run = true;
        writer = new Thread(this::write, "recorder-writer");
        writer.start();
    }

    private void write() {
        while (run) {
            if (!rec.poll()) {
                main.post(this::finish);
                return;
            }
            try { Thread.sleep(100); } catch (InterruptedException e) { return; }
        }
    }

    private synchronized String now() {
        if (rec == null) return null;
        StringBuilder b = new StringBuilder(rec.report());
        for (Source q : sources) if (q.problem() != null) b.append("note\t").append(q.name()).append(": ").append(q.problem()).append(".\n");
        return b.toString();
    }

    private static void join(Thread t) {
        while (t != null && t.isAlive()) try { t.join(); } catch (InterruptedException e) { /* it ends by itself */ }
    }

    /* Main thread. Sources first, then the writer, so the last rows are in the file before it is closed. */
    private void finish() {
        if (live != this) return;
        boolean failed = false;
        for (Source q : sources) q.stop();
        if (thread != null) thread.quitSafely();
        join(thread);
        run = false;
        join(writer);
        synchronized (this) {
            if (rec != null) {
                failed = !rec.stop();
                last = now();
                rec.free();
                rec = null;
            }
        }
        live = null;
        if (wake != null && wake.isHeld()) wake.release();
        if (Build.VERSION.SDK_INT >= 24) stopForeground(STOP_FOREGROUND_REMOVE);
        if (failed) ((NotificationManager) getSystemService(NOTIFICATION_SERVICE)).notify(NOTE_FAILED, notification("Recording stopped: " + reason(last), false));
        stopSelf();
    }

    private static String reason(String report) {
        for (String l : report.split("\n")) if (l.startsWith("reason\t")) return l.substring(7);
        return "see the app.";
    }

    @Override public void onDestroy() {
        finish();
        super.onDestroy();
    }
}
