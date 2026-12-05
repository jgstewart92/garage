# Garage

Garage 0.3.3 is a free Android app for a racing mechanic or a driver who works on the car: vehicles, events, runs, setup sheets, tires, parts and maintenance; a recorder for motion, location and voice; a guide to the work; and a viewer for SQLite databases. It opens on Today: the day's alarms, and a note of the day that you bring in as a text file. Everything stays on the phone: the app has no internet permission. This repository is all of its source, so that you can read what it does, build it, and compare your build with a published one. There is also a smaller version for iPhone, iPad and Mac that you build and sign yourself. The repository also holds Schedule, a calendar for the Linux desktop with the same garage, in `schedule/`.

**The guide inside the app is a draft, not finished**: short notes, and numbers that are marked SOURCED and name their source. Numbers without a confirmed source, and estimates of our own, are left out. The service manual of your car's maker and the rule book of your event come first.

- [INSPECT.md](INSPECT.md): where your data is, each permission and why it is there, the network-capable code inside the libraries, and how to check all of it yourself.
- [THIRD-PARTY.md](THIRD-PARTY.md): what others wrote, where it came from, and its licences.
- [apple/README.md](apple/README.md): the iPhone, iPad and Mac version.
- [schedule/README.md](schedule/README.md): Schedule, the calendar.

## What is in it

