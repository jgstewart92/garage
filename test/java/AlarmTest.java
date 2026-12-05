package org.jste.garage;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.TimeZone;

/** test/alarm_check.py's way into AlarmFile on this computer:
 *    json FILE NOW ZONE         what the Today tab is given
 *    next FILE AFTER ZONE       each alarm's line and its next time (ms; -1: never)
 *    first FILE FROM ZONE       the time to arm (ms; -1: none)
 *    due FILE T ZONE            the lines of the alarms that ring at T
 *    edit FILE N OLD LINE       the file after the edit, or "refused: " and the reason */
public final class AlarmTest {
    public static void main(String[] a) throws Exception {
        String text = new String(Files.readAllBytes(Paths.get(a[1])), StandardCharsets.UTF_8);
        if (a[0].equals("edit")) {
            try {
                System.out.print(AlarmFile.edit(text, Integer.parseInt(a[2]), a[3], a[4]));
            } catch (IllegalArgumentException e) {
                System.out.print("refused: " + e.getMessage());
            }
            return;
        }
        AlarmFile f = AlarmFile.parse(text);
        long t = Long.parseLong(a[2]);
        TimeZone zone = TimeZone.getTimeZone(a[3]);
        StringBuilder b = new StringBuilder();
        if (a[0].equals("json")) b.append(f.json(t, zone));
        if (a[0].equals("first")) b.append(f.first(t, zone));
        for (AlarmFile.Alarm x : f.alarms) {
            if (a[0].equals("next")) b.append(x.line).append('\t').append(AlarmFile.next(x, t, zone)).append('\n');
            if (a[0].equals("due") && AlarmFile.due(x, t, zone)) b.append(x.line).append('\n');
        }
        System.out.print(b);
    }
}
