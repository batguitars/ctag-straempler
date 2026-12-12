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
tools/testharness/th.py --port /dev/ttyUSB0 "state" "fwd:4 long press state"
# the same in the simulator
tools/testharness/th.py --sim "wait:2500 state" "fwd:4 long press state"
```

## Protocol

One line of commands on the serial console (115200 baud), separated by spaces. Replies
are lines starting with `TH> ` among the log lines; every line ends with `TH> done`.
At start the harness says `TH> ready`.

| Command | |
|---|---|
| `fwd[:N]`, `bwd[:N]` | turn the encoder N steps (default 1) |
| `press`, `long` | short press; long press (held 0.8 s) |
| `wait:MS` | pause |
| `state` | `TH> state {...}`: the firmware's state as JSON |
| `shot[:FILE]` | the display's contents as the menus drew them (also while the screensaver shows); `th.py` saves them as FILE |
| `idle[:MS]` | wait until nothing was drawn for MS ms (default 300, at most 10 s) |
| `saver` | start the screensaver now; any encoder action ends it |
| `reboot` | restart the module; `th.py` waits for `TH> ready` (last command on its line) |
| `ping` | `TH> pong` |

Unknown commands answer `TH> err unknown command '...'`. The encoder commands post the
same events into the UI queue as the encoder's GPIO driver, with the timing the UI loop
expects (button edges at least 120 ms apart, 500 ms for a long press).

`state` reports the active menu (`menu`, `menu_name`), WiFi, the slots' files, bank,
preset and timezone; `info` has values that differ between module and simulator by
nature (uptime, heap). It never includes the WiFi SSID, password or freesound API key.

Screenshots come from the copy of the screen in `components/display`, which every
pixel the TFT library draws goes into (linker `--wrap` of its low-level functions). The
transfer is run-length encoded and CRC-checked; a menu screen takes about 1 s.

Planned: trigger and CV inputs (`trig`, `gate`, `cv`), an audio tap, and a script
comparing module and simulator.
