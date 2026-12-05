package org.jste.recorder;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Handler;
import android.os.SystemClock;

/** The accelerometer (m/s^2, gravity included) or the gyroscope (rad/s), in the phone's own axes. */
public final class SensorSource implements Source, SensorEventListener {
    static final int HZ = 200; // the fastest Android 12 gives without a further permission
    private final int type;
    private final String name, unit;
    private SensorManager sm;
    private Sensor sensor;
    private Recorder r;
    private int id;
    private long offset;
    private boolean first = true;

    private SensorSource(int type, String name, String unit) { this.type = type; this.name = name; this.unit = unit; }
    public static SensorSource accelerometer() { return new SensorSource(Sensor.TYPE_ACCELEROMETER, "acceleration", "m/s^2"); }
    public static SensorSource gyroscope() { return new SensorSource(Sensor.TYPE_GYROSCOPE, "rotation", "rad/s"); }

    @Override public String name() { return type == Sensor.TYPE_ACCELEROMETER ? "Accelerometer" : "Gyroscope"; }
    @Override public boolean audio() { return false; }
    @Override public void open(Context c, Recorder r) throws Exception {
        sm = (SensorManager) c.getSystemService(Context.SENSOR_SERVICE);
        sensor = sm.getDefaultSensor(type);
        if (sensor == null) throw new Exception("this phone has none");
        this.r = r;
        r.source(name);
        id = r.channel(name + "_x", unit, HZ);
        r.channel(name + "_y", unit, HZ);
        r.channel(name + "_z", unit, HZ);
    }
    @Override public void start(Handler h) throws Exception {
        if (!sm.registerListener(this, sensor, 1000000 / HZ, 0, h)) throw new Exception("it would not start");
    }
    @Override public void stop() { if (sm != null) sm.unregisterListener(this); }
    @Override public String problem() { return null; }
    @Override public void onAccuracyChanged(Sensor s, int a) { }
    @Override public void onSensorChanged(SensorEvent e) {
        if (first) { // some phones stamp with the clock that stops in sleep; the recording holds the phone awake, so one offset serves
            first = false;
            long now = SystemClock.elapsedRealtimeNanos(), up = System.nanoTime();
            if (Math.abs(up - e.timestamp) < Math.abs(now - e.timestamp)) offset = now - up;
        }
        r.push(id, e.timestamp + offset, e.values[0], e.values[1], e.values[2]);
    }
}