- **Today.** The first tab, and the one the app opens on. Today's alarms in time order, the next one first; past ones greyed. Below them the today file, a short note of the day, with its age ("updated 14 min ago"; older than an hour it is greyed and says old). Both are plain text files in the app's own folder `synced/`: `alarms.txt` and `today.txt`. Import alarm file and Import today file copy one in through Android's file picker. Nothing on this tab needs a network.
- **Alarms.** One alarm a line in `alarms.txt`: `HH:MM  REPEAT  TEXT`, where REPEAT is `once YYYY-MM-DD`, `daily`, `weekdays`, or days such as `mon,wed,fri`. A line that starts with `#` is a note, and `#` before an alarm turns it off. Add, change, turn off and remove them on the tab, or edit the file elsewhere and import it; a line that is not an alarm is shown with its reason. At its time an alarm is a notification with its text and two buttons, Done and Snooze 10 min, made by Android with no network. Alarms are set again after the phone restarts, after its clock or time zone changes, and each time the app opens (Android forgets an app's alarms when it is force stopped).
- **The garage.** Add a vehicle, log an event and its runs (time, cones, DNF), and keep a setup sheet for each event. Tire sets count their heat cycles. Maintenance comes due by date, miles, runs, events or heat cycles. GPS logger files (VBO, CSV) and raw CAN logs come in through Android's file picker.
- **Record.** One large button, and a switch each for motion (acceleration and rotation), location (the phone's GPS) and voice, all off until you turn them on. Voice records the sound and marks each moment somebody starts to speak after a silence. It hears loudness, not words: an engine or a door can make a marker too. It keeps recording with the screen off. Afterward, put the recording on a run. Where you record people, the law may ask for their consent.
- **Scale.** RC (under 50 lb), Human scale (50 to 800 lb), Full size (over 800 lb) or All. The choice filters the vehicle list by weight and the guide by topic.
- **The guide.** Pages by topic, a search, and a **How to measure** link beside each field of a setup sheet.
- **Licences.** Garage settings, Licences: the app's own licence and those of everything it has from others, readable offline.
- **Databases.** Shows the open garage as tables, or a SQLite file you choose. Every file is opened read only.

Android 7 or later, with a web engine (Android System WebView or Chrome) of version 86 or newer; an older one is told so. There is no account, no advertisement and no tracking.

## Build it

On an x86-64 Linux computer, with these tools and versions. Other versions may build it too, but give other bytes.

| Tool | Version | Found by |
| --- | --- | --- |
| Android SDK build-tools | 37.0.0 | `ANDROID_HOME` |
| Android SDK platform | android-36 | `ANDROID_HOME` |
| Android NDK | 30.0.16248370 | `ANDROID_HOME/ndk/30.0.16248370`, or `ANDROID_NDK_HOME` |
| JDK | 17 (Eclipse Temurin 17.0.20.1+1) | `JAVA_HOME`, or the `PATH` |
| CMake, Ninja, Python 3 | CMake 3.16 or later, Python 3.9 or later | the `PATH` |

    export ANDROID_HOME=/path/to/android-sdk JAVA_HOME=/path/to/jdk-17
    sh build.sh          # build/garage-unsigned.apk
    sh build.sh sign     # also build/garage.apk, signed with a throwaway key made in build/

The folder's path must have no space in it. The build downloads nothing and reads nothing outside this folder but those tools. It takes a few minutes, most of it for SDL.

To put your own build on your own phone: `adb install build/garage.apk`. Android keeps apps with different signatures apart, so it does not install over a published one. Make a backup in the app and uninstall that one first; restore the backup afterward.

## Compare a published APK with your build

The unsigned APK is the same, byte for byte, from any folder. A published APK is the same one with the publisher's signature, so take the source of that version, build it, and run:

    python3 test/apk_compare.py published.apk build/garage-unsigned.apk

It accounts for every byte of both files. `SAME` means that the publisher added a signature and nothing else. `DIFFERENT` lists the files that differ.

## Test it

    bash check.sh          # about 10 minutes on a fast desktop; needs also gcc, make and Firefox
    bash check.sh --quick  # without most of the planted faults

It ends with `check.sh: PASS`. Lines that start with `caught` are faults planted on purpose, each of which a test must find; `MISSED` or `SURVIVED` is a failure. `SKIP` names a check that needs something your computer lacks: wasi-libc, or user namespaces for a really full disk.

| Test | What it checks |
| --- | --- |
| `test/apk_check.py` | the APK: exactly eleven permissions and no internet, one exported screen, no backup, and an explanation for each piece of network-capable code |
| `test/apk_compare.py` | two APKs: the same apart from a signature |
| `test/garage_check.py` | the pages in a fresh headless Firefox: no network control, the Today tab, the scale, the guide, How to measure, the Record page, the tables, events, runs, tires and what comes due, the corner order, every colour a palette role, and the message for an old web engine |
| `test/alarm_check.py` | the app's own Java on made-up alarm files: each repeat form, bad lines with their reason, the next time across a weekend, a month, summer time and a change of time zone, and an edit |
| `test/recording_check.py` | the app's own Java on recordings: markers, lengths, thinning of a long log, rename, delete |
| `test/logger_check.py` | the logger reader in the page (WebAssembly) against the same source built for the desktop |
| `test/apple_check.py` | what can be tested of the Apple version without a Mac |
| `recorder/test/check.sh` | the recorder on synthetic signals: markers, gaps, late samples, a full disk, a kill, threads, with sanitizers |
| `logger/test.sh`, `logger/handcheck.py` | the logger reader on small made-up files, and the expected values worked out a second way |
| `guide/check.sh` | the guide: every number says SOURCED and has a known source, and the pages match their one source |
| `test/licences_check.py` | the licence texts in the app are those of the code it has from others |

These tests run on a computer. They do not cover real GPS, a real microphone, a long recording with a phone's screen off, or an alarm that rings on a phone.

## Where things are

| Folder | What is in it |
| --- | --- |
| `android/` | the manifest, the Java of the screens, the icon; `pack.py` puts the APK together |
| `web/` | the garage, Record and guide pages: plain JavaScript, HTML and CSS, without a framework. `build-web.py` prepares them, `downlevel.py` rewrites newer syntax for old phones |
| `viewer/` | the database viewer: C on SDL3 |
| `recorder/` | the recorder: a C core, and the Java around the sensors, GPS and microphone |
| `logger/` | the reader for GPS logger files: C, compiled to WebAssembly in `web/logger-engine.js`; `DLOG.md` describes the log format |
| `guide/` | the guide's one source, `garage-guide.tree`, and the pages made from it |
| `mathkit/` | four small C headers: speech onsets, statistics, vectors, random numbers |
| `apple/` | the iPhone, iPad and Mac version |
| `schedule/` | Schedule, a calendar for the Linux desktop with the same garage, and its builds for Windows and Android: C, and the pages of `web/` |
| `test/` | the tests |
| `third_party/` | SDL3, SQLite and the font, unchanged, and the licence texts that the app shows |

Schedule, the calendar app in `schedule/`, shares the pages in `web/`, `GarageActivity.java` and the viewer's window code with Garage; the names `schedule`, `scheduleVariant` and `org.jste.schedule` in that code are its. On Linux, with SDL3, FreeType, Fontconfig and SQLite installed, `make -C schedule` builds it and `make -C schedule check` tests it (also with Firefox); [schedule/README.md](schedule/README.md) says more. `build.sh` and `check.sh` here do not build or test it, and the Garage APK takes nothing from `schedule/`. `web/garage.js` turns off in Garage what only Schedule uses, and [INSPECT.md](INSPECT.md) says what is left of it. The name `dbview` comes from a desktop database viewer that shares this code and is not part of this repository.

## What you can rely on

- **The same source gives the same APK**, with the tool versions above.
- **Your data is yours.** Garage settings saves a backup, a JSON text with every change, and restores one. A later version reads the backups and the files of an earlier one.
- The inside of the app (function names, tables, page names) may change between versions.

## Conventions

- Values are stored in SI units and shown in US units, each converted once, at the edge of the screen. A weight in pounds is stored in kilograms.
- A value that is missing is stored as missing and shown as a dash, never as zero.
- A saved change is a new row. No row is ever changed or removed, so an earlier state can always be found again.
- Corners are stored in the order LF, RF, LR, RR. Garage settings, Corner order, shows and asks for them in that order (by axle) or as LF, LR, RF, RR (by side).
- Log files are in the `dlog` format of `logger/DLOG.md`: CSV text with a unit in each column's name.

## Known limits

- The app keeps the whole garage in memory and reads it again after each save. Many long recordings on runs make each save slower.
- A log of over 4 MB is thinned when it goes on a run; the recording itself keeps every sample.
- A recording's distance and cornering peaks are not worked out: the phone's axes are not the car's.
- A logger file may have up to 20 MB. The reader needs a WebView from Chromium 96 or later; on an older phone it says so, and everything else works.
- There is no playback of the sound in the app: share it to a player.
- The scale and the switches are saved a few seconds late. A phone that is switched off at once forgets the last choice, never a record.

## References

- D. Blackman and S. Vigna, 2021, *Scrambled linear pseudorandom number generators* (`mathkit/mk_rng.h`).
- A. Neumaier, 1974, *Rundungsfehleranalyse einiger Verfahren zur Summation endlicher Summen* (`mathkit/mk_rng.h`).
- B. P. Welford, 1962, *Note on a method for calculating corrected sums of squares and products* (`mathkit/mk_stats.h`).
- R. J. Hyndman and Y. Fan, 1996, *Sample quantiles in statistical packages* (`mathkit/mk_stats.h`).
- T. F. Chan, G. H. Golub and R. J. LeVeque, 1983, *Algorithms for computing the sample variance: analysis and recommendations* (`mathkit/mk_stats.h`).
- The guide's sources are listed on each of its pages and at the end of `guide/garage-guide.tree`.

## Changes

0.3.3:
- On iPhone, iPad and Mac Garage opens again: 0.3.2's check of the web engine read the app's own refusal of eval as an engine without async functions.

0.3.2:
- Today, the first tab, and alarms from a plain text file, with Done and Snooze 10 min. Two more permissions, for the alarms ([INSPECT.md](INSPECT.md)).
- Garage settings, Corner order: by axle or by side.
- A black ground and every colour by its role; the main button is known by its blue edge. Headings are yellow, and what comes due has a mark beside its state.
- On a narrow screen the tabs wrap, and a table too wide for the screen shows each row as a record.
- A phone whose web engine is older than version 86 is told so, and one without a file picker says so.

## Licence

Our code and the guide are under the Mozilla Public License 2.0, in [LICENSE](LICENSE). What others wrote, all of `third_party/`, keeps its own licences: see [THIRD-PARTY.md](THIRD-PARTY.md).
