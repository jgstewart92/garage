# What the app holds and what it can reach

This is about the Android app. [apple/README.md](apple/README.md) says the same for the iPhone, iPad and Mac version. Schedule, the calendar app in `schedule/`, can use the network, and is not part of the Garage APK: see [Schedule](#schedule) at the end.

## Permissions

Eleven: nine for the recorder, two for the alarms, and no internet permission. They are written once, in `android/AndroidManifest.xml`.

| Permission | Why it is there, and when it is used |
| --- | --- |
| `RECORD_AUDIO` | asked for when you turn the Voice switch on; the microphone is open only while a recording with that switch on runs |
| `ACCESS_FINE_LOCATION`, `ACCESS_COARSE_LOCATION` | asked for when you turn the Location switch on; the phone's own GPS receiver, only while such a recording runs. Android wants both named in one question. "Approximate" counts as no |
| `POST_NOTIFICATIONS` | asked for when you turn the Notification switch on (Android 13 and later have it); the notification shows a Stop button. Recording works without it. Asked for too when you make your first alarm: without it an alarm cannot show, and the Today tab says so |
| `SCHEDULE_EXACT_ALARM` | Android 12 and later: an alarm rings at its minute (setAlarmClock). Android 14 and later do not give it to a new install; without it the Today tab says alarms may come up to 10 minutes late and leads to Android's Alarms & reminders page. Google Play keeps `USE_EXACT_ALARM` for alarm, timer and calendar apps, so Garage does not ask for that one |
| `RECEIVE_BOOT_COMPLETED` | Android gives it without a question; after the phone starts, the next alarm is set again |
| `WAKE_LOCK`, `FOREGROUND_SERVICE`, `FOREGROUND_SERVICE_MICROPHONE`, `FOREGROUND_SERVICE_LOCATION`, `FOREGROUND_SERVICE_SPECIAL_USE` | Android gives these without a question; they keep a recording going with the screen off. There is no location outside a recording |

The motion sensors need no permission. If you refuse one, its switch stays off, and the other switches and the rest of the app work. A permission taken back, or given only once, turns its switch off.

Without `android.permission.INTERNET` Android does not let the app's processes open a network connection, whatever code is inside them. That includes the engine that draws the garage screen (Android's WebView), which runs its network code under this app's identity.

The only part other apps can start is the launcher screen (`MainActivity`). The viewer (`ViewerActivity`), the recording service (`RecorderService`), the share provider (`RecordingProvider`) and the alarms' receiver (`AlarmReceiver`) are not exported. The provider hands out one recording's files, to read, to the app you pick in the share sheet, and to no other. The receiver takes an alarm's time and its Done and Snooze buttons from Android on this app's behalf, and Android's own news that the phone started, its clock or time zone changed, the app was updated or exact alarms were allowed; no other app can send it anything.

## Where the data is

All in the app's private folder, `/data/data/org.jste.garage/`. Other apps cannot read it. It is encrypted as far as the phone encrypts its storage; the app adds no encryption of its own.

| What | Where |
| --- | --- |
| The garage: one row for each saved change | `databases/garage.sqlite3`, tables `operations` and `meta` |
| The garage screen's own copy, the scale choice, unfinished forms | `app_webview/` |
| Recordings: a log, the sound and a short report each | `files/recordings/` |
| The open garage as readable tables, made again each time you open them | `files/tables/` |
| Copies of databases you chose, read only | `files/db/` |
| The viewer's list of files | `files/dbview/databases` |
| The alarm file and the today file, as plain text, whatever brought them | `files/synced/alarms.txt`, `files/synced/today.txt` |
| The alarms' own state: snoozes, and the last alarm that rang | `shared_prefs/alarms.xml` |

"Create another garage" and "Open the garage in the backup" can make a second garage. That one lives only in the garage screen's copy and not in `garage.sqlite3`. The database viewer shows its tables when it is the garage you have open, and its backup is complete.

A change never erases the one before it: an edited or replaced record is a new row, and the older rows stay in the file and in backups until the app's data is cleared. Think of that before you give a backup away.

