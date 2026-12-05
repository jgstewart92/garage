package org.jste.garage;

import android.Manifest;
import android.app.AlarmManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Build;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.TimeZone;

/** The alarms on this phone, with no network: the first of synced/alarms.txt and the snoozes is armed with Android's AlarmManager,
 *  and when it rings each alarm due then is a notification with Done and Snooze 10 min. setAlarmClock when Android allows exact
 *  alarms ("highly visible to users, the system never adjusts their delivery time"), else setWindow, 10 minutes wide. Armed again
 *  when the app opens, after a ring, and on the broadcasts AlarmReceiver takes (start, clock, time zone, update, permission). */
final class Alarms {
    static final String FIRE = "org.jste.garage.ALARM", DONE = "org.jste.garage.DONE", SNOOZE = "org.jste.garage.SNOOZE";
    private static final String CHANNEL = "alarms", TAG = "alarm";
    static final long SNOOZE_MS = 10 * 60 * 1000L;
    private static final long LATE_MS = 60 * 1000L, WINDOW_MS = 10 * 60 * 1000L;

    private Alarms() { }

    /* ---- the files: one folder of the app's own, whatever brings them there ---- */
    static File file(Context c, String name) { return new File(new File(c.getFilesDir(), "synced"), name); }

    static String read(File f) throws IOException {   // "" when there is none
        if (!f.exists()) return "";
        if (f.length() > 4L * AlarmFile.LIMIT) throw new IOException(f.getName() + " is larger than " + AlarmFile.LIMIT / 1024 + " KB");
        try (InputStream in = new FileInputStream(f)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] b = new byte[8192];
            for (int n; (n = in.read(b)) > 0; ) out.write(b, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    static void write(File f, String text) throws IOException {
        File part = new File(f.getPath() + ".new");
        f.getParentFile().mkdirs();
        try (OutputStream o = new FileOutputStream(part)) { o.write(text.getBytes(StandardCharsets.UTF_8)); }
        if (!part.renameTo(f)) throw new IOException("the file could not be kept");
    }

    static AlarmFile alarms(Context c) {
        try {
            return AlarmFile.parse(read(file(c, "alarms.txt")));
        } catch (IOException e) {
            return new AlarmFile();
        }
    }

    /* ---- what Android allows ---- */
    /** null when an alarm can show, else why not: "permission" (Android 13 and later: not allowed), "settings" (notifications turned off
     *  for the app), "channel" (its Alarms kind turned off) */
    static String off(Context c) {
        NotificationManager nm = c.getSystemService(NotificationManager.class);
        if (Build.VERSION.SDK_INT >= 33 && c.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) return "permission";
        if (!nm.areNotificationsEnabled()) return "settings";
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationChannel ch = nm.getNotificationChannel(CHANNEL);
            if (ch != null && ch.getImportance() == NotificationManager.IMPORTANCE_NONE) return "channel";
        }
        return null;
    }

    static boolean exact(Context c) { return Build.VERSION.SDK_INT < 31 || c.getSystemService(AlarmManager.class).canScheduleExactAlarms(); }

    /* ---- snoozes: "at TAB id TAB when TAB text" lines, kept until they ring or their alarm is gone ---- */
    private static SharedPreferences prefs(Context c) { return c.getSharedPreferences("alarms", Context.MODE_PRIVATE); }

    private static List<String[]> snoozes(Context c) {
        List<String[]> out = new ArrayList<>();
        for (String s : prefs(c).getString("snoozed", "").split("\n")) {
            String[] f = s.split("\t", 4);
            if (f.length == 4) out.add(f);
        }
        return out;
    }

    private static void keep(Context c, List<String[]> all) {
        StringBuilder b = new StringBuilder();
        for (String[] f : all) b.append(f[0]).append('\t').append(f[1]).append('\t').append(f[2]).append('\t').append(f[3]).append('\n');
        prefs(c).edit().putString("snoozed", b.toString()).commit();
    }

    static String snoozedJson(Context c) {
        StringBuilder b = new StringBuilder("[");
        for (String[] f : snoozes(c)) b.append(b.length() > 1 ? "," : "").append("{\"at\":").append(f[0]).append(",\"when\":").append(AlarmFile.quote(f[2]))
            .append(",\"text\":").append(AlarmFile.quote(f[3])).append('}');
        return b.append(']').toString();
    }

    /* ---- arming ---- */
    private static PendingIntent fire(Context c, long at) {
        Intent i = new Intent(c, AlarmReceiver.class).setAction(FIRE).putExtra("at", at);
        return PendingIntent.getBroadcast(c, 1, i, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    private static PendingIntent open(Context c) {
        Intent i = new Intent(c, MainActivity.class).setFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        return PendingIntent.getActivity(c, 0, i, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    /** Arms the first alarm or snooze still to ring: after now, less a minute, and after the last one that rang. */
    static synchronized void arm(Context c) {
        AlarmFile f = alarms(c);
        TimeZone zone = TimeZone.getDefault();
        long now = System.currentTimeMillis(), at = f.first(Math.max(now - LATE_MS, prefs(c).getLong("handled", 0)), zone);
        Set<Integer> on = new HashSet<>();
        for (AlarmFile.Alarm a : f.alarms) if (a.on) on.add(a.id());
        List<String[]> kept = new ArrayList<>();
        for (String[] s : snoozes(c)) {
            if (!on.contains(Integer.valueOf(s[1]))) continue;   // its alarm was removed or turned off
            kept.add(s);
            long t = Long.parseLong(s[0]);
            if (at < 0 || t < at) at = t;
        }
        keep(c, kept);
        channel(c);
        AlarmManager am = c.getSystemService(AlarmManager.class);
        PendingIntent pi = fire(c, at);
        if (at < 0) am.cancel(pi);
        else if (exact(c)) am.setAlarmClock(new AlarmManager.AlarmClockInfo(at, open(c)), pi);
        else am.setWindow(AlarmManager.RTC_WAKEUP, at, WINDOW_MS, pi);
    }

    /** The armed time `at` has come: each alarm due then, and each snooze due by now, is shown; then the next is armed. */
    static synchronized void ring(Context c, long at) {
        long now = System.currentTimeMillis();
        TimeZone zone = TimeZone.getDefault();
        if (at > prefs(c).getLong("handled", 0)) {
            for (AlarmFile.Alarm a : alarms(c).alarms) if (AlarmFile.due(a, at, zone)) show(c, a.id(), a.at(), a.text, a.at());
            prefs(c).edit().putLong("handled", at).commit();
        }
        List<String[]> later = new ArrayList<>();
        for (String[] s : snoozes(c)) {
            if (Long.parseLong(s[0]) <= now) show(c, Integer.parseInt(s[1]), s[2], s[3], s[2] + ", snoozed");
            else later.add(s);
        }
        keep(c, later);
        arm(c);
    }

    static synchronized void done(Context c, int id) {
        c.getSystemService(NotificationManager.class).cancel(TAG, id);
    }

    static synchronized void snooze(Context c, int id, String when, String text) {
        done(c, id);
        List<String[]> all = snoozes(c);
        all.add(new String[] { String.valueOf(System.currentTimeMillis() + SNOOZE_MS), String.valueOf(id), when, text });
        keep(c, all);
        arm(c);
    }

    /* ---- the notification ---- */
    private static void channel(Context c) {
        if (Build.VERSION.SDK_INT < 26) return;
        NotificationChannel ch = new NotificationChannel(CHANNEL, "Alarms", NotificationManager.IMPORTANCE_HIGH);
        ch.setDescription("The alarms of your alarm file, at their times");
        ch.enableVibration(true);
        c.getSystemService(NotificationManager.class).createNotificationChannel(ch);
    }

    private static PendingIntent action(Context c, String what, int id, String when, String text) {
        Intent i = new Intent(c, AlarmReceiver.class).setAction(what).putExtra("id", id).putExtra("when", when).putExtra("text", text);
        return PendingIntent.getBroadcast(c, id, i, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    private static void show(Context c, int id, String when, String text, String line) {
        channel(c);
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(c, CHANNEL) : new Notification.Builder(c);
        b.setSmallIcon(android.R.drawable.ic_lock_idle_alarm).setContentTitle(text).setContentText(line).setCategory(Notification.CATEGORY_ALARM)
            .setShowWhen(true).setWhen(System.currentTimeMillis()).setAutoCancel(true).setContentIntent(open(c))
            .addAction(new Notification.Action.Builder(null, "Done", action(c, DONE, id, when, text)).build())
            .addAction(new Notification.Action.Builder(null, "Snooze 10 min", action(c, SNOOZE, id, when, text)).build());
        if (Build.VERSION.SDK_INT < 26) b.setPriority(Notification.PRIORITY_HIGH).setDefaults(Notification.DEFAULT_SOUND | Notification.DEFAULT_LIGHTS);
        c.getSystemService(NotificationManager.class).notify(TAG, id, b.build());
    }
}
