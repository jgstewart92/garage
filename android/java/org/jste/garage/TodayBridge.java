package org.jste.garage;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.webkit.JavascriptInterface;
import android.webkit.WebView;
import java.io.File;
import java.io.IOException;
import java.util.TimeZone;

/** The Today tab's way to the phone, as "GarageToday": the files in synced/ (alarms.txt, today.txt), the alarms, and what Android
 *  allows. Nothing here waits on a network. An answer that is a reason is a sentence, "" is success. */
final class TodayBridge {
    private static final int ASK = 70;   // RecordBridge asks with 60 to 62
    private static final String[] NAMES = { "alarms.txt", "today.txt" };
    private final Activity a;
    private final WebView view;

    TodayBridge(Activity a, WebView view) {
        this.a = a;
        this.view = view;
    }

    /** {now, alarms, bad, snoozed, present, today: {text} or {error} or null, off, exact} */
    @JavascriptInterface
    public String read() {
        long now = System.currentTimeMillis();
        StringBuilder b = new StringBuilder("{\"now\":").append(now);
        synchronized (Alarms.class) {
            File file = Alarms.file(a, "alarms.txt");
            String text = "", wrong = null;
            try {
                text = Alarms.read(file);
            } catch (IOException e) {
                wrong = "The alarm file cannot be read: " + e.getMessage() + ".";
            }
            String json = AlarmFile.parse(text).json(now, TimeZone.getDefault());
            b.append(',').append(json, 1, json.length() - 1).append(",\"snoozed\":").append(Alarms.snoozedJson(a))
                .append(",\"present\":").append(file.exists()).append(",\"alarmError\":").append(AlarmFile.quote(wrong));
            File today = Alarms.file(a, "today.txt");
            b.append(",\"today\":");
            try {
                b.append(today.exists() ? "{\"text\":" + AlarmFile.quote(Alarms.read(today)) + "}" : "null");
            } catch (IOException e) {
                b.append("{\"error\":").append(AlarmFile.quote("The today file cannot be read: " + e.getMessage() + ".")).append('}');
            }
        }
        return b.append(",\"off\":").append(AlarmFile.quote(Alarms.off(a))).append(",\"exact\":").append(Alarms.exact(a)).append('}').toString();
    }

    /** A file the person chose, as text, kept in synced/ under its own name (alarms.txt or today.txt). */
    @JavascriptInterface
    public String put(String name, String text) {
        if (!java.util.Arrays.asList(NAMES).contains(name)) return "Only alarms.txt and today.txt are kept here.";
        if (text.length() > AlarmFile.LIMIT) return "This file is larger than " + AlarmFile.LIMIT / 1024 + " KB, so it is not taken.";
        if (text.indexOf('\0') >= 0) return "This is not a text file, so it is not taken.";
        if (name.equals("alarms.txt")) {
            AlarmFile f = AlarmFile.parse(text);
            if (f.alarms.isEmpty() && !f.bad.isEmpty())
                return "No line of this file is an alarm, so it is not taken. Line " + f.bad.get(0).line + ": " + f.bad.get(0).why + ".";
        }
        synchronized (Alarms.class) {
            try {
                Alarms.write(Alarms.file(a, name), text);
            } catch (IOException e) {
                return "The file could not be kept: " + e.getMessage() + ".";
            }
            if (name.equals("alarms.txt")) Alarms.arm(a);
        }
        return "";
    }

    /** One line of the alarm file: n 0 adds `line`; else line n, which the page showed as `old`, becomes `line`, or goes when it is "". */
    @JavascriptInterface
    public String edit(int n, String old, String line) {
        synchronized (Alarms.class) {
            File file = Alarms.file(a, "alarms.txt");
            try {
                Alarms.write(file, AlarmFile.edit(Alarms.read(file), n, old, line));
            } catch (IllegalArgumentException e) {
                return "Not saved: " + e.getMessage() + ".";
            } catch (IOException e) {
                return "The alarm file could not be written: " + e.getMessage() + ".";
            }
            Alarms.arm(a);
        }
        return "";
    }

    /** True: notifications are allowed already, or Android has no question for them (before 13). False: Android asks now, and
     *  window.garageAlarmsAllowed(yes) has the answer. */
    @JavascriptInterface
    public boolean allow() {
        if (Build.VERSION.SDK_INT < 33 || a.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) return true;
        a.runOnUiThread(() -> a.requestPermissions(new String[] { Manifest.permission.POST_NOTIFICATIONS }, ASK));
        return false;
    }

    void answered(int code) {
        if (code != ASK) return;
        boolean yes = Build.VERSION.SDK_INT < 33 || a.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED;
        view.evaluateJavascript("window.garageAlarmsAllowed&&garageAlarmsAllowed(" + yes + ")", null);
    }

    /** Android's own page: "notifications" (this app's notifications) or "exact" (Alarms & reminders, Android 12 and later). */
    @JavascriptInterface
    public void settings(String which) {
        Uri me = Uri.parse("package:" + a.getPackageName());
        Intent i;
        if ("exact".equals(which) && Build.VERSION.SDK_INT >= 31) i = new Intent(Settings.ACTION_REQUEST_SCHEDULE_EXACT_ALARM, me);
        else if (Build.VERSION.SDK_INT >= 26) i = new Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, a.getPackageName());
        else i = new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, me);
        a.runOnUiThread(() -> a.startActivity(i));
    }
}
