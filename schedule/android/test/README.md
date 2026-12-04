The Android qualification uses the installed API 30 x86_64 system image, the two signed Schedule APKs and the native Schedule receiver. Set `SCHEDULE_EMULATOR_SDK` to the Android SDK that holds the emulator and `SCHEDULE_AVD_CONFIG` to the `config.ini` of an API 30 x86_64 virtual device, then, from the `schedule` folder, run

```sh
sh android/test/run.sh
```

The expected runtime is about two minutes. The script creates a disposable AVD, launches a dedicated ADB server and writes screenshots and a synthetic backup under `build/android-acceptance/`. Its ADB server selects a synthetic USB identifier so physical phones stay outside the test. An optional first argument selects the evidence directory.

Three synthetic vehicles are seeded. The fourth is created through the Android WebView. The test records a service and stock usage, saves and restores a backup through Android DocumentsUI, and checks the SQLite database after process death. It pairs to a C receiver through the emulator’s host alias. A test-only network namespace contains one virtual CAN device, allowing two known frames to cross the actual SocketCAN and LAN boundaries while the client disconnects. The Android and host copies then reconcile, including a second service and a stock adjustment. The test exercises raw import, export, replay, and the physical capture status on the fourth vehicle.

The Android WebView records the actual spacing between the Due screen’s adjacent controls and masthead labels in `android-spacing.json`. The final step replaces the debug sibling with the signed production APK on the same emulator, launches it cold and checks its due task using Android accessibility.