A recording stays in the app's private folder until you share it or delete it. Putting one on a run copies its log into the garage, so a backup has it. The sound is never copied anywhere. A log of up to 4 MB (about 6 minutes of acceleration, 3 with rotation) is copied as it is. A longer one is copied thinned: motion as means over a short step that the log names, every voice marker, every loss and every GPS fix (one a second; fewer in a recording of over 8 hours) as it was. The recording itself keeps every sample.

Uninstalling the app, or Clear data in Android's settings, deletes all of it. Make a backup first.

## What leaves the app

Only what you send: a backup, a run export, a CAN log or a blank CSV template, each through Android's own save screen, and a recording through Android's share sheet. An alarm's text shows in its notification, on the lock screen too if Android's settings allow it. A run export of a recording carries its positions if Location was on. If you choose a place there that belongs to a cloud service, that service gets the file. In the viewer, Copy puts the chosen cells on the phone's clipboard. Text you select can be passed on from Android's own selection menu. The keyboard is an app of its own.

Android's backup to the cloud and its transfer to a new phone are both refused: `allowBackup` is false, and the rules in `android/res/xml/` exclude every kind of data.

## Files that come in

A file you choose is read through Android's picker. A database is copied into `files/db`, SQLite reads the whole copy, and a file that is damaged or is not a database is refused with the reason. Files in the viewer removes the copies. An alarm file or a today file is copied into `files/synced` as text (up to 64 KB; an alarm file none of whose lines is an alarm is refused). The app never sees the rest of your storage. A device without a file picker gets a message that says so.

A hostile file is the one way for somebody else's data to reach this code. Logger files are read by `logger/vbo2dlog.c` inside WebAssembly, which reaches only its own memory. Databases are read by SQLite in a process of its own, opened read only, without loadable extensions. The guide's and the garage's text is put on the screen as text, never as HTML.

## Network code that is inside and cannot connect

`test/apk_check.py` lists every piece and fails on one it does not know.

| Code | Why it is there | Why it cannot connect |
| --- | --- | --- |
| Android's WebView (`android.webkit`) | draws the garage screen | no INTERNET permission; network loads are blocked (`setBlockNetworkLoads`); any address but the app's own pages gets a 404. The address `https://schedule.local/` in `GarageActivity.java` is only the name under which the app hands the WebView its own files |
| `fetch` in `web/store.js` | Schedule (`schedule/`), which shares this page, shares a garage between computers with it | no button leads to it here; the WebView refuses it |
| `fetch` in `web/app.js` | restores a SQLite file on a desktop | not used on a phone; refused the same way |
| `serviceWorker` in `web/app.js` | a browser's offline copy | skipped in this app |
| Bluetooth and USB classes in SDL's Java | game controllers | Bluetooth permissions are missing; the viewer opens no controller |
| SDL's "open this web address" call | a general part of SDL | never called |
| `android.location` and `AudioRecord` in the recorder | its GPS and microphone sources | not network calls; used only with their switches on |
| `dlopen`, `syscall` in `libSDL3.so` | open Android's graphics libraries; read a thread's number | not network calls |

No native library in the APK calls `socket` or `connect`, or starts a program.

Camera and contacts: no permission, no use. SDL, which draws the viewer, contains sound recording and camera code that is never called.

## Check it yourself

