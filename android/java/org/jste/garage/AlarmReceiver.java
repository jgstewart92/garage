package org.jste.garage;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Not exported: only Android and this app reach it. An alarm's time, its Done and Snooze buttons; and Android's own news that the
 *  phone has started, its clock or time zone changed, this app was updated or exact alarms were allowed, each of which arms again. */
public final class AlarmReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context c, Intent i) {
        String what = String.valueOf(i.getAction());
        if (what.equals(Alarms.FIRE)) Alarms.ring(c, i.getLongExtra("at", 0));
        else if (what.equals(Alarms.DONE)) Alarms.done(c, i.getIntExtra("id", 0));
        else if (what.equals(Alarms.SNOOZE)) Alarms.snooze(c, i.getIntExtra("id", 0), i.getStringExtra("when"), i.getStringExtra("text"));
        else Alarms.arm(c);
    }
}
