# Test harness

Drives the firmware the way the module's controls would and reports its state, so tests
can run on the module and their results can be compared with the desktop simulator
(`sim/`), which runs the same commands through the same code (`th_cmd.c`, `th_state.c`).

It is only in **test builds**. A normal build leaves it out completely: the component has
no sources and the hook in `ui.c` (`TH_START`) expands to nothing.

```sh
# build and flash a test build (its own build directory and config)
idf.py -B build-test -D SDKCONFIG=build-test/sdkconfig \
       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.test" build
idf.py -B build-test -p /dev/ttyUSB0 flash

# drive it (opening the port does not reset the module)
tools/testharness/th.py --port /dev/ttyUSB0 "state" "fwd:5 press press state"
# the same in the simulator
tools/testharness/th.py --sim "wait:2500 state" "fwd:5 press press state"
# simulator with a WAV file in the audio input (External In)
tools/testharness/th.py --sim --audio-in tone.wav "rec:500 audio"
```

## Protocol

One line of commands on the serial console (115200 baud), separated by spaces. Replies
are lines starting with `TH> ` among the log lines; every line ends with `TH> done`.
At start the harness says `TH> ready`.

| Command | |
|---|---|
| `fwd[:N]`, `bwd[:N]` | turn the encoder N steps (default 1), 60 ms apart: one step each |
| `ffwd[:N]`, `fbwd[:N]` | turned fast: N clicks 20 ms apart, so the menus take bigger steps on values (as a person turning fast) |
| `lfwd[:N]`, `lbwd[:N]` | late clicks: N clicks turned slowly (60 ms apart) that the menus get all at once, as after a busy moment: one step each |
| `lpress[:N]`, `llong` | late presses: N short presses (100 ms, 200 ms apart), or one held 0.1 s longer than a long press takes, that the menus get all at once: each still counts, short or long |
| `type:TEXT` | types TEXT in the text entry on the screen, turning to each character the shorter way round (through the group buttons) and pressing; `%XX` is the character of hex code XX (`%20` a space, `%25` a percent sign); `err` if a character cannot be typed there |
| `key:NAME` | presses a button of the text entry: `save`, `delete`, `cancel`, `abc`, `ABC`, `123`, `sym` |
| `press`, `long` | short press; long press (held 0.4 s longer than Settings > Long Press asks for) |
| `press2` | two short presses, the first one's long-press timer running out just as the second comes |
| `tab:NAME` | to a main-menu tab from wherever the menus are: long presses back to the main menu, then to the tab (`play`, `slot`, `sample`, `rec`, `preset`, `more`) and a press; `tab:main` only goes back. The main menu keeps its tab between visits, so a plain `fwd:N` from it depends on where it was left |
| `wait:MS` | pause |
| `state` | `TH> state {...}`: the firmware's state as JSON |
| `shot[:FILE]` | the display's contents as the menus drew them (also while the screensaver shows); `th.py` saves them as FILE |
| `idle[:MS]` | wait until nothing was drawn for MS ms (default 300, at most 10 s) |
| `saver` | start the screensaver now; the next encoder command ends it |
| `trig:N` | 10 ms pulse on trigger input N (1, 2) |
| `gate:N=MS` | trigger input N high for MS ms |
| `gate:N=on`, `gate:N=off` | trigger input N high (low) until changed, without waiting: a long sound held while `rec:` records it in pieces |
| `cv:N=V`, `cv:N=off`, `cv:N=sweep` | CV N (1-4: CV inputs, 5-8: pots) reads V (0-4095, 2048 = centre); `off`: the input again; `sweep`: up and down over the range, about 1 s each way, a new value every block (for CPU measurements of modulation) |
| `get:PATH[=LOCAL]` | copy a file from the card to this computer (`th.py` saves it as LOCAL, or under its own name), checked by CRC; e.g. `get:/bootlogo.bmp` |
| `put:PATH[=LOCAL]` | copy a file from this computer to the card (LOCAL, or the file named like PATH); written as `PATH.part` and renamed over PATH only when its length and CRC are right. `th.py` sends it as `put:PATH=<bytes>:<crc32>`, `putdata:<base64>` lines and `putend`. About 8 KB/s over the serial link |
| `rm:PATH` | delete a file on the card (path from its root, e.g. `rm:/USR/REC_0001.RAW`); a voice playing it switches to silence first |
| `mv:FROM=TO` | rename a file on the card (paths from its root, e.g. `mv:/RAW/1.RAW=/RAW/1.BAK`); a voice playing it switches to silence first |
| `rec:MS` | start recording the audio output (at most 10 s) and go on with the next command |
| `audio[:FILE]` | wait for the recording's end and send one line per 50 ms: RMS left and right, peak, rough pitch (zero crossings per second); `th.py` saves it as FILE (CSV) |
| `cvstat:MS` | CV 1-4 measured over MS ms (10-10000) as More > Calibrate CV measures them: one `TH> cvstat N n=readings mean=... sd=... min=... max=... volts=...` per jack (`volts` through the calibration in use) |
| `freq` | wait for the recording's end, then `TH> freq L=Hz R=Hz crossings=n/n glitches=n/n from_ms=...`: each channel's frequency from its rising zero crossings (placed between samples), from 100 ms after the sound starts to the end: the mean of the periods within 2 % of their median, so a discontinuity does not move it (a steady tone: a fraction of a cent); `glitches`: periods further off (0: fewer than two crossings) |
| `inlevel:MS` | the codec input as it arrives (raw 32 bit words, before any processing) for MS ms (at most 10 s), one line per channel: `inlevel L n=... peak=dBFS rms=dBFS dc=dBFS zeros=... lowbits=.. hz=... crest=...`; `zeros` = n: no data at all on that slot; `hz`: rising zero crossings per second; `crest`: peak / RMS in dB (3.0 for a clean sine) |
| `codec:HEX` | writes a WM8731 register, `(register << 9) \| data` in hex, e.g. `codec:0217` (right line in at 0 dB), or `codec:setup` (the whole start-up setup again, as the audio task's repair after a stall); the ULP, which owns the codec's SPI lines, sends it between two ADC rounds (test builds only). Not kept: a restart sets the start-up values |
| `i2s[:ABCD]` | the four I2S format bits in which ESP-IDF v5.5's legacy driver and v4.1 (the original firmware's) differ: `rx_msb_right`, `rx_msb_shift`, `tx_msb_right`, `tx_msb_shift`, each `0`, `1` or `x` (keep); without a value it reports them. v5.5 starts with 1111, v4.1 had 0000. Not kept |
| `tone:L/R[/DB]` | replaces the output with a sine per channel, e.g. `tone:440/1000` (Hz; 0: silence; default -24 dBFS); `tone:off` ends it. With the outputs patched into the inputs, `inlevel` shows where each tone arrives and how clean |
| `sdbench:S[=RATE][x][t]` | card benchmark for S seconds (1-600): writes `/SDBENCH.TMP` in 8 KB blocks at RATE bytes/s (0: as fast as possible; no `=RATE`: no writing), then deletes it; `x` allocates the file in advance (`f_expand`), `t` retriggers both voices alternately every 125 ms. Replies with the slowest and average write, writes over 46/100 ms, how far writing fell behind, and the voices' card reads (count, slowest, over 40 ms) |
| `sdread:S=KB[/N][p]` | the card's sustained reads for S seconds (1-600): N reader tasks (1 or 2, default 2; the voices' readers' priority) read KB-sized blocks (4-64) as fast as they can into internal RAM, or PSRAM with `p` (e.g. `sdread:10=16/1p`), each its own file (the largest RAWs in /RAW and /USR; with one file the second starts half-way), from the start again at the end. Replies with the rate (both together and each), the slowest and average read, the reads slower than a block lasts at speed 4 and 8 (`over_4x`, `over_8x`), and the voices' own reads meanwhile. For the plan for a wider Pitch CV range, step 0 |
| `tapebench:S=TRACKS[w][t][cCORE][pPRIO]` | can the card carry a tape beside the voices (the tape's step 0): for S seconds (1-600) TRACKS mono tracks (0-4; `0t`: none, to compare with) played from one pool file and, with `w`, a take recorded into it, by a task on CORE (0) at PRIO (12), the rings (3 s each) in PSRAM; the audio task takes and hands over its blocks, nothing of it is heard; `t` strikes both voices in turn. First writes the pool (`/TAPEBNCH.TMP`, 4 MB a track; deleted afterwards), then replies with `blocktime`'s lines and two of its own: each track's least read-ahead (`low_ms`), blocks without sound (`dry`), the take's longest wait (`wbehind_ms`) and losses, the card's times, the audio task's part (`mix_us`), blocks read back wrong (`bad`); then `tapevoices`, what the voices noticed (`over_blocks`, `late_blocks`, `underruns`, `fifo_dry`, `vreads`, `vrmax_ms`) |
| `slowblock[:reset]` | the slowest block of the audio task's work since `slowblock:reset` (or start), part by part in us, as `blockparts` names them, plus `rest` (what the parts do not time), then the `chainparts` and `otherparts` parts and `age_ms` (how long ago); does not wait |
| `blocktime:MS` | the audio task's work per block (32 frames, 725 us of sound) over MS ms, between reading the input and writing the output: count, average, slowest, blocks over half and three quarters of the 725 us. Then the average per part: `blockparts` (pre, each voice's block, render and chain, delay, reverb, post), `chainparts` (a voice chain's setup, envelope, distortion, the rest out) and `otherparts` (triggers, parsing, modulation with its queue, play modes and pitch, misc) |
| `macroosc[:BLOCKS][p]` | module only: times each of the 24 Macro Osc (Plaits) models, BLOCKS blocks of 32 frames each (default 1000; one render each), on a task on core 0: first the free internal RAM (`internal_free`, `internal_largest`) and the voice's size, then per model `avg_us`, `max_us` per 32 frames (our block lasts 725 us) and the peak output; `p`: the voice in PSRAM |
| `i2sprefill` | the audio task fills every spare output buffer with silence (a lead of up to 3 blocks against underruns; one short silence) and logs `i2s prefill: N blocks` |
| `wifi:off` / `wifi:on` | the radio off with no retries (a control run), or on again (module test builds) |
| `wifistress:N` | restarts the radio N times (1-3600), once a second, in a task of its own (the harness stays free, e.g. for gate pulses); replies `wifistress started`, then logs `TH: wifistress done restarts= codec_repairs= i2s_stalls= late_blocks=` (counted meanwhile): whether WiFi disturbs the codec or the Macro Osc (module test builds) |
| `heap`, `heap:regions` | free memory: `heap internal_free= internal_largest= internal_min= psram_free= psram_largest=` (bytes; internal RAM is what plain malloc uses) |
| `tasks` | every task's state, priority, core and stack left (`task NAME STATE prio= core= stack_left=`), then every task's backtrace on the console (module test builds) |
| `drawstats[:reset]` | the display's drawing since the last reset (module only; the simulator replies zeros): `drawstats panel_ms= copy_ms= pixels= pixel_calls= data_calls= rep_calls=` (panel: the TFT library's sending, which waits for each SPI transfer; copy: the screen copy's writes) |
| `mostats[:reset]` | the Macro Osc render task (core 0): `mostats async= v0_renders= v0_late= v0_waits= v0_avg_us= v0_max_us= v1_...` (blocks rendered, late ones (silent), ones the audio task waited for, its time per block, `late_run_max` the longest run of late blocks, `start_max_us` the longest from a request to its render's start); `reset` counts from now |
| `wormstats[:reset]` | the same of the WORM's render task, a line for each voice; `speed` it plays at, `busy_us` the core's time a block with the Macro Osc's in it |
| `wormbusy:<us>` | the core's time a block (of 725) above which the WORM's speed is held; 0: as built |
| `core0:<ms>` | the part of core 0 that is left for tasks of priority 1 (`free_pct`), measured for that long; on the module only |
| `core0watch:<s>` | for that many seconds, a line a second (`W> ...`): how many of 100 samples each task had core 0, the screen's queue, the live waveforms' frames, the WORM's late blocks and speed; goes on while the harness itself gets no time; on the module only |
| `readfail:N` | voice N's (1 or 2) next card read fails as a card error does (FatFS's error flag set on its file): the voice reopens the file and reads again; `state`'s `voices[].reader` counts `read_errors` and `reopens` |
| `reboot` | restart the module; `th.py` waits for `TH> ready` (last command on its line) |
| `reboot:nowifi` | the same, but this one start uses a network that cannot exist (the card's settings stay as they are): tests the start-up without WiFi |
| `ping` | `TH> pong` |

Unknown commands answer `TH> err unknown command '...'`. The encoder commands post the
same events into the UI queue as the encoder's GPIO driver, with the timing the UI loop
expects (button edges at least 120 ms apart, 400 ms for a long press; `press:MS` holds it MS).

`state` reports the active menu (`menu`, `menu_name`), the main menu's `tab` (0 Play .. 5 More), a text entry on the screen (`text_entry`: its `text`, and `at`, the key under the cursor: a character, `save`, `delete`, `cancel` or `group`), the Rec page's settings in `recorder` (`source`, `start`, `max_s`, `then_slot`), the sound preview (`preview`: `playing`, and `file`, the file played last, "" none; the Rec editor's, or Slot's lists' with Settings > Preview on), each voice's settings as the menus hold them (`voice_settings`: `volume`, `pitch`, `pan`, `playback_speed`, `drive`, `filter_base`), WiFi, the slots' files, bank,
preset and timezone, and the recorder (`recorder`: `state` idle/armed/recording/saving/done/
error, `frames`, the saved file's `name`, `cut_short`, `error`, `monitor`: the input is heard now), the file browsers' and Preset > Banks' list's
`browser` (`name`, `index`, `count`) and, in Rec > Edit's waveform view, `wave` (`name`,
`frames`, the view `start`/`len`, `cursor` frame, turning `mode`, the open `action` or ""
(`confirm_no`/`confirm_yes` while Delete asks), the Rename screen's text in `browser`,
the markers `mark_start`/`mark_end`/`slices`, `playing` and `play_pos` of the slice
preview), the voices' `voices` (`mode` single/loop/pipo/slice, the `slice` playing
(-1: none yet) and their number of `slices`; the file's `fsize`, read position `fpos`, `start`
and `end` in bytes; the trigger input's `trig_high`, `trig_edges` and `trig_short` (pulses under
5 ms); with Pitch CV on, `pitch_cv_volts` (smoothed), `pitch_cv_semis` played and the playback
`speed`), `cv` (each of the 8 CV readings as the audio task used them, `reading`, and for
CV 1-4 `volts` through the calibration); `info` has values that differ between module and simulator by
nature (uptime, heap). It never includes the WiFi SSID, password or freesound API key.

Screenshots come from the copy of the screen in `components/display`, which every
pixel the TFT library draws goes into (linker `--wrap` of its low-level functions). The
transfer is run-length encoded and CRC-checked; a menu screen takes about 1 s.

Encoder commands end the screensaver first, so their actions always reach the menus;
for people, the action that wakes the screen is not passed on.

The trigger, CV and audio commands work through hooks in the audio task (`TH_TRIG_LEVEL`,
`TH_CV`, `TH_AUDIO_TAP` in `testharness.h`, code in `th_io.c`), which are empty in release
builds. A set CV value or trigger replaces the input's until released, so the module's
own jacks and pots are ignored meanwhile. CV values only change the sound where the
preset's matrix routes them.

`tools/testharness/compare.py` runs the same command lines on the module and in the
simulator at once and compares the screenshots (pixel by pixel; the clock and regions
given with `--ignore` left out), the audio summaries (aligned at the first sound, within a
tolerance), `state` and the other replies. It reboots the module first and gives the
simulator a card made from a copy of the module's (`--card DIR`), so both start alike;
`OUT/report.md` lists what differs, `OUT/diff-*.png` shows where.
