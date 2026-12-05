package org.jste.recorder;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Bundle;
import android.os.Handler;

/** The phone's GPS receiver and nothing else: no network location, no Google Play services. */
public final class LocationSource implements Source, LocationListener {
    private LocationManager lm;
    private Recorder r;
    private int id;
    private volatile String problem;

    /** Apart from the receiver, so that a made-up source can write the same channels. */
    public static int channels(Recorder r) throws Exception {
        r.source("location");
        int id = r.channel("latitude", "deg", 1);
        r.channel("longitude", "deg", 1);
        r.channel("altitude", "m", 1);
        r.channel("speed", "m/s", 1);
        r.channel("bearing", "rad", 1);
        r.channel("accuracy", "m", 1);
        return id;
    }
    public static boolean allowed(Context c) {
        return c.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    @Override public String name() { return "Location"; }
    @Override public boolean audio() { return false; }
    @Override public void open(Context c, Recorder r) throws Exception {
        if (!allowed(c)) throw new Exception("precise location is not allowed");
        lm = (LocationManager) c.getSystemService(Context.LOCATION_SERVICE);
        if (!lm.getAllProviders().contains(LocationManager.GPS_PROVIDER)) throw new Exception("this phone has no GPS");
        this.r = r;
        id = channels(r);
    }
    @Override public void start(Handler h) throws Exception {
        try {
            lm.requestLocationUpdates(LocationManager.GPS_PROVIDER, 0, 0, this, h.getLooper());
        } catch (SecurityException e) {
            throw new Exception("precise location is not allowed");
        }
        if (!lm.isProviderEnabled(LocationManager.GPS_PROVIDER)) problem = "location is turned off in the phone's settings";
    }
    @Override public void stop() { if (lm != null) lm.removeUpdates(this); }
    @Override public String problem() { return problem; }
    @Override public void onLocationChanged(Location l) {
        r.push(id, l.getElapsedRealtimeNanos(), l.getLatitude(), l.getLongitude(),
               l.hasAltitude() ? l.getAltitude() : Double.NaN, l.hasSpeed() ? l.getSpeed() : Double.NaN,
               l.hasBearing() ? Math.toRadians(l.getBearing()) : Double.NaN, l.hasAccuracy() ? l.getAccuracy() : Double.NaN);
    }
    @Override public void onProviderDisabled(String p) { problem = "location is turned off in the phone's settings"; }
    @Override public void onProviderEnabled(String p) { problem = null; }
    @Override public void onStatusChanged(String p, int s, Bundle b) { } // abstract before API 30: without it those phones crash
}
