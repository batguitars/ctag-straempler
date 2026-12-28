# CTAG Strämpler simulator

Runs the module's firmware on a Linux desktop: the real menu code, display drawing (same
fonts and layout, pixel for pixel), encoder handling, SD card file system and audio
engine, built from the firmware sources unchanged. It is meant for working on the menus
and file handling without flashing, and runs with AddressSanitizer and
UndefinedBehaviorSanitizer, which report memory and arithmetic bugs immediately.

**Status:** display, encoder, SD card, audio engine with sound output, CV inputs, pots and
trigger inputs, the web page and REST API, freesound search and download; scripted tests,
run in CI (below). How some parts are simulated:

| Part | In the simulator |
|---|---|
| Codec audio input | a WAV file in a loop (`--audio-in`), the output (`--loopback`), otherwise silence |
| WiFi | connected, to the desktop's network (`--no-wifi`: offline) |
| Freesound search/download | the firmware's code (`components/freesound`), its HTTPS requests made by the `curl` tool; `--freesound URL` sends them to a stand-in |
| Web page, REST API, upload | the firmware's code (`components/rest-api`) on http://127.0.0.1:8080/ (`--http-port`); not reachable from other machines |
| Scripted tests | `--script`, `--stdin`; `tools/testharness/compare.py` compares with the module; `tools/testharness/ci_test.py` in CI |

## Build

Needs ESP-IDF v5.5 (FatFS and cJSON are compiled from it, so they match the firmware),
CMake, a C compiler, and the SDL2 and zlib development packages
(`sudo apt install libsdl2-dev zlib1g-dev`). Freesound needs the `curl` command at run time.

```sh
cmake -S sim -B sim/build -DIDF_PATH=$HOME/esp/esp-idf-v5.5
cmake --build sim/build -j
sim/build/straempler-sim
```

The firmware's settings (FreeRTOS tick rate, FatFS long file names, ...) are read from the
project's `sdkconfig` (or `sdkconfig.defaults`) at build time.
`-DSIM_SANITIZE=OFF` builds without the sanitizers.

## Use

```
straempler-sim [options]
```

