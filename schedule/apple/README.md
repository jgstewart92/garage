# Schedule for Apple platforms

This kit contains the garage and CAN receiver sources, browser assets and synthetic acceptance fixture. It builds using stock Xcode, Python 3, WebKit, the SDK SQLite library and the included calendar WebAssembly. No package installation is required.

On a Mac with Xcode and installed iOS simulator runtimes, run `sh apple/verify.sh` from the extracted root. The script builds the macOS, iPhone simulator, iPad simulator and universal iOS device targets. It exercises the macOS window and both simulators across two launches. Results are written under `build/apple/results`. For the Mac app alone, run `sh apple/build.sh macosx` and open `build/apple/macosx-release/Schedule.app`.

The default iOS device build produces an unsigned app. To create a device-installable IPA, supply an existing matching development or distribution identity and provisioning profile using `SCHEDULE_APPLE_IDENTITY`, `SCHEDULE_APPLE_PROFILE` and, when needed, `SCHEDULE_APPLE_BUNDLE_ID`. Then run `sh apple/build.sh iphoneos`. The profile and private identity stay on the signing Mac.

The simulator and device shells use a private per-install SQLite garage. Garage settings includes backup, restore, pairing and offline sync. On iPhone and iPad, select a paired Schedule receiver to capture CAN traffic. Mac desktop builds can also use a compatible SLCAN adapter configured in listen-only mode.
