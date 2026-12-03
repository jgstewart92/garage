# Garage for iPhone, iPad and Mac

The garage, its setup sheets, the logger reader and the guide, from the same pages as the Android app, in an app that you build and sign yourself with Xcode. It works offline.

**Not yet on Apple: the recorder and the database viewer.** Their pages are there and say so.

**Not tested on a real iPhone, iPad or Mac in daily use.** `test.sh` builds the app on one of GitHub's Macs, launches it in an iPhone and an iPad simulator and on that Mac, and walks through the pages. The results of its last run are on the branch `ci`, if there has been one. Not walked through: the file picker, the save sheet, signing for a device.

## Build and install

You need a Mac with Xcode 16 or later (it brings Python 3 and everything else), and an Apple ID. No package is downloaded.

1. Open `apple/Garage.xcodeproj`.
2. Choose the target Garage, then **Signing & Capabilities**. Choose your team, and change the bundle identifier to one of your own, such as `com.example.yourname.garage`.
3. Choose your iPhone, iPad or **My Mac** at the top, and press Run.

With a free Apple ID, an app on an iPhone or iPad stops opening after seven days; run it from Xcode again and its data is still there. Deleting the app deletes its data: save a garage backup first.

A backup from the Android app opens here, and the other way round.

## What it does and does not do

The whole native part is two files: `Garage.m` (the window, the pages, saving a file) and `store.c` (the garage's SQLite file).

- iOS has no internet permission that an app could leave out, so this version closes the network itself, three times: the pages come out of the app's own folder and their policy (CSP) allows no connection; WebKit is given a rule that blocks every http, https, ws and wss load, and the pages open only once it holds; and a link to anywhere else is refused. `Garage.m` calls nothing that connects. `test.sh` tries a fetch, an image and a WebSocket to a listener on the same computer, which must hear nothing.
- It asks for no permission: no camera, microphone, location, contacts or notifications.
- The data is in the app's own folder: `Library/Application Support/Garage/garage.sqlite3`, and WebKit's copy of it for the pages. On a Mac the app does not run in a sandbox, so that folder is in your own Library.
- A backup of the device (iCloud or a computer) includes the garage, as it does for most apps. You can turn that off for Garage in the iOS settings.

## Test

    sh apple/test.sh               # on a Mac; results in build/apple/results/summary.txt
    python3 test/apple_check.py    # anywhere with a C compiler and Firefox: store.c, and the same walk in Firefox
