package org.jste.garage;

import android.content.Context;
import android.webkit.WebView;
import org.jste.recorder.AudioSource;
import org.jste.recorder.LocationSource;
import org.jste.recorder.RecorderService;

/** What the three switches record. A class of its own, so that a test build can put made-up sources in its place. */
final class Sources {
    private Sources() { }
    static boolean allowed(Context c, String what) { return "voice".equals(what) ? AudioSource.allowed(c) : LocationSource.allowed(c); }
    static void put(RecorderService.Session s, boolean motion, boolean location, boolean voice) {
        s.accelerometer = s.gyroscope = motion;
        s.location = location;
        s.voice = voice;
    }
    static void test(WebView view) { }
}
