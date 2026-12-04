Schedule for Windows 11 x64

Extract the entire folder. Run Install.cmd to add Schedule to your Start menu, or run Schedule.exe directly to use the portable copy. Your default browser opens the garage. Use the Schedule icon in the notification area to reopen it or exit. The installer writes a versioned program folder under %LOCALAPPDATA%\Programs\Schedule. Your separate garage is stored in %LOCALAPPDATA%\Schedule\garage.sqlite3. Installing a newer version preserves the previous program folder and your garage.

The Data screen controls sharing, offline copies and backups. The desktop listener initially accepts connections on this computer. Enable home sharing there to pair another device. Packages start empty. Use the shared garage, restore a Schedule JSON or SQLite backup in Data, or add vehicles manually. The local calendar feed is %APPDATA%\Schedule\events.tsv. Each row contains the date, time, event title and optional source, separated by tabs.

Record CAN from an available SLCAN COM port or a paired receiver. First set the serial line speed and put the adapter in its listening mode using its own controls. Schedule opens the port for reading, keeps the configured serial speed, and preserves raw frames even when their identifiers are unknown. Windows does not need a vendor SDK. A driver already exposing the adapter as a COM port is required.

Command line
  Schedule.exe --help
  Schedule.exe --database "C:\path\garage.sqlite3"
  Schedule.exe --no-open --port 48739
  Schedule.exe --database "C:\path\garage.sqlite3" --init

--init creates or checks the garage then exits. --assets selects a different folder of Schedule web assets. --no-open serves without opening a browser or notification-area menu. The console output reports the actual port when --no-open --port 0 is used.