With the Android SDK's build-tools in `$T` (`$ANDROID_HOME/build-tools/37.0.0`), on the APK you have:

    $T/aapt2 dump permissions garage.apk                                    # the nine, and no INTERNET
    $T/aapt2 dump xmltree --file AndroidManifest.xml garage.apk             # exported, allowBackup, usesCleartextTraffic
    $T/apksigner verify --print-certs garage.apk                            # who signed it
    $T/dexdump -d garage.apk | grep -oE 'L(java/net|android/net)/[A-Za-z/$]*;' | sort | uniq -c    # Java's network classes: only Uri
    unzip garage.apk -d x && nm -D --undefined-only x/lib/arm64-v8a/*.so | grep -wE 'socket|connect|getaddrinfo|popen|system'    # nothing
    ls x/assets/web                                                         # the pages, readable as they are

On the phone: Settings, Apps, Garage, Permissions shows what is allowed; on most phones "All permissions" in its menu shows the full list. Through `adb`:

    adb shell dumpsys package org.jste.garage | grep permission             # what Android granted

To know that the APK you have comes from the source you read, build it and compare them: "Compare a published APK with your build" in [README.md](README.md). The whole path from the source to the APK is `build.sh`, `web/build-web.py`, `web/downlevel.py` and `android/pack.py`.

Where to start reading:

| Question | File |
| --- | --- |
| What can start, and with which permissions? | `android/AndroidManifest.xml` |
| What may the pages ask the phone to do? | the methods marked `@JavascriptInterface` in `android/java/org/jste/schedule/GarageActivity.java`, `android/java/org/jste/garage/MainActivity.java` and `RecordBridge.java` |
| When is the microphone or the GPS open? | `recorder/java/org/jste/recorder/RecorderService.java`, `AudioSource.java`, `LocationSource.java` |
| How is a permission asked for? | `allow` in `RecordBridge.java`, `flip` in `web/record.js` |
| What is saved, and how? | `web/store.js`, `GarageActivity.java` |
| What happens to a file I choose? | `take` in `ViewerActivity.java`, `logger/vbo2dlog.c` |

## Schedule

Schedule is a separate program with its own package name, `org.jste.schedule`; the Garage APK holds none of it. Unlike Garage it can use the network, only as follows. The code that listens is `schedule/server.c` (all of it in `schedule_serve`) and `schedule/lan_tls.py`.

| What | When | Who can reach it |
| --- | --- | --- |
| `schedule-host` on 127.0.0.1, port 48739 (`--port`) | while it runs; the calendar starts it when you open the full garage | this computer only. It answers only requests addressed to `localhost` or `127.0.0.1` with its port, and refuses data requests made by a page of any other site |
| `schedule-host`'s shared port, the next one (48740) | only after you turn sharing on in Garage settings; the choice is saved and holds at the next start until you turn it off | every IPv4 address of the computer. Pages without a key; every data request needs the 64-digit pairing key, kept in `garage.sqlite3.pair` beside the garage. Turning sharing on or off and reading a SQLite file are refused there |
| `lan_tls.py` on port 48741, TLS | only while you run it | addresses of private networks (other addresses are dropped unanswered). It forwards to the shared port on 127.0.0.1 and holds no data. `--prepare` runs `openssl` on this computer and contacts nobody |

What connects out:

- The pages (`web/store.js`), in the modes **Live** and **Offline + sync**, to the host address you enter, with its pairing key. In **Independent**, the default, nothing.
- On Linux, when you open the full garage, the calendar connects to 127.0.0.1, port 48739, to ask whether its `schedule-host` runs (`server_ready` in `schedule/garage_screen.c`), starts the installed one if not, and opens your browser at `http://127.0.0.1:48739/`. On Windows `Schedule.exe` opens the browser the same way (`ShellExecuteW` in `schedule/windows/launcher.c`).
- Nothing else in Schedule's C connects anywhere: that `connect` is the only one, and `schedule-host` has none.

The CAN receiver (`schedule/can/capture.c`) opens a SocketCAN socket to read frames and a datagram socket only to ask the system which interfaces are CAN; serial adapters are set to the chosen speed and read. It sends nothing on the bus.

Schedule's Android app (`schedule/android/AndroidManifest.xml`) has the `INTERNET` permission and allows unencrypted HTTP, so that its pages can reach a host on your own network in Live or Offline + sync; it asks for nothing else. Its own pages come from inside the app under the name `https://schedule.local/`, as in Garage, and Android's backup is refused (`allowBackup` is false).

Schedule's Apple app (`schedule/apple/Schedule.m`) runs the same `schedule-host` code inside itself, on 127.0.0.1 port 48743, and shows its pages from there; sharing turns on the shared port as above. Its `Info.plist` (written by `schedule/apple/build.sh`) asks for the local network (`NSLocalNetworkUsageDescription`) and lets the pages load from local addresses and over plain HTTP (`NSAllowsLocalNetworking`, `NSAllowsArbitraryLoadsInWebContent`), for a host on your own network.

In a browser, the web app keeps its garage in the browser's storage (IndexedDB) and, on `localhost` or HTTPS, an offline copy of its files (`schedule/web/sw.js`).

If you find something that this page leaves out or gets wrong, please open an issue.