| Option | |
|---|---|
| **SD card** | |
| `--sd FILE` | the card image (default: `straempler-sd.img` in the current directory). A missing image is created and formatted, and the firmware sets it up like a blank card. |
| `--sd-size MB` | size of a newly created image (default: 256) |
| `--import DIR` | copy DIR's contents into the card's root, then start (e.g. a copy of your module's card) |
| `--export DIR` | copy the card's contents to DIR and exit |
| **Window and sound** | |
| `--scale N` | window scale (default: 3, so the 320x240 display is 960x720) |
| `--mute` | no sound output; the audio engine still runs |
| `--wav FILE` | record the audio output as a WAV file (16 bit stereo, 44.1 kHz) |
| `--audio-in FILE` | feed a WAV file into the audio input (External In), in a loop from the start: PCM 16, 24 or 32 bit, mono (on both channels) or stereo, 44.1 kHz |
| `--loopback` | the outputs patched into the inputs: the input reads the last block written to the output (with the harness's `tone`, a test of the whole path); the I2S format bits (`i2s:`) change nothing here |
| `--headless` | no window and no sound, for `--script` or `--stdin` |
| **Firmware** | |
| `--no-wifi` | simulate a module that is not connected to WiFi |
| `--http-port N` | serve the web page and REST API on http://127.0.0.1:N/ (default 8080; the module uses port 80) |
| `--freesound URL` | send the requests for freesound.org and cdn.freesound.org to URL instead, e.g. a local stand-in for tests (default: the real freesound, with the API key from the card's `CONFIG.JSN`) |
| **Automation** | |
| `--script CMDS` | run commands (below) at start, separated by spaces, then keep running; end with `quit` to exit |
| `--stdin` | read command lines from standard input and answer like the module's serial console (`TH> ...`, then `TH> done`); exits at the end of input. `tools/testharness/th.py --sim` uses it. Not together with `--script`. |
| `-h`, `--help` | the options and controls |

Examples:

```sh
# your module's card, with a window
straempler-sim --sd mycard.img --import ~/card-copy

# open Settings and take a picture of it, without a window
straempler-sim --headless --script "wait:2500 fwd:5 press press shot:settings.png quit"

# play slot 1 for half a second and record it
straempler-sim --headless --wav out.wav --script "wait:3000 gate:1=500 wait:1500 quit"
```

| Key | Encoder |
|---|---|
| Right / Down / mouse wheel down | turn clockwise |
| Left / Up / mouse wheel up | turn anticlockwise |
| Enter / Space / click on the screen | press; hold for 0.4 s for a long press |
| 1, 2 (hold) | trigger input 1, 2 |
| F12 | screenshot of the display (PNG) |
| Esc | quit |

As on the module, a **long press** opens a menu in the top bar and goes back; a short
press selects.

### Sound, CV inputs, pots and triggers

The audio engine's output plays on the default sound device (`--mute`: none;
`--wav FILE` records it). The panel right of the display has the module's analog inputs,
as the firmware reads them (12 bit, 2048 = centre):

| Slider | On the module | |
|---|---|---|
| 1-4 | CV inputs 1-4 | centre = 0 V |
| 5 | outer left pot | |
| 6 | inner right pot | |
| 7 | inner left pot | |
| 8 | outer right pot | |

The CV matrix calls them CV 1-8, and only through it do they change the sound: a slot of
the preset's matrix routes CV *n* to a parameter, by its amount in percent. (`dsp_lib.c`
has code for the pots to set the voices' filters directly, `apply_voice_fx`, but the
firmware does not call it.) Drag a slider or turn the mouse wheel over it; right click
resets it; the title bar shows the value. TRIG 1 and TRIG 2 (or keys 1 and 2) are the
trigger inputs: high while held.

### SD card

The card is a FAT disk image, `straempler-sd.img` in the current directory unless
`--sd` says otherwise. A missing image is created and formatted (`--sd-size`, default
256 MB); on first start the firmware creates its folders, `CONFIG.JSN` and the default
bank on it, as on a blank card.

- `--import DIR` copies a folder's contents into the card's root, e.g. a copy of your
  module's SD card (`pool/`, `usr/`, `banks/`, `CONFIG.JSN`, ...).
- `--export DIR` copies everything on the card out to a folder and exits.
- A real card can also be used directly: `sudo dd if=/dev/sdX of=card.img bs=4M`, then
  `--sd card.img` (the simulator writes to the image, not the card).

### Commands

`--script` and `--stdin` take the firmware's test harness commands
(`components/testharness`; a test build of the module runs the same code on its serial
console), plus a few of the simulator's own:

| Command | Action |
|---|---|
| `fwd[:N]`, `bwd[:N]` | turn the encoder N steps (default 1), 60 ms apart: one step each |
| `ffwd[:N]`, `fbwd[:N]` | turned fast: N clicks 20 ms apart, so the menus take bigger steps on values (as a person turning fast) |
| `lfwd[:N]`, `lbwd[:N]` | late clicks: N clicks turned slowly (60 ms apart) that the menus get all at once, as after a busy moment: one step each |
| `lpress[:N]`, `llong` | late presses: N short presses (100 ms, 200 ms apart), or one of 500 ms, that the menus get all at once: each still counts, short or long |
| `type:TEXT` | types TEXT in the text entry on the screen, turning to each character the shorter way round (through the group buttons) and pressing; `%XX` is the character of hex code XX (`%20` a space, `%25` a percent sign); `err` if a character cannot be typed there |
| `key:NAME` | presses a button of the text entry: `save`, `delete`, `cancel`, `abc`, `ABC`, `123`, `sym` |
| `press`, `long` | short press, long press (encoder commands end the screensaver first) |
| `tab:NAME` | to a main-menu tab from wherever the menus are: long presses back to the main menu, then to the tab (`play`, `slot`, `sample`, `rec`, `preset`, `more`) and a press; `tab:main` only goes back. The main menu keeps its tab between visits, so a plain `fwd:N` from it depends on where it was left |
| `wait:MS` | pause |
| `idle[:MS]` | wait until the display has not changed for MS ms (default 300) |
| `saver` | start the screensaver |
| `trig:N` | 10 ms pulse on trigger input N (1, 2) |
| `gate:N=MS` | trigger input N high for MS ms |
| `cv:N=V`, `cv:N=off` | CV N (1-4: CV inputs, 5-8: pots) reads V (0-4095, 2048 = centre); `off`: the slider again |
| `rec:MS` | record the audio output (at most 10 s) while the next commands run |
| `audio` | wait for the recording's end and print a summary per 50 ms (`TH> audiowin ...`) |
| `state` | the firmware's state as JSON (`TH> state {...}`) |
| `get:PATH[=LOCAL]` | copy a file from the card to this computer (`th.py` saves it as LOCAL, or under its own name), checked by CRC; e.g. `get:/bootlogo.bmp` |
| `put:PATH[=LOCAL]` | copy a file from this computer to the card (LOCAL, or the file named like PATH); written as `PATH.part` and renamed over PATH only when its length and CRC are right. `th.py` sends it as `put:PATH=<bytes>:<crc32>`, `putdata:<base64>` lines and `putend`. About 8 KB/s over the serial link |
| `mv:FROM=TO` | rename a file on the card (paths from its root, e.g. `mv:/RAW/1.RAW=/RAW/1.BAK`); a voice playing it switches to silence first |
| `ping` | `TH> pong` |
| `shot:FILE.png` | screenshot of the display (with `--stdin`: sent as `TH> shot` lines, as from the module) |
| `winshot:FILE.png` | screenshot of the window, panel included (not with `--headless`) |
| `quit` | exit |

`reboot` is a harness command too, but the simulator cannot restart itself and says so.

### Tests (CI)

GitHub Actions (`.github/workflows/sim-tests.yml`) builds the simulator on every push of a
branch (not `master`, which only moves up to tested commits; not when only `.md` files changed) and
pull request and runs, with the sanitizers on:

- `ctest --test-dir sim/build`: unit tests (`sim/tests/`): the sample rate
  converter, the sampler's loops, their turns and the envelope, saving a file with the power cut
  at every step and while another task reads it, the MP3 decoder (tags, damage, cut or empty
  files, a full card), the clock at a CV jack and the note values, the asteroids game's rules and
  its sounds; the settings a preset holds, saved and loaded again, damaged and from older firmware (a new
  setting goes in there, not into `ci_test.py`); every WORM mode and Macro Osc model sounds when struck
- `tools/testharness/ci_par.py`, which runs `ci_test.py`: boots the simulator on a card made from
  `tools/testharness/ci-card/` (two CC0 sounds from freesound) and drives the menus through
  the test harness: missing slot files, decoding again with sample rate conversion, exact
  RAW lengths, recorded pitch, the web server and freesound, and the audio input (a test
  tone through External In: level, volume, pan; recording it in the Rec menu: start and
  stop modes, exact length, mono, file content, playback from a slot). Any sanitizer report fails it (helix, the MP3
  decoder, is built without the check for shifts of negative values, which it makes on
  purpose). On failure its logs and card images are kept as the run's `ci-out`
  artifact.

Locally: `cmake --build sim/build && ctest --test-dir sim/build && tools/testharness/ci_par.py`
(`ci_test.py`'s phases, each a process with a card of its own, two at a time; `--phases 29,36` runs only those, and
each runs alone; a new phase is a function with `@phase("N")` that makes its card with `card_image` or `lfo_card`)
(all of it takes about 25 minutes; output in `ci-out/`). Run the boot test below too before a push:
`ci_par.py` does not include it.

A second job boots the real firmware binary in Espressif's QEMU
(`tools/testharness/qemu_boot_test.py`): built with `sdkconfig.test` and `sdkconfig.qemu`
(QEMU has neither the audio PLL nor a WiFi radio, so that build leaves them out), on a card
image made from `ci-card/`. It checks that the start-up runs through to the web server and
the test harness, that nothing crashes or resets, and that the harness's `state` shows the
main menu and the card's slots. Locally (QEMU: `idf_tools.py install qemu-xtensa`, which
needs `libslirp0`):

