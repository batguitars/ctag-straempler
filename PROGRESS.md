# Progress

Work on the CTAG Strämpler firmware: the ESP-IDF v5 port, fixes and features, a desktop
simulator and a test harness. Updated as work goes on; newest state first within each
section.

## Branches

| Branch | Contents | Pushed |
|---|---|---|
| `idf-v5-port` | ESP-IDF v5.5.6 port, fixes, timezones, long file names, freesound search | yes (no PR) |
| `simulator` | `idf-v5-port` plus the simulator, audio fixes, mono MP3 fix, screensaver, test harness, sample rate conversion, CI | yes (no PR) |

## On the module

Currently flashed: **release build** of `simulator` at `dafcba8` plus the WiFi start-up
fix (`113387b`). The test build:
`idf.py -B build-test ... flash` (see `sdkconfig.test`).

Tested on the hardware and working: ESP-IDF v5 port, WiFi and settings fixes, timezones
(incl. GMT/BST), uploads at any time with names up to 64 characters, freesound tag and
text search on the module and the web page, download notifications, screensaver, test
harness steps 1-4, mono MP3 conversion (freesound 469252, 1 channel: left = right, full
length), sample rate conversion (all four 48 kHz sounds on the card converted: 578526,
575174, 513898, 469252), a missing slot file.

Not yet tested on the hardware: nothing outstanding.

## Firmware fixes and features (`idf-v5-port`, `simulator`)

| Commit | |
|---|---|
| `f8432ab` | **decoding a sound whose description lacks `"channels"`** (or has no `.JSN`) crashed the firmware (NULL dereference in `decodeMP3File()`; found by the simulator's network test, whose stand-in freesound leaves the field out); the parsed description also leaked on every decode. The value is only logged. Simulator and CI only; not yet on the module |
| `99162f5`, `a342830` | **cleanups**: `sdkconfig.defaults` regenerated with `idf.py save-defconfig` (1187 -> 35 lines; the resulting configuration is identical for the release and the test build; the 103 "unknown kconfig symbol" warnings are gone), swapped `calloc` arguments in `menutft.c` (an earlier note here said the release build then had no warnings: wrong, that was an incremental build; a clean one has 14, see open issues), helix's `CLZ(0)` (undefined for `__builtin_clz`) returns 32 as helix's portable versions do (decoded RAW files identical before and after); in the simulator only UBSan's shift check is off for helix (it shifts negative fixed-point values on purpose, which GCC defines), so CI no longer needs an exception for helix; CI actions at v7 (Node 24) |
| `4fe95f0` | **screensaver**: after a timeout set in Settings (Off, 1-60 min, default 10) the screen goes black with only the time, moving every 30 s; the backlight cannot be switched on this board. Menus keep drawing into a copy of the screen (`components/display`, PSRAM), which is put back on wake-up; the waking encoder action is not passed on. Tested on the module and in the simulator. Release build +16.8 KB |
| `967568a` | **a slot file that cannot be played no longer costs the sound**: a missing, empty or unopenable slot file made `assignAudioFiles()` delete the sound's MP3, JSN and RAW, set the slot to silence and reboot. Now the voice plays silence, logs the error and leaves the card and the slot alone; the next assignment tries the file again (choosing the sound in the browser decodes it again). A missing SILENCE.RAW is created again. New harness command `mv:FROM=TO` (rename a card file) for such tests. Tested in the simulator (missing RAW, empty RAW without SILENCE.RAW: boot, silence, re-choose, plays as before; since `a56fd5d` also in CI) and on the module (slot 1's RAW renamed away with `mv`: no abort after the reboot, the error logged, slot silent, its name kept; renamed back and the Slot menu left: plays exactly as before) |
| `859f411` | **sample rate conversion**: MP3s that are not 44.1 kHz (on the module's card: 578526, 513898, 575174, 469252 at 48 kHz) played 8 % slow and 1.5 semitones low; now converted while decoding (`components/util/resample.c`, 4-point Lagrange). Old RAW files are decoded again when chosen in the slot browser (marker `"raw_rate"` in the pool JSN; a voice playing the old file switches to silence first, FatFS will not rewrite an open file). Failed decodes no longer leave the menu on "Decoding" forever. Tested on the host (9 cases), in the simulator (now with FatFS file locking, as on the module) and on the module: slot 1's snare re-decoded and ends 9 % sooner, a second choice does not decode again, a 44.1 kHz sound is left alone, an unslotted 48 kHz sound converts without a release; module and simulator play the converted files alike. Release build +2.7 KB |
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
| docs | all command line options and commands in `sim/README.md` and `--help`; `--script` with `--stdin` is an error | done (this commit) |
| 3 | network: freesound search and download (firmware code over `curl`; `--freesound` for a stand-in), web page and REST API on 127.0.0.1 (`--http-port`); CI checks them against a fake freesound; tried against the real one with the module's API key (search, download) | done (`12f8d4c`; `4083712`: builds from the minimal `sdkconfig.defaults` as CI does; `1762bdf`: `state` reports the file browser's sound, so tests find sounds by name instead of by directory order, which differs between machines) |
| 4 | headless tests in CI (GitHub Actions: unit tests, `tools/testharness/ci_test.py` end to end with the sanitizers); QEMU boot test | CI: done (`a56fd5d`, `6e569af`; workflow `sim-tests`, first green run 2026-12-13: 41 checks, about 1.5 min; now 61 with the network, green on GitHub since `1762bdf`); QEMU: done (`0d8712a`, green on GitHub: the `qemu` job takes about 3.5 min, most of it the firmware build): `tools/testharness/qemu_boot_test.py` boots the firmware binary (`sdkconfig.test` + `sdkconfig.qemu`) with a card, through to the web server and the harness, checks `ping`, `state` and that nothing crashes; second CI job `qemu` in the ESP-IDF container. QEMU lacks the audio PLL (the I2S driver waits forever for it) and a WiFi radio (its PHY start-up asserts): `CONFIG_STRAEMPLER_QEMU` leaves both out |

