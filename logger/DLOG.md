# dlog 1.0.0: one file format for logged data

A dlog file is CSV text (UTF-8, LF line ends), so any program that reads CSV reads it. Its name ends in `.dlog.csv`.

    # dlog 1.0.0
    # source: recorder 0.1.0 (a phone)
    # state: MEASURED
    # start: 2028-02-01T10:00:00.000-05:00
    time [s],acceleration_x [m/s^2],speed [m/s],voice_onset []
    0.005,0.1,,
    0.010,0.2,11.1,
    0.015,0.1,,1

- **Head:** lines starting with `#`, before the header row. The first is `# dlog 1.0.0`. The rest are `# key: value`, and every
  key is optional: `source` (what wrote the file), `subject` (what it is about), `state` (`MEASURED` for a sensor's readings,
  `SIMULATED` for computed ones), `start` (the wall time of time 0, ISO 8601 with its offset), `note`. A reader ignores keys it does not know.
- **Header row:** `name [unit]` for each column. The first column is `time [s]`, seconds from `start`. The second may be
  `distance [m]`. Every other column is a channel.
- **Names:** lowercase words joined by `_`. `[]` when there is no unit. **Values** are in SI units; latitude and longitude are in degrees.
- **Rows:** one for each moment, with time never decreasing. An empty cell means no sample at that moment, never zero, so
  channels at different rates share one file.
- **End:** a program may append rows while it runs; a finished file ends with `# end`.
- **Markers:** an event is a channel with 1 on the row at its moment and empty elsewhere, such as `voice_onset []`. A sound file
  that lines up with the log is named in the head: `# audio: FILE` and `# audio_start: SECONDS` (where its time 0 is on the log's clock).
