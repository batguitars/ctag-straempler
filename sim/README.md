# CTAG Strämpler simulator

Runs the module's user interface on a Linux desktop: the real menu code, display
drawing (same fonts and layout, pixel for pixel), encoder handling and SD card file
system, built from the firmware sources unchanged. It is meant for working on the menus
and file handling without flashing, and runs with AddressSanitizer and
UndefinedBehaviorSanitizer, which report memory and arithmetic bugs immediately.

**Status (step 1 of 4):** display, encoder, SD card. Not simulated yet:

| Part | Now | Planned |
|---|---|---|
| Audio engine, CV/gate inputs | parameter changes are accepted and discarded | step 2: sound output, CV sliders |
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
               [--no-wifi] [--headless] [--script CMDS]
```

| Key | Encoder |
|---|---|
| Right / Down / mouse wheel down | turn clockwise |
| Left / Up / mouse wheel up | turn anticlockwise |
| Enter / Space / left click | press; hold for 0.5 s for a long press |
| F12 | screenshot (PNG) |
| Esc | quit |

As on the module, a **long press** opens a menu in the top bar and goes back; a short
press selects.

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
| `shot:FILE.png` | screenshot |
| `quit` | exit |

```sh
# open Settings and take a picture of it, without a window
straempler-sim --headless --script "wait:2500 fwd:4 long press shot:settings.png quit"
```

## How it works

`main/main.c` and `components/{ui,menu,util,helix}` and the TFT library's drawing code are
compiled as they are. Underneath them the simulator replaces:

| On the module | In the simulator (`sim/`) |
|---|---|
| FreeRTOS | `include/freertos/`, `src/freertos_sim.c`: tasks, queues, semaphores, timers and event groups on pthreads, at the firmware's tick rate |
| ESP-IDF (log, esp_timer, heap_caps, ...) | `include/*.h`, `src/esp_sim.c` |
| TFT over SPI (`tftspi.c`) | `src/tft_sim.c`: a framebuffer, shown by `src/main.c` (SDL2) |
| Encoder GPIO (`drivers/gpio.c`) | keyboard/mouse/script -> the same `EV_ENC1_*` events |
| SD card (SDMMC + VFS) | `src/sdcard_sim.c`: ESP-IDF's FatFS on a disk image; `fopen("/sdcard/...")`, `stat`, `opendir`, ... are redirected to it with the linker's `--wrap` |
| Audio, WiFi, web server, freesound | `src/hw_stubs.c` (step 1 stand-ins) |

Differences to keep in mind: all tasks run truly in parallel and priorities are
ignored; timing is not the module's (the audio engine's CPU load does not exist here);
the host is 64-bit, so code that assumes 4-byte pointers misbehaves here (the sanitizers
report it). Such code is a bug in the firmware, not in the simulator.
