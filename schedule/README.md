# Schedule

Schedule 0.3.1 is a calendar for a Linux desktop with the same garage as the Garage app: vehicles, service and its due dates, parts on the shelf, repair jobs, autocross events, setups and tires, and a receive-only CAN recorder. The calendar is a window of its own (C on SDL3). The garage is the same pages as Garage's, served on this computer by a small C program, `schedule-host`, and opened in a browser. The same garage builds for Windows 11 x64 and for Android, and the pages can be served as a web app. It needs SDL3, FreeType, Fontconfig and SQLite from the system; there is no other library.

## Build it

On Linux, with a C compiler that knows `-std=c23`, `make`, `pkg-config`, the development files of SDL3, FreeType, Fontconfig and SQLite, and Python 3:

    cd schedule
    make                 # schedule (the calendar) and schedule-host (the garage)
    make install         # into .local/bin in the home directory, the applications menu, and an empty events file

`./schedule` opens the calendar; `./schedule --garage` opens on Vehicles. `./schedule-host --assets web` serves the garage at `http://127.0.0.1:48739/`. The window code is the database viewer's (`../viewer`), and most of the pages in `web/` are links to the Garage app's (`../web`): there is one copy of each.

| Target | Command | Result |
| --- | --- | --- |
| Windows 11 x64 | `sh windows/build.sh` (the Android NDK's clang and Wine's Windows headers and import libraries) | `build/windows/Schedule-Windows11-x64.zip`: run `Install.cmd`, or `Schedule.exe` as it is |
| Android 7 or later | `ANDROID_HOME=... sh android/build.sh release` (build-tools 37.0.0, platform android-36, JDK 17) | `build/android/schedule.apk`, signed with a throwaway key made in `build/android-key/` |
| Web | `python3 pack.py web` | `build/web/Schedule-Web.zip`: put it on a static HTTPS site |
| macOS 13, iOS and iPadOS 16 or later | `python3 pack.py apple` makes `build/apple/Schedule-Apple-source.zip`; on a Mac with Xcode, `sh apple/build.sh macosx` (or `iphonesimulator`, `iphoneos`), and `sh apple/verify.sh` for its tests | see [apple/README.md](apple/README.md). It is not built or tested here, which has no Mac |

## Using it

The calendar: **D** days, **M** the month, Left and Right a day, Up and Down a week, PgUp and PgDn a month, **T** or Home today, **V** Vehicles, F1 or F12 the keys, Esc Esc closes. In Vehicles, Left and Right choose a vehicle, **N** enters a service quickly and Enter opens the full garage in the browser.

The garage: **Due**, then **Log work**, applies a service to a maintenance rule: its date, the odometer and the parts used. History, the next due date and the parts on the shelf change together, and a correction recalculates all three. A new odometer (a replaced dash) starts a new mileage segment. **Specifications** holds fluids, capacities, torques and part numbers with their source. **Jobs** holds the symptoms, checks, parts and progress of a longer repair. **Import vehicle CSV** reads a filled-in copy of `web/vehicle-template.csv`.

**Events** keeps autocross events and their runs (time, cones, DNF), **Tires** the tire sets and their heat cycles, and each event a setup sheet, as in the Garage app.

**Record CAN** listens on a SocketCAN interface (`can:can0`, Linux) or a serial adapter that already sends SLCAN text (Linux, Mac, Windows). It only receives. Set the adapter's speed and its listen-only mode with its own tools first. The frames go into the receiver's own SQLite database until you stop or the adapter goes away; closing the page does not stop it.

### Where the data is

| What | Where |
| --- | --- |
| The garage | `$XDG_DATA_HOME/schedule/garage.sqlite3`, or `.local/share/schedule/garage.sqlite3` in the home directory |
| The calendar's events | `$XDG_CONFIG_HOME/schedule/events.tsv`, or `.config/schedule/events.tsv` in the home directory |
| The pairing key | `garage.sqlite3.pair` beside the garage |
| The HTTPS relay's certificates | `$XDG_DATA_HOME/schedule/tls/` |

