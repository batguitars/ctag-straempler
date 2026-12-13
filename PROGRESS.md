# Progress

Work on the CTAG Strämpler firmware: the ESP-IDF v5 port, fixes and features, a desktop
simulator and a test harness. Updated as work goes on; newest state first within each
section.

## Branches

| Branch | Contents | Pushed |
|---|---|---|
| `idf-v5-port` | ESP-IDF v5.5.6 port, fixes, timezones, long file names, freesound search | yes (no PR) |
| `simulator` | `idf-v5-port` plus the simulator, audio fixes, mono MP3 fix, screensaver, test harness | no |

## On the module

Currently flashed: **test build** of `simulator` (firmware with the screensaver, plus the
test harness up to step 4, with encoder commands ending the screensaver first). `idf.py -p /dev/ttyUSB0 flash` puts the release build back.

Tested on the hardware and working: ESP-IDF v5 port, WiFi and settings fixes, timezones
(incl. GMT/BST), uploads at any time with names up to 64 characters, freesound tag and
text search on the module and the web page, download notifications, screensaver, test
harness steps 1-4, mono MP3 conversion (freesound 469252, 1 channel: left = right, full
length).

Not yet tested on the hardware: nothing outstanding.

## Firmware fixes and features (`idf-v5-port`, `simulator`)

| Commit | |
|---|---|
| `4fe95f0` | **screensaver**: after a timeout set in Settings (Off, 1-60 min, default 10) the screen goes black with only the time, moving every 30 s; the backlight cannot be switched on this board. Menus keep drawing into a copy of the screen (`components/display`, PSRAM), which is put back on wake-up; the waking encoder action is not passed on. Tested on the module and in the simulator. Release build +16.8 KB |
| `06f026a` | mono MP3s are converted to stereo RAW (played an octave high before); warns about sample rates other than 44.1 kHz |
| `638c00e` | audio: envelope/fade and filter table reads past their ends, negative left shift, `fast_sin` linkage |
| `5984979` | menu entry counts used `sizeof(int)` for pointer arrays |
| `150ac68` | freesound tag and text search (module and web page), "Send to module", download notifications, uploads at any time |
| `d4aa7ab` | FatFS long file names; upload names up to 64 characters |
| `29553a4` | selectable timezones incl. UK GMT/BST |
| `0d65a56`, `6f3f2e7` | freesound gives up without WiFi; WiFi keeps retrying; slow TLS handshakes |
| `a10abf8`, `41d5ed6` | WiFi password could not be changed from the menu; settings logging |
| `569c7b6` | memory safety and robustness fixes from code review |
| `6069bfb` | port to ESP-IDF v5.5.6 (GCC 14.2) |

## Desktop simulator (`sim/`)

| Step | | Status |
|---|---|---|
| 1 | display, encoder, SD card image, headless scripts | done (`514f120`) |
| 2 | audio engine, sound output, CV inputs, pots, triggers, WAV recording | done (`91f570e`) |
| 3 | network: freesound (libcurl), web page and REST API on localhost | not started |
| 4 | `compare.py`: same lines on module and simulator, compares screens, audio, state | done. With a copy of the module's card: 16 menu screens, `state` and 5 recordings (gates and triggers on both inputs) match; the only difference is the version string on the About screen. Found and fixed on the way: `idle` returned before the long-press timer drew some menus; audio windows now start at the onset; the simulator played stale sample data after a retrigger (`99acba6`) |

Notes: built with ASan/UBSan, which found the firmware bugs above. On this VM the sound
device needs 2048-frame buffers (smaller ones made PipeWire overrun and play at 92 %).

## Test harness (`components/testharness`, `tools/testharness/th.py`)

Only in test builds (`sdkconfig.test`, `build-test/`); release builds are unchanged.

| Step | | Status |
|---|---|---|
| 1 | serial command protocol; encoder commands, `state`, `ping`; same commands in the simulator (`--stdin`); `th.py` | done (`f719827`), tested on the module: 12 navigation steps match the simulator |
| 2 | `shot` (from the screen copy in `components/display`), `idle`, `reboot`, `saver` | done. On the module: 8 menu screens match the simulator pixel for pixel wherever they show the same content (differences: SD card contents, version string, clock); screensaver on/off via `saver` and the encoder |
| 3 | `trig`, `gate`, `cv`, `rec`, `audio` (summary per 50 ms; `th.py` saves CSV) | done (`feat(testharness): trigger and CV inputs`). Simulator: gate plays the sample and stops with it, CV 1 routed to volume scales it 100/25/0 %. Module: silence without input, `gate:1` and `trig:2` play the slots' samples (550 ms and 2 s decaying), `cv` accepted |
| 4 | `compare.py`: same lines on module and simulator, compares screens, audio, state | in progress, uncommitted: works against the module with the simulator's test card (it reported exactly the differences in card contents); next: a run with a copy of the module's own card |

## Decisions

- Pots stay matrix-only (2026-12-12): they act as CV 5-8 and change the sound only where
  the preset's CV Matrix routes them. The unused direct filter code (`apply_voice_fx` in
  `dsp_lib.c`) stays uncalled.

## Open issues

- Sounds that are not 44.1 kHz are not resampled (freesound 469252 is 48 kHz: plays about
  8 % slow, 1.5 semitones low); the decoder warns.
- `idle` cannot be used on the slot file browser: its text scrolls, so the screen never
  stays unchanged; use `wait` there.


- The serial connection to the module dropped once (no data, even after a reset); a
  USB replug fixed it. Cause unknown.
- Menus remember their last position between scripts; comparison runs should start after
  `reboot` (step 2).
- The firmware aborts at start when a slot's file is missing (`assignAudioFiles`).
- MP3 sample rates other than 44.1 kHz are not converted.
- `sdkconfig.defaults` holds many symbols ESP-IDF v5 no longer knows (warnings only).
