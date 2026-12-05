package org.jste.recorder;

import java.io.File;
import java.util.TimeZone;

/** One recording: recorder.c. Times are SystemClock.elapsedRealtimeNanos. push, audio and poll may come from any thread. */
public final class Recorder {
    static { System.loadLibrary("recorder"); }

    private long h;

    public Recorder(File dir, String name, String subject, String source, String state, boolean audio) throws Exception {
        long now = System.currentTimeMillis();
        String[] err = {null};
        h = open(dir.getPath(), name, subject, source, state, now, TimeZone.getDefault().getOffset(now) / 60000, audio, err);
        if (h == 0) throw new Exception(err[0]);
    }

    /** The channels made after this belong to the source NAME, the word the state names it by (acceleration, location);
     *  one that puts no sample in the file is said so in the log's head when it stops. */
    public void source(String name) throws Exception {
        if (source(h, name) < 0) throw new Exception("The source name " + name + " was refused.");
    }
    /** SI unit; rate 0 when irregular. Channels that arrive together are registered one after the other. */
    public int channel(String name, String unit, double rateHz) throws Exception {
        int id = channel(h, name, unit, rateHz);
        if (id < 0) throw new Exception("The channel " + name + " [" + unit + "] was refused.");
        return id;
    }
    public boolean begin() { return begin(h) == 0; }
    /** v[0] to channel id, v[1] to id + 1 and so on, as one row; NaN is no sample. */
    public void push(int id, long ns, double... v) { push(h, id, ns, v); }
    public void audio(long pos, long readNs, long tsFrame, long tsNs, short[] pcm, int n) { audio(h, pos, readNs, tsFrame, tsNs, pcm, n); }
    boolean poll() { return poll(h) == 0; }
    boolean stop() { return stop(h) == 0; }
    /** Lines of "key TAB value", then one line a channel; state and reason come first. */
    public String report() { return report(h); }
    /** Only after every source has stopped. */
    void free() { free(h); h = 0; }

    private static native long open(String dir, String name, String subject, String source, String state, long wallMs, int utcOffsetMin, boolean audio, String[] err);
    private static native int source(long h, String name);
    private static native int channel(long h, String name, String unit, double rate);
    private static native int begin(long h);
    private static native int push(long h, int id, long ns, double[] v);
    private static native int audio(long h, long pos, long readNs, long tsFrame, long tsNs, short[] pcm, int n);
    private static native int poll(long h);
    private static native int stop(long h);
    private static native void free(long h);
    private static native String report(long h);
}
