package org.jste.recorder;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.AudioTimestamp;
import android.media.MediaRecorder;
import android.os.Handler;
import android.os.Process;
import android.os.SystemClock;

/** The microphone: 16 kHz mono, each buffer with its own capture time. */
public final class AudioSource implements Source {
    static final int HZ = 16000, BUFFER = 320;
    private AudioRecord rec;
    private Recorder r;
    private Thread thread;
    private volatile boolean run;
    private volatile String problem;

    public static boolean allowed(Context c) {
        return c.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
    }

    @Override public String name() { return "Voice"; }
    @Override public boolean audio() { return true; }
    @Override public void open(Context c, Recorder r) throws Exception {
        if (!allowed(c)) throw new Exception("the microphone is not allowed");
        this.r = r;
        int min = AudioRecord.getMinBufferSize(HZ, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        if (min <= 0) throw new Exception("this phone's microphone does not give 16 kHz");
        // VOICE_RECOGNITION: the source Android asks makers to leave without automatic gain. 2 s of buffer rides out a slow disk.
        try {
            rec = new AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, HZ, AudioFormat.CHANNEL_IN_MONO,
                                  AudioFormat.ENCODING_PCM_16BIT, Math.max(min, 2 * 2 * HZ));
        } catch (SecurityException | IllegalArgumentException e) {
            throw new Exception("the microphone would not open");
        }
        if (rec.getState() != AudioRecord.STATE_INITIALIZED) {
            rec.release();
            rec = null;
            throw new Exception("the microphone would not open");
        }
    }
    @Override public void start(Handler h) throws Exception {
        try { rec.startRecording(); } catch (IllegalStateException e) { throw new Exception("the microphone would not start"); }
        if (rec.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING) throw new Exception("the microphone is in use");
        run = true;
        thread = new Thread(this::loop, "recorder-audio");
        thread.start();
    }
    private void loop() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
        short[] pcm = new short[BUFFER];
        AudioTimestamp ts = new AudioTimestamp();
        long pos = 0;
        while (run) {
            int n = rec.read(pcm, 0, BUFFER);
            long now = SystemClock.elapsedRealtimeNanos();
            if (n < 0) {
                if (run) problem = "the microphone stopped (" + n + ")";
                return;
            }
            if (n == 0) continue;
            boolean have = rec.getTimestamp(ts, AudioTimestamp.TIMEBASE_BOOTTIME) == AudioRecord.SUCCESS;
            r.audio(pos, now, have ? ts.framePosition : 0, have ? ts.nanoTime : 0, pcm, n);
            pos += n;
        }
    }
    @Override public void stop() {
        run = false;
        if (rec == null) return;
        try { rec.stop(); } catch (IllegalStateException e) { /* never started */ }
        if (thread != null) {
            boolean interrupted = false;
            while (thread.isAlive()) try { thread.join(); } catch (InterruptedException e) { interrupted = true; }
            if (interrupted) Thread.currentThread().interrupt();
        }
        rec.release();
        rec = null;
    }
    @Override public String problem() { return problem; }
}
