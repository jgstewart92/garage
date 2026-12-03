package org.jste.recorder;

import android.content.Context;
import android.os.Handler;

/** Something that gives samples. A later CAN bus or tire-pressure source is one more of these. */
public interface Source {
    String name();
    /** True for the one source that gives audio. */
    boolean audio();
    /** Registers its channels, before the recording begins. Throws with a plain reason; the other sources go on. */
    void open(Context c, Recorder r) throws Exception;
    /** Begins to push, on the given handler's thread or its own. */
    void start(Handler h) throws Exception;
    /** Returns once nothing more will be pushed, apart from what is already queued on the handler. */
    void stop();
    /** What went wrong while recording, or null. */
    String problem();
}