Garage settings saves and restores a JSON backup on every target, and a SQLite copy on the desktop.

### The events file

One event a line, four fields separated by single tabs: the date, `YYYY-MM-DD`; the time, `HH:MM` on a 24-hour clock, or empty for an all-day event; the title; and a source (optional; shown dimmed). Lines that start with `#` and blank lines are skipped. A line that does not fit is skipped and counted at the bottom of the window with the number of the first one. The file is read again within a second of a change. Other programs may append lines; nothing needs sorting.

    2027-03-01		Registration due	manual
    2027-03-04	14:30	Alignment	shop

### Sharing a garage

Each garage has a mode. **Independent** keeps it on the device. **Live** saves to a host on your network and shows what it has not yet confirmed. **Offline + sync** saves on the device and sends the changes when the host can be reached again. To share, turn sharing on in Garage settings on the host, then enter its address and the pairing key it shows on the other device. A change has an identifier of its own, so a repeated send or restore adds it once; two offline edits of one record are both kept, for you to choose.

To use the web app from another device over HTTPS: `python3 lan_tls.py --prepare ADDRESS` (the host's private address) makes a certificate authority and a certificate in the relay's folder. Trust the authority's `local-ca.pem` on that device, run `python3 lan_tls.py`, and open port 48741.

## Test it

    make check           # needs also Firefox; about 10 seconds on an x86-64 desktop
    sh can/check.sh      # the CAN receiver: a pseudo-terminal, and a virtual CAN device where user namespaces are allowed

`make check` prints `PASS` lines; it stops at the first failure. Lines that start with `caught` are faults planted on purpose that a test must find. `can/check.sh` exits 77 when it could not make the virtual CAN device.

| Test | What it checks |
| --- | --- |
| `test/schedule_test.c` | the calendar on a made-up events file: weekdays, all-day events first, bad lines counted, the file read again, short months |
| `test/mutants.sh` | five planted faults in the calendar, then the Garage app's autocross and logger checks (`../test/`) with theirs |
| `test/garage_screen_test.c` | the Vehicles window on a made-up garage |
| `test/garage_test.py` | `schedule-host` on a disposable garage: service, correction, stock, due dates, offline revisions, retries, restore, pairing |
| `test/https_test.py` | the HTTPS relay: a key is needed, host-only controls stay on the host |
| `can/check.sh` | the receiver: SLCAN through a pseudo-terminal (bad lines, a disconnect, an overrun, a backup, a forced crash), and each kind of SocketCAN frame on a virtual device |
| `web/test/browser_check.py`, `web/test/native_browser_check.py` | the whole garage in a fresh Firefox, against a made-up host and against `schedule-host` |
| `windows/check.py` | the Windows package under Wine |
| `android/test/run.sh` | the Android app in an emulator (API 30); see `android/test/README.md` |
| `apple/verify.sh`, `test/apple_web_fixture.py` | the Mac app and the iPhone and iPad simulators, on a Mac; the same steps of `apple/testflow.js` in Firefox on Linux |

These tests do not cover a real car's CAN bus, Windows 11 itself, a phone, or an Apple device.

## Known limits

- The Vehicles window's due list knows dates and miles; a rule counted only in runs, events or heat cycles shows there without a due date. The garage in the browser shows all of them.
- The logger reader in the pages needs a browser from Chromium 96, Safari 15 or Firefox 79 on.
- The host listens on 127.0.0.1 only, until sharing is turned on. The shared port then listens on every address and answers only with the pairing key.

## Changes

0.3.1:
- A black ground and every colour by its role; headings are yellow, and each state of what comes due has a mark beside it.
- Garage settings, Corner order: by axle or by side.
- On a narrow screen the tabs wrap, and a table too wide for the screen shows each row as a record.

## Licence

Mozilla Public License 2.0, in [../LICENSE](../LICENSE).
