package org.jste.garage;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;

/** The app's own RecordingLog and RecordingFiles at a command line, for recording_check.py. */
public final class RecordingTest {
    public static void main(String[] a) throws Exception {
        String live = a.length > 3 && !a[a.length - 1].isEmpty() ? a[a.length - 1] : null;
        try {
            if (a[0].equals("read")) {
                RecordingLog r = RecordingLog.read(new File(a[1]), RecordingLog.LIMIT);
                Files.write(new File(a[2]).toPath(), r.text);
                System.out.println(r.json());
            } else if (a[0].equals("list")) System.out.println(RecordingFiles.list(new File(a[1]), a.length > 2 && !a[2].isEmpty() ? a[2] : null));
            else if (a[0].equals("rename")) { RecordingFiles.rename(new File(a[1]), a[2], a[3], a.length > 4 ? live : null); System.out.println("ok"); }
            else if (a[0].equals("remove")) { RecordingFiles.remove(new File(a[1]), a[2], live); System.out.println("ok"); }
        } catch (IOException e) {
            System.out.println("refused: " + e.getMessage());
        }
    }
}
