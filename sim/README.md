# CTAG Strämpler simulator

Runs the module's firmware on a Linux desktop: the real menu code, display drawing (same
fonts and layout, pixel for pixel), encoder handling, SD card file system and audio
engine, built from the firmware sources unchanged. It is meant for working on the menus
and file handling without flashing, and runs with AddressSanitizer and
UndefinedBehaviorSanitizer, which report memory and arithmetic bugs immediately.

**Status (step 2 of 4):** display, encoder, SD card, audio engine with sound output, CV
inputs, pots and trigger inputs. Not simulated yet:

| Part | Now | Planned |
|---|---|---|
| Codec audio input | silence | |
| Freesound search/download | reports "not in the simulator yet" | step 3: real requests (libcurl) |
| Web page (upload, freesound) | not served | step 3: served on localhost |
| WiFi | reported as connected (`--no-wifi`: offline) | step 3 |
| Scripted tests | `--script` with screenshots | step 4: reference images, CI |

## Build

Needs ESP-IDF v5.5 (FatFS and cJSON are compiled from it, so they match the firmware),
CMake, a C compiler, and the SDL2 and zlib development packages
(`sudo apt install libsdl2-dev zlib1g-dev`).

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
straempler-sim [--sd FILE] [--sd-size MB] [--import DIR] [--export DIR] [--scale N]
               [--no-wifi] [--mute] [--wav FILE] [--headless] [--script CMDS] [--stdin]
```

| Key | Encoder |
|---|---|
| Right / Down / mouse wheel down | turn clockwise |
| Left / Up / mouse wheel up | turn anticlockwise |
| Enter / Space / click on the screen | press; hold for 0.5 s for a long press |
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

### Scripts

`--script` plays encoder actions, separated by spaces:

| Command | Action |
|---|---|
| `fwd[:N]`, `bwd[:N]` | turn N steps |
| `press` | short press |
| `long` | long press |
| `wait:MS` | pause |
| `trig:N` | 10 ms pulse on trigger input N (1, 2) |
| `gate:N=MS` | trigger input N high for MS milliseconds |
| `cv:N=VALUE` | set CV N (1-8, see above) to VALUE (0-4095) |
| `shot:FILE.png` | screenshot of the display |
| `winshot:FILE.png` | screenshot of the window, panel included (not with `--headless`) |
| `state` | the firmware's state as JSON (`TH> state {...}`) |
| `quit` | exit |

The encoder commands and `state` are the firmware's test harness
(`components/testharness`), which a test build of the module runs from its serial
console. `--stdin` reads command lines from standard input and answers like the module
does (`TH> ...`, then `TH> done`), so `tools/testharness/th.py` drives either.

```sh
# open Settings and take a picture of it, without a window
straempler-sim --headless --script "wait:2500 fwd:4 long press shot:settings.png quit"

# play slot 1 for half a second and record it
straempler-sim --headless --wav out.wav --script "wait:3000 gate:1=500 wait:1500 quit"
```

## How it works

`main/main.c`, `components/{ui,menu,util,helix,audio}` and the TFT library's drawing code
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
| WiFi, web server, freesound | `src/hw_stubs.c` (stand-ins until step 3) |

Differences to keep in mind: all tasks run truly in parallel and priorities are
ignored; timing is not the module's (the audio engine always keeps up here, so CPU
overload on the module does not show);
the host is 64-bit, so code that assumes 4-byte pointers misbehaves here (the sanitizers
report it). Such code is a bug in the firmware, not in the simulator.