```sh
idf.py -B build-qemu -D SDKCONFIG=build-qemu/sdkconfig \
       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.test;sdkconfig.qemu" build
tools/testharness/qemu_boot_test.py --build build-qemu     # about 15 s; output in qemu-out/
```

## How it works

`main/main.c`, `components/{ui,menu,util,helix,audio,freesound,rest-api}` and the TFT library's drawing code
are compiled as they are. Underneath them the simulator replaces:

| On the module | In the simulator (`sim/`) |
|---|---|
| FreeRTOS | `include/freertos/`, `src/freertos_sim.c`: tasks, queues, semaphores, timers and event groups on pthreads, at the firmware's tick rate |
| ESP-IDF (log, esp_timer, heap_caps, ...) | `include/*.h`, `src/esp_sim.c` |
| TFT over SPI (`tftspi.c`) | `src/tft_sim.c`: a framebuffer, shown by `src/main.c` (SDL2) |
| Encoder GPIO (`drivers/gpio.c`) | keyboard/mouse/script -> the same `EV_ENC1_*` events |
| I2S codec (`drivers/i2s_per.c`) | `src/audio_sim.c`: `i2s_write()` feeds the sound card (SDL) and blocks like the DMA, which keeps the audio task at 44.1 kHz; input is silence |
| ADC via the ULP (`drivers/spi_per.c`) | `src/audio_sim.c` queues the panel's 8 values every millisecond (`src/panel_sim.c` draws the panel) |
| Trigger input GPIOs | `gpio_get_level()` returns the panel's trigger state |
| SD card (SDMMC + VFS) | `src/sdcard_sim.c`: ESP-IDF's FatFS on a disk image; `fopen("/sdcard/...")`, `stat`, `opendir`, ... are redirected to it with the linker's `--wrap` |
| WiFi (`components/wifi`) | `src/hw_stubs.c`: connected at once (or never, `--no-wifi`) |
| HTTP client (`esp_http_client`) | `src/http_client_sim.c`: runs `curl`, which gets the URL on its standard input (the API key stays out of the process list); URLs are logged without their query |
| HTTP server (`esp_http_server`) | `src/http_server_sim.c`: one task, one request at a time as in ESP-IDF, on 127.0.0.1 only; the page is embedded as by ESP-IDF's `EMBED_TXTFILES` |

Differences to keep in mind: all tasks run truly in parallel and priorities are
ignored; timing is not the module's (the audio engine always keeps up here, so CPU
overload on the module does not show);
the host is 64-bit, so code that assumes 4-byte pointers misbehaves here (the sanitizers
report it). Such code is a bug in the firmware, not in the simulator.