Notes: built with ASan/UBSan, which found the firmware bugs above. On this VM the sound
device needs 2048-frame buffers (smaller ones made PipeWire overrun and play at 92 %).

## Test harness (`components/testharness`, `tools/testharness/th.py`)

Only in test builds (`sdkconfig.test`, `build-test/`); release builds are unchanged.

| Step | | Status |
|---|---|---|
| 1 | serial command protocol; encoder commands, `state`, `ping`; same commands in the simulator (`--stdin`); `th.py` | done (`f719827`), tested on the module: 12 navigation steps match the simulator |
| 2 | `shot` (from the screen copy in `components/display`), `idle`, `reboot`, `saver` | done. On the module: 8 menu screens match the simulator pixel for pixel wherever they show the same content (differences: SD card contents, version string, clock); screensaver on/off via `saver` and the encoder |
| 3 | `trig`, `gate`, `cv`, `rec`, `audio` (summary per 50 ms; `th.py` saves CSV) | done (`feat(testharness): trigger and CV inputs`). Simulator: gate plays the sample and stops with it, CV 1 routed to volume scales it 100/25/0 %. Module: silence without input, `gate:1` and `trig:2` play the slots' samples (550 ms and 2 s decaying), `cv` accepted |
| 4 | `compare.py`: same lines on module and simulator, compares screens, audio, state | done (`6655253`). With a copy of the module's card: 16 menu screens, `state` and 5 recordings (gates and triggers on both inputs) match; the only difference is the version string on the About screen. Found and fixed on the way: `idle` returned before the long-press timer drew some menus; audio windows now start at the onset; the simulator played stale sample data after a retrigger (`99acba6`) |

## Decisions

- Pots stay matrix-only (2026-12-12): they act as CV 5-8 and change the sound only where
  the preset's CV Matrix routes them. The unused direct filter code (`apply_voice_fx` in
  `dsp_lib.c`) stays uncalled.

## Open issues

- A clean release build has 7 compiler warnings, down from 14 (uncommitted: unused code
  in `audio.c` removed, its machine code byte-identical; `storage.c` unmounts with
  `esp_vfs_fat_sdcard_unmount`). Left: the legacy ADC and I2S drivers (moving to the
  new ones means reworking timing-critical audio code), and in the TFT library
  (submodule) the old `periph_ctrl.h` and `xtensa_api.h` includes and a use-after-free
  in `spi_lobo_bus_remove_device()` (`free(handle)` before `handle->host_dev`), which
  nothing calls.

- Without WiFi the start-up stops in `initWifi()`: `obtain_time()` waits for the
  connection with no time limit, so `freesoundInit()`, the MP3 engine, the web server and
  (in test builds) the harness never start; the menus already run. Found while getting
  the firmware to boot in QEMU. Fix (`113387b`): the time sync and mDNS wait in a task
  of their own; harness command `reboot:nowifi` tests it on the module; the QEMU boot
  test runs this path and checks `state` reports offline. Module (test build): after
  `reboot:nowifi` the web server started 3.1 s after boot, `state` offline, 79 s offline
  without a reset or error (retries every 10 s); a normal reboot connected (IP at 5.5 s,
  time set, mDNS started, web page 200). Release build flashed back.

- `idle` cannot be used on the slot file browser: its text scrolls, so the screen never
  stays unchanged; use `wait` there.


- The serial connection to the module drops now and then (no data in either direction,
  even from the ROM after a reset; twice so far, the second time on 2026-12-13 right after
  a flash). A USB replug fixes it. Cause unknown. While it is down, do not run esptool:
  its failed connection attempt leaves the chip in download mode, which looks like a
  crash (frozen screen) until the module is power-cycled.
- After a reset pulse on EN the ROM sometimes reports `flash read err, 1000` and its RTC
  watchdog resets the chip once (`RTCWDT_RTC_RESET`); the second start works. This is
  before the bootloader, so no firmware setting is involved; seen once, on 2026-12-13.
- Menus remember their last position between scripts; comparison runs should start after
  `reboot` (step 2).
