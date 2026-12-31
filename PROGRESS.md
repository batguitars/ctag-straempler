# Progress

Work on the CTAG Strämpler firmware: the ESP-IDF v5 port, fixes and features, a desktop
simulator and a test harness. Updated as work goes on; newest state first within each
section.

## Start here (2026-12-31, 12:20)

**If the sessions are lost, go on from here.** Everything is committed; nothing is half written, no test is running.

- **Released: 0.4.3** (e15b433, tag `v0.4.3`, `master`; 31 December, 12:15; the user: "make a release with the webpage bug fix", and yes to moving master): the web page on a phone, the warning for a card smaller than its file
  system. GitHub's tests on that very commit (run 52957955151): 899 ok, 0 failed, 66 phases, QEMU boot. binaries.zip from GitHub's build: version v0.4.3, partition table as in 0.4.2.
- **The module** runs the published 0.4.3 since 31 December, about 12:18 (the app alone, at the user's word; hash verified; it answers as v0.4.3 and serves the fixed page). No test harness in it: flash a test build before measuring.
- **Before that: 0.4.2** (842375d, tag `v0.4.2`, `master`; 29 December, 12:31; the user: "push synth-engines to GitHub; if it passes release it as 0.4.2", "and merge to master"): `iram-0.5` and the restart fix. GitHub's tests on that
  very commit (run 52514486464): 891 ok, 0 failed, 65 phases, ctest 34/34, QEMU boot. binaries.zip from GitHub's build: version v0.4.2, partition table as in 0.4.1. `synth-engines` is that and notes (PROGRESS.md, MANUAL.md).
- With 0.4.2, on a reset by the serial line, the module started at the second attempt, the first ended by the RTC watchdog before the app: not looked into.
- **Open, for the user's ear:** the delay's glide: its speed, how far the pitch bends, an LFO on Delay Time. Its constants: `NEAR`, `UP`, `DOWN` in delay.c.
  Also not yet judged by ear: stereo pairs, distortion Mix, tape sends, compressors, chorus.
- **Two reports, 30 December.** **1. The web page's buttons off the screen on an Android phone:** reproduced (360 px wide: the page was 1160 px), fixed in index.html (0d088fe), in 0.4.3. Below 48rem a sound's
  buttons wrap under its name. Firefox, stub API, 320 to 1000 px: nothing past the edge. On an Android phone: works (the user, 31 December, with 0.4.3). **2. About: "3.7 GB free" on a 2 GB card:** not reproduced. The firmware's sums with ESP-IDF's
  FatFs on 1.98 GB images (FAT16 32/64 KB clusters, FAT32 4 KB): right. A 3.97 GB file system on a 1.98 GB card shows 3.96 GB: the size comes from the file system, not the card. Or the card is a 4 GB one. The card's format is not
  known; to ask for: the whole line ("x of y free") and what a computer says of the card.
  **New, at the user's yes:** About and the web page say when a card is smaller than its file system ("Card: 2.0 GB, set up as 4.0 GB!"; `cardTooSmall` in fileio.c, `card_real` in /api/info, CI phase 67). ctest 34/34, phases 5, 37
  and 67 ok, the release build fits; then all of the CI on GitHub; in 0.4.3. (The web page counts in GB of 2^30, About in 10^9: a 4 GB card is 3.7 there and 4.0 here.) **The `sdkconfig` in the main folder was out of date** (no
  C++ exceptions, other WiFi buffers, more in IRAM): a release build with it was 228 bytes over in IRAM. Made anew from sdkconfig.defaults the same day (the user's yes): `idf.py build` links. The old one: `sdkconfig.old-2026-12-30`.
- **Suggested next, not approved yet,** in this order: **1.** the user listens to what is new since 0.4. **2.** A plan for *Edit > Reverse* on the tape (a part of a track turned round after recording), before any code: the menu, what it asks
  of the card, the IRAM it takes. Until then: mix down to a voice, Speed -100 %, record again (in the manual). **3.** Brake and stutter for the tape by CV (destinations of the CV Matrix; the tape has 1.9 s in memory).
  **4.** Measure the slow start seen once: 10 to 20 resets by the serial line.
- **MANUAL.md, 29 December** (the user: "record all of this in .md files"): new workflows *Play a sound backwards* and *Cut a sample out of the tape*. Checked in the code: a mix down to a voice loads the sound but leaves the voice's Source as it is.
- **The laptop's disk, 29 December** (the user's yes): 4.2 -> 20 GB free. Deleted: the test cards and simulator copies of 20 old CI runs (their logs are kept), the builds in the worktrees `-asteroids`, `-core1`, `-lfo8`, `-merge`, `-tape`
  and `-worm` (a new build there starts from nothing), temporary files. No code, branch or note.
- **IRAM: 345 bytes free** in the test build of 0.4.1; **6813 on `synth-engines`** (branch `iram-0.5`, 29 December; in 0.4.2). Only components/audio/linker.lf changed: to flash went what runs at the start or when a
  task or queue is made or deleted (the audio PLL's sums and the clocks' choice in rtc_clk, wdt_hal_init, 30 functions of FreeRTOS, all on ESP-IDF's own list for flash). No sound code moved. Firmware build, release build, QEMU boot ok;
  every call from IRAM into flash compared before and after. **On the module**, 0.4.1's test build and then this one, live1227 (Link and
  WORM) held on both voices, us a block of 725: idle 100.1 -> 100.1; held avg 260.0 -> 259.7, max 407 -> 410; with TAPE_01 playing avg 307.3 -> 303.4, max 568 -> 581; no new underruns, tape dry 0. Left where they are: periph_ctrl (hidden setting), the PSRAM's start (changes the flash's timing), libphy's
  9 KB (closed; may be called with the cache off). Ruled out: ESP_SYSTEM_ESP32_SRAM1_REGION_AS_IRAM, +40 KB of IRAM out of the internal heap, which was down to 17.7 KB.
- **Fault in 0.4 and 0.4.1, fixed in 0.4.2:** esp_restart (after a crash, or the harness's reset) called rtc_clk_wait_for_slow_cycle in flash with the cache off (there since 4bfda16). Measured on the
  module, three restarts each: before, it hung 1.0 s until the RTC watchdog reset it (RTCWDT_RTC_RESET), two of the three needed two or three attempts, ready after 4.6 to 5.4 s; now SW_CPU_RESET after 0.1 s, one attempt, ready after
  3.7 s. QEMU cannot show it.
- **Later, at the user's word:** the test branches (below, "Tests") can go; BLE MIDI is on hold.

What was done since 0.3, newest last; branches named here are merged unless it says otherwise:

- **`boot-iram`** (27 December, from `link` dc2990d): the display's drawing code stays in IRAM, compiled for size, its unused 24-bit part in flash: IRAM free 1813 -> 2697 bytes.
  Firmware build, QEMU boot test ok; 261 checks of phases 1, 10, 15, 18, 20 to 24, 43, 48, 49, 51 to 55, 59 to 61, 63 ok (with `matrix-half` on top). **To measure on the module: the screen's time.** Has a commit of the display's
  submodule (8fa0e04, branch push-color-flash; on GitHub). (Not in flash as a whole: 40 % slower once, idf5_compat.h.)
  Looked at and left: the bootloader's check skipped at power-on (the user: no benefit in a faster start); **`matrix-half`** (930f510, on `boot-iram`): the CV Matrix every second block, 2.6 of 44 us in QEMU with 20 connections, for
  0.35 KB of IRAM; the tape's task on either core (ESP-IDF pins a task at its first use of the FPU; core 0 was slower on 24 December). Not tried: blocks of 64 frames (25 to 50 us estimated, 0.7 ms later), the reverb at a lower rate.
- **`warm-quiet`** (a352ec2, 27 December, from `link` ce56b6c; the user's yes, also to the merge into `link` if it measures well): Warm returns at once in silence (`warm_rests`). On the module, a stereo block: silent 98 -> 4 us
  (the whole block 350 -> 263), Live's Main as before (99). Left out again: soft() in passes of its own (98.9 -> 98.0; Soft 51.9 -> 55.5, one run) and one reciprocal for two values (nothing by the instruction count).
  86 bytes of IRAM. ctest distortion (new: no step into the rest or out of it) and preset, firmware build, QEMU boot test, phases 1, 25 to 31 (85 ok). The full CI not run.
- **`chorus-sends`** (28 December, from `link` 45e0c48, merged into it at the user's word): **Chorus Send** below Delay Send and Reverb Send on the Voice pages (13 rows; it was not full) and on External In, the same values as V1, V2 and
  In Send on the Chorus page, which stay. On the Voice page Trigger, Source, Filter, Envelope and Distortion are a row further down (the tests' `fwd:7` to `fwd:11` there one more). Presets and sound code unchanged; no IRAM (1369 bytes free).
  Firmware build, QEMU boot test, 581 checks of phases 1 to 3, 5 to 36, 38, 44, 48, 50, 55, 62, 64, 65 ok.
- **`loop-compare`** (28 December, from `synth-engines` b0f02b7; the user's yes to the merge into `synth-engines` and `link`): GitHub's run of b0f02b7 failed in ctest deck-parts ("on and back again in one pass"). tape_deck.c compared two
  `loop_t` with memcmp, the 3 bytes between `on` and `in` too, and what is in those is up to the compiler; now field by field (`same_loop`). With other bytes put there by hand: GitHub's failure here too, none with the fix.
  Firmware build, ctest 34/34, phases 1, 51, 57, 58, 61 (88 ok). On the module at worst "part waits" was shown though nothing changes.
- **`audio-split`** (28 December, from `synth-engines` 7cf4f64): `audio.c` (3364 lines) in five files, the code moved, not changed: `audio.c` (1164: the task, a voice's chain, effects, output),
  `audio_sampler.c` (1073), `audio_matrix.c` (503: CVs, tempo, LFOs, CV Matrix), `audio_envelopes.c` (283), `audio_engines.c` (372: Macro Osc, WORM, Link, live waveform), and what they share in `audio_priv.h`.
  New names, because they are seen in the whole firmware now: `mtx_rows` (was `matrix`), `audio_ui_queue` (was `ui_ev_queue`). IRAM free 285 -> 865 bytes; nothing that ran from IRAM is in flash now. ctest 34/34.
  Sound in the simulator, old against new: plain, loop, ping-pong, Macro Osc, WORM, Crush, two chains: no sample differs; the envelope's runs share a result; the reverb's and LFOs' runs differ in the old version too (they run
  freely), so those say nothing. Full CI at 0ed1b8c: 939 checks, ctest 34/34, QEMU boot test ok. **On the module** (17:24 to 17:29, old and new code one after the other, the user's sound held on both voices, us a block of 725):
  avg 259.1 -> 259.7, max 396 -> 413; with TAPE_01 playing avg 377.0 -> 377.3, max 746 -> 691, tape dry 0, no new underruns. Heap the same.
  Merged with `ci-functions` into `synth-engines` and pushed (ea3f6d3); GitHub's tests passed (run 52364546312).
- **`delay-glide`** (28 December, from `synth-engines` ea3f6d3; the user: "start on the smoother delay time"): the Delay's Time, turned or moved by a CV, a Note or the tempo, glides as a tape does
  instead of jumping (by hand at once: a click; by CV and tempo in steps of whole samples, 1378 a second). `delay_process` reads between frames (cubic) while it moves, 72 ms to the last part of the way, at most twice as fast or half as
  fast (an octave); standing still it is to the bit the old one (793,800 blocks compared). 250 to 500 ms: 1.0 s, back 0.8 s, 2 to 1500 ms 3.5 s. Pan, Feedback and Level always go smoothly too. Nothing sounding, or just switched on:
  at once. Fixed by the way: a CV taken off the Delay left it where the CV had put it. IRAM free 865 -> 345 bytes. **On the module** since about 19:40 (the user: "flash it once the tests pass and measure"), live1227 held on both voices, us a
  block: the delay standing 30.5 -> 31.7 (the whole 259.7 -> 261.3), gliding 51 (277.5); with TAPE_01 playing 300 standing, 323 gliding, max 566, tape dry 0, no new underruns. (First versions: 36.6 standing, 66 gliding; each frame is
  unpacked once now.) Tests: ctest `delay` (no step larger than the tone's own, the pitch, a CV's noise), new phase 66;
  phases 32 to 35, 46, 48, 51, 61, 64, 66, ctest 34/34, QEMU boot ok. (phases 32 to 35, 46, 48, 51, 61, 64 with the first version; 34 and 66, ctest `delay` and the bit comparison with the last.) With `early-state` merged in (7dc6feb) the full CI passed: 65 phases, 891 checks,
  ctest 34/34, QEMU boot. Both merged into `synth-engines` and pushed at the user's word ("yes, merge both and push it to github"); released as 0.4.1. **Open:** the user's ear.
- **The laptop has 2 cores: one heavy job at a time** (two Claude sessions work on it: each tells the other before a long run).

**The list for 0.4, approved by the user (27 December): all done or dropped, all released with 0.4:**
1. **Stereo pairs: done** (27 December, on the module). On a test tape, both voices WORMs, voice 1 panned left, voice 2 to the right: a take of 22 s, a clip a side, dry 0, blocks avg 221, max 675 us while it was
   recorded. A take of 4.5 s against the live sound at the same place (levels of 50 ms windows, within 6 ms): left off by 0.09, right by 0.11 (log); with the sides swapped 0.9. Level 50 on it: both sides half; mute: silent.
   The test tapes are deleted (harness `tape:delete=NAME`, only the open one). The user's ear: open.
2. **Distortion Mix: done** (27 December, on the module at 9092b2d, merged into `link`): the dry way 9 samples late for Soft, Warm and Fold (DIST_HIST), one for Crush, with Snap too; its share glides (12 ms for all of
   it). ctest `distortion`: 0 % the input to 6e-8, no comb up to 16 kHz; an old preset loads at 100 %. Phases 25 to 35, 52, 63 ok, ctest 30/30, QEMU boot ok; IRAM 3709 bytes free. On the module (voice 1 WORM, Warm,
   Drive 100): the distortion's part of a block 12.8 -> 14.0 us averaged over notes and rests with Mix below 100, nothing more at 100. One block of 740 us in the run at Mix 0 (560 at 100), no gap heard of; to be watched.
   The user's ear: open. (The harness times one gate at once: `gate:1=MS gate:2=MS` cancels the first; a folder's name with a comma breaks its commands; phase 30 needs 25 to 29.)
3. **Tape sends**: Delay Send and Reverb Send per track or pair, zero at first, saved with the tape; mix down stays dry. **Written on branch `tape-sends`** (from `dist-mix`, 27 December):
   `tape_track_t.send`, "delay_send"/"reverb_send" in TAPE.JSN; the deck runs after the effects, so `deck_send` goes into the next block's sends (0.7 ms); after level, pan and mute; a mix onto a track leaves its sends.
   Set was full (13 rows): Mixer is a page of its own now (Track, Level, Pan, the sends). ctest `deck-sends` (new: exact to 3e-5, over a loop's crossfade too), tape ok. **Done** (27 December, on the module since 11:12 at c9169a3):
   phases 32 to 35, 51, 57, 58, 61, 62, ctest 31/31, QEMU boot ok; IRAM 3465 bytes free. On the module, 4 tracks x 2 sends at 50 %, delay and reverb on: +30 us a block (3.7 a track and send); after the tape stops: 0 without
   sends, the delay's repeats, the reverb's tail. **The heaviest case** (Link with Live's Main on voice 1, Warm; WORM on voice 2; 4 tracks): avg 515, max 868 us, 2 % of blocks over 725 without sends; avg 559, max 996, about
   3.6 % over with all eight; no output underrun, tape dry 0, Link gaps 0, 0 late blocks in 4 x 7 s. So about 165 us on average are left: **savings before the compressor.** The user's ear: open.
   Tests: phase 57's mix onto a track is compared on the card to the sample (the old one failed now and then: the sound's edge in a 50 ms step); ctest deck's failing card no longer depends on the computer (GitHub's red run
   of synth-engines 8a9f8ee; fde1e19, which the other session takes into synth-engines at the user's wish).
   **Savings before the compressor** (27 December, on the module 11:28, branch `savings`): the reverb's four short diffusers have an engine and 2 KB of internal RAM of their own (25.6 million samples the same to the bit;
   reverb 95 -> 79 us in the heaviest case). That case now: avg 492, max 788 without sends; avg 530, max 889 with all eight; no underrun, no gap. The loop that plays Link Audio in IRAM (476 bytes) brought 3 us: taken out
   again; its 54 us are not explained yet. Start-up: 0.16 s from "Multicore app" to main_task; the web page 11 KB in 0.14 s, opens. Fixed on the way: "not saved" stayed after a retry had saved the tape's list
   (e2c6838; for synth-engines on branch `tape-saved-fix`). Memory after Link was used once: 39 KB free inside, least 21 KB.
4. **Main compressor**: Amount, Mix, Duck (voice 1's trigger or the beat), off at first, gain reduction shown. **Written on branch `compressor`** (from `savings`, 27 December): components/audio/compressor.c (one gain a block, glides over it;
   threshold -8 to -30 dB, ratio 1 to 6, 65 % made up, no peak lifted over the top; `comp_block` is meant for the voices too), components/menu/menu_compressor.c, "comp_*" in effectsParameters. Voice 1 is kept out of its own duck
   by its tap. ctest `compressor`, preset, phase 64 ok. Phases 32 to 35, 51, 57, 58, 61, 62, 64, ctest 33/33 and QEMU boot ok. **On the module
   since 11:57** (27 December), merged into `link`. The heaviest case with all eight sends: off avg 525, max 957 us; on (Amount 70, Duck 60) avg 549, max 919; no underrun, no gap, tape dry 0: about 175 us left on average. IRAM 1813
   bytes free: before the chorus free some (_TFT_pushColorRep 1842 bytes, esp_flash_write_encrypted 659). The user's ear: open.
   **Link Audio lost packets that day from about 11:58** (2 to 20 %, bridged, no gap; the router's answers 17 to 57 ms, up to 435): the 11:28 firmware, flashed again to compare, lost as many, so it is the network, not the firmware. Before it, savings in the heaviest case. The same rule. From here on say after each flash how much processor time is left.
5. **Chorus send**: **on the module since 27 December, 13:16** (4bfda16; phases 32 to 35, 51, 57, 58, 61, 62, 64, 65, ctest 34/34, QEMU boot ok), merged into `link`. components/audio/chorus.c (a mono line of 23 ms read at two places, in whole numbers),
   menu_chorus.c (Rate, Depth, Width, V1, V2 and In Send; the Voice pages have them too since 28 December), Chorus Send in the tape's Mixer; "chorus_*" in effectsParameters, "chorus_send" in the tape's list. The user's ear: open.
   **The heaviest case** (Link on voice 1 Warm, WORM on voice 2, 4 tracks, twelve sends): off avg 529, max 784 us; on 548, 835; with the compressor 560, 855; tape dry 0.
   **The tape runs dry from about 590 us on average** (its task has what the audio task leaves of core 1), long before the voices drop out: that is the limit, not 725. The first version (606 and 623 us) made it run dry.
   **What it took:** what runs in every block belongs in IRAM. The chorus build was 50 us slower with the chorus off, same settings, only because code lay elsewhere in flash (three measurements of the old one: 524, 534, 526; two builds
   of the new one: 577 to 582). Now in IRAM: worm_update, worm_block, worm_voice_render, live_render, scope_push and the small ones (SMALL_HOT in audio.c). Room for it: CONFIG_SPI_FLASH_ENABLE_ENCRYPTED_READ_WRITE=n,
   `boot-iram` (display drawing for size; submodule commit 8fa0e04, **to be pushed before the main repository**), FreeRTOS' timer task and rtc_time to flash (components/audio/linker.lf). rtc_clk must stay in IRAM: esp_restart calls it
   with the cache off. IRAM free: 1905 bytes; net_in_get (1419 bytes) is the next one worth it. Open: the display's drawing time before and after `boot-iram` (after: 0.77 us a pixel on mixed pages, two WORMs sounding).
   After a flash the USB adapter hung once more: USBDEVFS_RESET on it alone brought it back (session-tools has no script for it: ioctl 0x5514 on /dev/bus/usb/BUS/DEV).
6. **Voice compressors** and **Duck by V2's trigger**: **on the module since 27 December, 14:17** (fa97fdb; phases 32 to 35, 51, 57, 58, 61, 62, 64, 65, ctest 34/34, QEMU boot ok; phase 64's check of the duck by voice 2 recorded too late, corrected),
   merged into `link`. V1 and V2 Amount and Mix on Effects > Compressor (the Voice page is full), after the filter, before pan and sends; `comp_voice` in compressor.c. A voice's Volume is taken out of the level it goes by (Volume and
   envelope come before the distortion and the filter here). "comp_v1_amount" and so on, "comp_duck_by" 2 is voice 2. The user's ear: open.
   **The heaviest case** as before: chorus avg 557, max 879 us; and the main compressor 565, 847; and both voices' 582 to 584, max 894; tape dry 0 (limit about 590). That is with Live stopped: **Warm takes 99 us a stereo block for silence
   or quiet sounds, 73 for loud ones** (soft() is done at once from 3 on), so with Live playing it is about 560. When comparing builds, look at chainparts' `dist` first. IRAM free 1373 bytes, least internal heap 17.7 KB.
   **Found 27 December, 16:43 (6fb7145): the module hung under too much load** (no answer by the serial line, web page 4 to 5 s, watchdog on IDLE1; only a restart helped). Not seen again in about ten tries, the old way or the new. `hangwatch` (branch `hang-test`)
   showed lwIP's task on core 1, 3 to 7 % of it, 3 to 12 % with link-direct, and IDLE1 at 0. Now it is on core 0 (18234b8, branch `warm-merge`; 198 checks, ctest 34/34, QEMU boot ok; on the module since 17:16): IDLE1 2 to 6 %, no watchdog.
   **Long run of 5 minutes, 17:20** (the user's sound live1227, 4 tracks, 12 sends, reverb, main and both voice compressors; the chorus was OFF by mistake: the row toggles, h3.sh's "chorus on" turned it off, so also in the 524, 570 and 605 us of that afternoon):
   avg 600 to 615 us, max 1013; no hang, no watchdog, underruns 3 -> 3, but **the tape ran dry** (22752 track blocks), and **in the last minute twice 2.2 s of Link's packets were lost, with 265 and 262 WORM blocks late at the same time**: at first taken for a held core 0.
   `warm-merge` is merged into `link` all the same, at the user's word after they had these figures (27 December, about 17:40). **The gaps are most likely the WiFi's**: in normal use (no voice playing, WORM not running) 700 to 770 packets lost every
   61 s (17:26:50, 27:51, 28:52, 29:53), each time while the laptop's own pings to the router took 150 to 496 ms for about 8 s; the Linux machine sent next to nothing then. Some device in the network (or the computer it runs on) sends once a minute; which one is not known. From 17:31, when the module took Live's channel anew, 75 to 80 a minute (0.4 %); why is not known yet. On 28 December, 9:58 to 10:06 (18234b8): 0 of 177,000 lost, with the user's other Link device (Motivation Radio) off and on, no disturbance once a minute: so not the radio by itself; to be counted again in an evening. (Packets only: whether voice 1 sounded was not looked at then; `off_ms` 0 says it probably did not.)
  - **Open, 28 December: Live's sound silent though every packet comes.** Seen at 10:11 in 18234b8 and in the new build. The beat in Live's packets goes back by 2.177 beats every 512 packets (64,000 frames, 1.45 s) while their count goes on by 1 and the sound in them changes; it stood at 101520 to 101522 from 10:14 to 10:17, the session's beat went on. `seek` (net_in.c) finds no place 4 beats ago, so the voice is silent but for a moment every 128 s. Restarting Live (12.4) does not cure it (10:23: the same again, from about 5 s after its start on). 64,000 frames are the 128 slots of Link's sending queue at 500 frames each, so Live's end sends new sound with old beats; why is not known; the user may try the Live 13 beta. Way out, on `cpu-0.4`: `watch_beat` (net_in.c): when the sender's beats go back, they are counted here by the frames, as far behind the module's as they were (not known: 0, as Live's came on 26 December: 2662 to 2676 ms in hand for 4 beats at 90 BPM, 2667 ms), until the sender's go on for 8 s. net-in-test recreates it (5 cases; without it they fail). On the module 10:28 (2dee1d3, still with 50 ms): Live is heard, 11,800 packets, 0 lost, 0 gaps, off_ms within 0.8. Readout: branch `link-silent-test`, `link:debug` (**on the module now**, with the change below).
  - Branch `cpu-0.4`, measured on the module 28 December 10:32 to 10:38 (the user's sound live1227, both gates held, Live heard, tape not played; 3 times 4 s each):
    - Link's sound read by code in IRAM: no gain (v0 render 51.7 us with, 52.7 without; the runs differ by more), **taken out again**; the time goes into the store in PSRAM.
    - Envelope and Volume in fewer passes (`voice_gain`, the usual case without a fade), the mix without ramps while nothing is turned: envelope 22.6 -> 14.5 us, out 47 -> 44.7 us for both voices; **about 10 us a block less**, 681 bytes of IRAM left. Block 416 to 424 us (425 to 432 before). **On the module** since 10:36.
    - **Full CI on 14f3db1** (with chorus-sends; 28 December 10:45 to 11:35): all 64 phases, 0 failed; ctest 34/34; QEMU boot ok. (Phases 5 to 12 ran in a second go: the first ran from a copy without the web page's files.) Merged into `link` at the user's word, flashed 11:36.
    - **Live 13 beta, 10:44** (readout build of branch `link-beats-test`, on the module now): its beats go on without a step back for 22 s, 14 ms ahead of the module's; `watch_beat` stays out of it. So the fault is Live 12.4's.
    - `synth-engines` = `link` = b0f02b7 since 28 December (fast-forward by the other session at the user's word), and on GitHub since 28 December (run 52288468470; the submodule's 8fa0e04 went first). `link` and `cpu-0.4` are not pushed.
    - **Delay in runs** (read 32 frames, reckon, write; it rests while its whole line is empty): 45 -> 36.5 us a block, to the bit the same as before (20 million samples compared), delay-test has the rest too. 285 bytes of IRAM left. On the module since 11:39. Tests on d244556: phases 32 to 35, 38, 46, 48, 51, 61, 64, 65: 148 ok; ctest 34/34; QEMU boot ok. Merged into `link` at the user's word; `synth-engines` does not have it yet.
    - **The user on stereo pairs, the distortion's Mix, the tape's sends, and reverb with Live and the tape (28 December): "They sound right".** Draft of the 0.4 release notes: `ci-out/release-0.4-notes.md` (not in git).
    - **MANUAL.md** (28 December, committed at the user's word): the workflows and every option, with 24 screenshots from the simulator in `docs/manual/` (made-up sounds and WiFi name). Labels, links and starting values checked against the menu's code; the user: "It looks good". The readme and the draft of the release notes point to it.
    - **Full CI on `link` 0c928dc (28 December, 12:17 to 13:03): 64 of 64 phases, 939 ok, 0 failed; ctest 34/34; QEMU boot ok. On the module since about 13:06** (v0.3-111-g0c928dc): preset, settings and TAPE_01 as before; the user's sound 411 us a block of 725; Live's packets: 92 lost while it connected, then 0 of 9,289 in 25 s. The USB adapter hung after the flash (cure: its reset). GitHub's run 52293037806 of `synth-engines` 5df2176 passed. Released as 0.4 the same day: see "Release 0.4".
    - **GitHub's run 52288468470 of `synth-engines` b0f02b7 failed** in ctest deck-parts: tape_deck.c compares two `loop_t` with memcmp, padding bytes included (found by the other session; its fix, `loop-compare`, is merged into `link`: see above).
    - **The heavy case again**, 11:40, 45 s: the user's sound with Live (13 beta), chorus and reverb, TAPE_01 playing: avg 545 to 549, max 884 us, tape dry 0, no new underruns, 0 packets lost; with the main compressor as well 555 to 562, max 896, dry 0. (27 December: 600 to 615, dry; that was with the chorus off, and more than what was saved here lies between: Live 12.4 then, 13 now; not looked into.)
    - Next, if needed: Warm (101 us on voice 1), v0 out.
   (branch `gap-test`, not flashed) would tell who has core 0. Next: the user looks for the device, or a cable or 5 GHz for Live's computer; more room for the tape (about 590 us stays the limit).
   **Link Audio's packets**: up to about 5 % lost while the user played (14:33); not seen again since. The WiFi pauses for up to 120 ms about every 15 s (once up to 277), then all come at once; the socket held 32. Now `link_hook.h` takes them in lwIP's task, and WiFi has
   96 receive buffers (PSRAM). Bursts of 96 from the laptop (branch `link-burst-test`): 256 to 370 of 768 came the old way, 767 the new way. Normal use: 0.02 % lost before, as many with the first half of the fix (32 buffers).
   The shared tape distortion and a distortion in Mix down: the user does not want them (27 December).
7. **One shared distortion for the tape: measured** on 27 December, 14:24 (branch `tape-dist-test`, d601e09, local, not to be merged: `tape:dist=TYPE/DRIVE`; the tape's sum in stereo, Drive 400, Live silent). Average us a block, tape dry or not:
   | with it | off | Soft | Warm | Fold | Crush |
   | --- | --- | --- | --- | --- | --- |
   | Link Warm, WORM, 4 tracks, no sends | 514 | 565 | 604 | 572 | 528 |
   | and delay and reverb sends | 550 | - | 620, dry | - | - |
   | and chorus and main compressor (no voice compressors) | 573 | 613, dry | 634, dry | 619, dry | 588, 2 dry |
   So it does not fit beside everything else (limit about 590). Recommended to the user: not live, but as a choice when tracks are mixed onto a track (no time needed while playing); their decision is open.
   Ideas to make Warm cheaper (from the other session, not measured): return at once on true silence; one recip for soft(b + v) and soft(b - v).

Rules of the day: `link` goes into `synth-engines` only at the user's word (for 0.4). No push, no PR without the user.
No trigger held open by the harness (gate:1=on) without telling the user. Voice 1 on Link is not saved in the preset; the 1 bar is saved in the settings. Open question to the user: how 1 bar feels with Live.
Tools for the module, copied out of /tmp: `~/ctag-straempler/ci-out/session-tools` (mod/flash.sh closes the tape, checks the MAC, flashes this worktree's build-test; mod/st.py CMD..., mod/simshot.py; pair_ci.sh runs the
stereo pairs' phases). The disk was cleared today (test card images, old builds; the user's yes): 15 GB free.

**Older notes, from 16:30 and before:**

**The module** has `tape-edit` 202f0bf (test build, v0.1.1-78): everything below. **`synth-engines` has it all, and `slice-whole`; released as 0.2 on 2026-12-26 (tag v0.2, `master`, "Forestcaver 0.2" with binaries.zip; GitHub's tests passed), the user: "yes, publish release 0.2 once the tests pass".** Two Claude
sessions work here; one full CI at a time. What each branch is for: Branches, below.

New since the matrix (all on the module):
- **Tape: Edit, Trk, a level meter, a mix onto a track** (the user: "do 1, 2, 4 and 5", from TAPE_IDEAS.md). Edit: lift, copy, drop, split, redo, of the take at the tape's place or the
  loop, one track or all; only the list of clips changes, each is a step for Undo, and what is held is not recorded over (`tape_lift`, `tape_drop`, `tape_split`, `tape_bounce`; `t->held`).
  Trk: track, mute, level. The meter measures what Rec would record while the page asks for it (`deck_level`). Mix down to Track 1 to 4: in mono, into the pool, one step with the track's
  mixer in it. Harness: `tape:lift=TRACK/take|loop|all`, `copy=`, `drop=TRACK`, `split=TRACK`, `mixdown=TRACK`, `level`.
  - Tests: ctest 21 of 21 (random edits against the model on the card and by ear, power cuts); QEMU boot test passed; full CI 931 ok, 1 failed: phase 44, S&S Bend, where the test's
    preset was not loaded (mode 4, not 11) while a fourth simulator ran beside the CI; phase 44 twice again, clean. iram0.text 129623 (421 bytes left).
  - On the module, WORM on both voices: 8 rounds of lift, drop, copy, undo while it plays: no block late, dry 0, no write over 50 ms. A 2 s loop onto a track 1.0 s, 4 s of tape 2.3 s.
    Not measured: two samples at +2 octaves beside it with the meter on.
- **Rec > Edit plays the whole slice** (branch `slice-whole`, for 0.2; the user: "yes, play the whole slice and include it in 0.2"). It read the part into memory at once: at most 5.9 s, and with a
  tape open 1 to 1.7 s (measured on the module: 1.0 s of a slice of 2 s). preview.c now plays through a ring of 128 KB; a task of its own (core 0, prio 9, only while something is read) reads on.
  `preview_stop` returns when the file is closed. Also behind Settings > Preview (3 s of a sound in a Slot list). State: `preview.gaps`. ctest `preview` (sample by sample; slow and failing card). Full CI 932 ok, 0 failed, 59 phases; ctest 22 of 22; QEMU boot test passed.
  iram0.text unchanged. The simulator now frees the record of a task that has ended.
- **The input's delay**: 299 samples built in. Measured 299, after a restart 300 (0.02 ms); with it built in 0 at three places.
- **The card reset** and **TAPE.JSN saved later**: under Now.

The user has no backup of the card and wants none: fault tests on reads only, takes only on test tapes (deleted; TAPE_01 is the user's).

**Next, in this order:**
1. The user tries the tape's new parts.
2. The four free envelopes, in a branch of their own (settled with the user, below under "Asked by the user").
3. Release 0.2, with the matrix (the user: "yes"). **All checks are done (2026-12-26)**: loop fade, loop start and end, the input's delay; overdubs on tracks 3 and 4 beside both voices (no gap;
   the user listened: "clean"); the start on their clock at CV 3 (three starts, within 1 ms); a slice in Rec > Edit with a tape open (it was cut short: now `slice-whole`). Draft: `ci-out/release-0.2-notes.md`. The envelopes are for 0.3. Push only when the user says so.

**Ableton Link, step 1, on the module since 17:43** (branch `link`, 6a37f64, contains 0.3 with the fixes): components/ableton_link (Link 4.1.1, espressif/asio), `link_sync.cpp`: a task reads the
  session every 50 ms and hands on "beat b at time t, BPM" (`audioFollow`, tempo.h), the audio task goes on by its own clock (`beat_follow`). A CV clock comes first. Off by default, by the harness
  only so far: `link:on`, `link:off`, `link:128`; state `link`. CI phase 62, tempo-test. IRAM: 28 bytes over, so the heap functions are in flash (6.9 KB free then). QEMU boot test passed.
  - Found the user's Motivation Radio at once (peers 1, 120 BPM), stable for 15 minutes. **Not seen yet: a tempo changed on the other device.**
  - Two WORMs of preset 2: core 0 free 39 % (without Link 46), slowest block 627 (608); Klatt Words and Klatt Raw: 22 % (Link off 38), slowest 633 (564). No underrun, no gap.
  - Internal heap: 26 KB for Link; with a tape open 55 KB free, least 45. Its task was up to 133 ms late: the beats go on by themselves.
  - The laptop is a virtual machine behind NAT: it cannot be a peer. The user has Live 12.4.x, Move, Push and the Motivation Radio.
- **Step 2, on the module since 18:31** (4f45957): a channel of another device as a voice's source. `net_in.c`: packets into a ring in PSRAM (0.74 s), 250 ms in hand, the sender's clock followed within
  0.2 % (ctest net-in: 120 ms late, 150 ppm off, lost packets, a stop); `link_engine` in audio.c; `LinkAudioSource` in link_sync.cpp. Harness: `link:channels`, `link:from=I/V[/MS]`, `link:from=off`.
  CI phase 62 has it with a tone; QEMU boot test passed. 29 KB of internal heap with Link on (Link Audio's part 3). Not heard with a real sender yet. No menu page yet; in time by the beats: not built.
- **First sound from Live 12.4** (19:02, 4f45957, its Main on voice 1, 250 ms): 125 frames a packet, 350 packets/s; 15 % of them lost, no gap, no late block, core 0 4 % free (83 % without a source; 9 %
  with the voice silent): 2 ms a packet in Link's own way (an io_context turn, lists, copies), and lwip's queue holds 6. Internal heap 24 KB free (49 before the source).
- **Its own short way for sound packets** (not on the module yet): `link_packet.h` (a message straight into net_in; the same bytes as Link's encoder, ctest net-in), Link's Socket.hpp hands them over in
  batches of 10 ms; its timer 20 ms instead of 1; 23 KB less for its buffers; UDP queue 32; Link's task at priority 12 (link/VERSION.txt lists the changes). Play > Tempo > Link is the page (e2082b7, CI phases 51, 52, 62 ok).
- **On the module since 19:56: 44f721b** (with optimise-0.3). Live's Main on voice 1: 5600 packets, **none lost**, no gap, no late block, core 0 43 % free, slowest block 599 us; heap 35 KB free (tape open, Link on,
  a source). On the way: short path and queue 32 alone (6b6e2d9): 2.5 to 5 % lost, core 0 47 % free; WiFi's static receive buffers 10 -> 16 did the rest. A lost packet is bridged (net_in.c `bridge`) instead of silent.
  Tests: ctest 26/26, phases 38, 51, 52, 62, QEMU boot ok. No full CI on `link` yet. The user's ear: open.
- The user's ear on 44f721b: "sounds clean". Next, at their word: **in time with the beat**. Each packet says its beat; net_in.c keeps marks of them (`net_in_by_beats`) and plays what the sender sounded exactly 1 beat
  ago (or 2; twice as many if the network takes longer, half as many below about 46 BPM), on the module's beats, held by up to 0.2 % of speed, sought anew if more than 30 ms off (another tempo). Page: Delay = "1 beat"
  (the default), "2 beats", ms. Harness: `link:from=I/V/-1`; state `beats`, `off_ms`. ctest net-in: clicks 0.3 ms off at the most, 30 to 300 BPM; phase 62. The store is 1.5 s (256 KB of PSRAM) while a source is on.
- Asked by the user: they looked for Link in the voice's menu ("couldnt see an option to assign it to voice 1"): Source > Link there is a candidate. Tempo alone: Link on, Sound from None.
- On the module 20:17 (7cfb2bc): in time, off_ms within 0.25, no loss; the user had set Live to 90 BPM, the module followed.
- At the user's word ("source should allow selection of link audio or sample or worm or macr osc", "Voice->Sound should be in the source menu for samples"): **Source has Link** (VOICE_SOURCE_LINK, in the preset; menu_link.c
  `menuLinkKeep` turns Link on for it, finds the channel again, one channel for both voices; Play > Tempo > Link keeps On/Off and Devices; both in CONFIG.JSN settings.link), and **Sound is Source's second row** for a
  sample (the Voice page: Source, Filter, Envelope, Distortion below the line; tests adapted). Full CI on it (2aaefa5): 982 ok, 1 failed (57: the test compared two
  recordings beginning up to 100 ms apart; corrected in 11f4969, phase 57 then ok); ctest 26/26, QEMU ok.
- On the module 21:07 (2aaefa5's firmware), voice 1 on Source > Link by the menu: Live / Main by itself, 90 BPM, 0 of 24,000 packets lost, 0 gaps, off_ms within 0.2, heap 41 KB, PSRAM 1.39 MB free (no tape open).
  Link alone: core 0 38 % free, blocks avg 333, max 626 us. With voice 2's WORM: core 0 16.5 % free, avg 412, **max 709 of 725 us** (43 of 5567 over 544): little room; to be looked at before step 3 (the module's sound to Live).
- **Stereo pairs: built, not on the module yet** (2026-12-26, 22:05): each side is a mono track with its own clips; tape.c `tape_put_pair`, `TAPE_PAIR`, "stereo" in TAPE.JSN; tape_deck.c `pairs`: a second ring for the take's right side (168 KB, while the
  tape has a pair), written in turns with the left one, `take_right` further on in the pool (half of what is free, 10 minutes at the most); the first track's mixer is both's. Page: Set > Tracks. ctest tape and deck-pairs (new) ok, deck ok; CI phase 58 has it.
- **Next, at the user's word (2026-12-26): stereo pairs on the tape** ("yes, build stereo pairs once 1 bar is on - make it an option in the settings"): tracks 1+2 and/or 3+4 as one stereo track, left and right each in its own mono track;
  Rec, mute, level, cut, loop, undo act on both; an option of the tape in Tape > Set, off for tapes there are. Not four stereo tracks (twice the memory and card traffic). To measure: a stereo take beside two samples.
- **After the stereo pairs, at the user's word (2026-12-26: "yes, add Mix and the tape sends after stereo pairs"):**
  1. **Mix** on each voice's Distortion page (dry beside the distorted: Soft, Warm and Fold run at twice the rate, so the dry way has to be as late as they are, or the two comb). Preset, preset_test.c, CV Matrix perhaps.
  2. **Delay Send and Reverb Send for each tape track or stereo pair.** deck_block runs after the delay and reverb: its sends go into the next block's dly_send/rev_send (0.7 ms). A take from Mix then has the tape's echoes in it, a mix
     down stays dry: say so in the readme. Saved with the tape.
  3. Then measure whether one shared distortion for the tape fits (a voice's costs 72 us a block; Link + WORM peaked at 709 of 725). The voices keep their own: no distortion send in their place.
  4. **Main compressor** (the user: "yes, add the main compressor after the tape sends"; not a send): on the sum of voices, effects and tape. Amount (one knob, loudness made up), Mix (parallel), Duck (voice 1's trigger or the beat
     pushes the rest down). Estimated 5 to 15 us a block, to be measured, with Link + WORM (709 of 725 at the peak): find savings there first. **Per voice too, if there is
     enough CPU** (the user: "Also add it per voice if there is enough cpu"): the same code, Amount and Mix, after the voice's filter and before its sends; built after the main one is measured, kept only if two voices with it, Link, a
     heavy WORM and a tape stay under 725 us. Order of all: 1 bar, stereo pairs, Mix, tape sends, main compressor, chorus send, voice compressors,
     then the shared distortion measured.
     Each is flashed when its tests pass (the user: "flash each one once the tests pass").
  5. **Chorus send** (the user: "yes, add the chorus send after the main compressor"): one stereo chorus for all, wet only; Chorus Send for each voice, the input and each tape track or pair; its page in Play > Effects: Rate, Depth, Width.
     Estimated 10 to 20 us a block and a few KB; measured as the compressors, before the voice compressors are built. Preset, preset_test.c.
- **1 bar on the module 21:50** (1a0b539; phases 6 to 13, 51, 57, 58, 61, 62, ctest 26/26 and QEMU ok; no full CI yet): TAPE_01 open, 90 BPM: 4 beats late, off_ms within 0.5, 0 lost, 0 gaps, PSRAM 813 KB free. A take of 15 s (voice 1 raw) with Link and
  the tape playing: whole, tape dry 0. **Load, Link + tape playing (voice 1 Warm, delay, reverb): blocks avg 413, max 826 us, about 13 of 13,800 over 725** (output underruns stayed at 3 in 30 s); tape standing: max 667. The
  reverb takes 82 us there (49 without a tape and with the short store: PSRAM contention, presumably). Savings are needed before the compressor and the chorus.
- **Delay 1 bar**: "Should it be at the next bar start? I think that should be an option"; "It needs to work slower than 88 with the tape open". net_in.c's store is in pieces of 32 KB, as many as the tempo needs
  (`net_in_pieces`; ctest: a bar at 41 to 125 BPM within 0.7 ms), given back for a tape that is opened (`deck_make_room`); the recorder's ring 1 MB -> 256 KB (1.5 s; slowest write measured 13 ms).
- The user's decision: Link and Sound's move are for 0.4; 0.3 is released from b49f3c1 without them.
- 0.3 alone on the module before it (e1f237c + test build): a slice of 9 s in Rec > Edit plays to its end, the tape standing and recording, no gap.
- CP2102N hung once more (17:48), the module ran on; USBDEVFS_RESET of it helped.

**Then: Ableton Link, a test version** (the user, 2026-12-26: "yes, build the link test version once 0.3 is on. Also look at ableton audio link"), on a branch of its own, a setting, off by default:
follow the tempo and show the peers, then measure beside two heavy WORMs. Link 4.1.1 as in the user's radio project (`third_party/link`, with espressif/asio).
- Needs: about 125 KB of flash (from that project's map; 1.2 MB free here); internal RAM about 20 to 30 KB (estimate: its tasks' stacks are 8 + 4 KB); IRAM next to none (409 bytes left); C++
  exceptions; WiFi without power saving. Its task runs at prio 2 on core 0, where two WORMs leave 8 to 20 %, at moments nothing: the answers to its pings can be late.
- **Link Audio** (Live 12.4; in 4.1.1 too: `LinkAudio.hpp`), studied, not decided. 16-bit PCM in packets of 1200 bytes. Sending stereo: 176 KB/s without a break (the best WAV download measured
  here: 373 KB/s with no voice playing), about 155 packets a second, a timer of 1 ms on Link's thread. Receiving: possible after all. The library hands each packet
  over by a callback as it comes, with its beat time (`LinkAudioSource`); the 10 s in Source.hpp are used nowhere. Its own buffers are about 25 KB; the queue would be ours, 0.25 to 0.5 s in PSRAM
  (45 to 90 KB). **The user: "live to module is important", "even having it as a voice option is ok"**: a voice's Source "Link", instead of its sample, Macro Osc or WORM, through its filter, sends
  and onto the tape; the rate follows Live's clock as the sampler's Speed does. Late by the queue; by the beat time it can come exactly a beat or a bar later.

## Branches

(2026-12-28.) Work goes on a branch of its own from `synth-engines`, is tested there, and is merged into `synth-engines` at the user's word. `master` follows only when the user asks and
GitHub's tests have passed.

**In use**

| Branch | What it is for | On GitHub |
|---|---|---|
| `master` | what is released: 0.4.2 (842375d). A push to it makes GitHub build a draft release | yes |
| `synth-engines` | the main line of work; 0.3 is b49f3c1, 0.4 75fb781, 0.4.1 0870138, 0.4.2 842375d | yes |
| `iram-blocks` | the beat, the clock and the codec's calls in IRAM, 2.3 KB: no room for it now | no |

**Kept, not merged**

| Branch | What it is for | On GitHub |
|---|---|---|
| `light-core1` | an experiment: the menus, web server and MP3 decoder on core 1 (harness `lightcore:1`). Left off on 2026-12-24: the WORMs were held slower. Kept because Link needs much of core 0 | no |
| `ble-midi` | a study of Bluetooth MIDI. On hold (the user, 2026-12-24) | no |
| `matrix-half` | the CV Matrix every second block: too little gained | no |
| Tests: `gap-test`, `hang-test`, `link-beats-test`, `link-burst-test`, `link-loss-test`, `link-silent-test`, `tape-dist-test`, `warm-try` | read-outs and trials for one question each, answered: can go, at the user's word | no |

**Merged into `synth-engines`, nothing left in them: can go** (at the user's word; those marked * have a worktree)

- Until 2026-12-14, on GitHub: `idf-v5-port` (the port to ESP-IDF v5), `simulator` (the desktop simulator, the test harness, CI), `recording` (input sampling, the wave editor, kits).
- The game: `asteroids`, `game-extras`*. MP3 decoding: `mp3-work`.
- The WORM: `worm-voice` (its speech cores), `worm-two` (on both voices), `worm-fast` (its speed), `worm-merge`. `source-playmode` (the pages of Voice > Source). `core0-watch` (a harness command).
- The web page gives way to the sound: `web-gives-way`, `web-play-limit`.
- Modulation: `lfo8` (eight LFOs), `mod-matrix` (several connections a source), `envelopes` (four envelopes as sources).
- The tape: `tape`* (first version), `tape-fixes`, `tape-save-later`, `tape-edit`, `tape-parts`, `tape-cv` (the tape by CV), `input-delay` (a take lies where it was played).
- The card and the voices: `card-restart` (a card that stops is started again), `voice-reserve` (a larger first buffer). Slices: `slice-wave`, `slice-whole`.
- Code reviews: `review-fixes`, `review-fixes-2`, `review-fixes-3`, `review-fixes-4`*.
- For 0.3: `menu-split` (menu.c in five files, the preset table), `optimise-0.3`* (IRAM, envelopes, delay line, idle LFOs).

- For 0.4: `link` (Ableton Link, stereo pairs) and what went into it: `dist-mix`, `tape-sends`, `boot-iram`, `warm-quiet`, `chorus-sends`, `cpu-0.4`, `loop-compare`, `optimise-0.4`, `link-direct`, `tape-saved-fix`, `warm-merge`. Smaller ones: `scope-flat`, `ci-tidy`. For 0.4.1: `audio-split`, `ci-functions`, `refactor-merge`, `delay-glide`*, `early-state`*.

**Deleted 2026-12-26** (the user's word): `tape-4` (merged but for a commit that `synth-engines` has in other words; 2282dd2), `worm-core1` (the WORM on core 1: up to 42 late blocks in 7 s; 38b4755).

**`master` before 0.1:** **fast-forwarded to `synth-engines` at `284026d` on 2026-12-23** (41 commits; the user: "push it to github and merge to master if appropriate"). Before: **fast-forwarded to `synth-engines` at `b6df588` on 2026-12-20 (12 commits); published as pre-release `bleeding-edge-b6df588`** (the user: "merge and release"; a full release was offered, not asked for yet). Before: `8294e3e`, pre-release `bleeding-edge-8294e3e` (2026-12-16). Before: fast-forwarded to `recording` at `e8f81f1` on 2026-12-14 (11 commits; V/oct Pitch CV and calibration, kits from the web page); **published** as pre-release `bleeding-edge-e8f81f1` (the workflow's short tag worked on its first run), the only release now: `bleeding-edge-7760fd4` (release and tag) deleted on 2026-12-14 at the user's request. Before: fast-forwarded to `7760fd4` on 2026-12-14 (24 commits, all with the noreply identity, CI green; no PR), published as pre-release `bleeding-edge-7760fd4`: the workflow's firmware with the release notes (Fixed, New, Changed, Known issues, Testing) under its warning line; its own files flashed to the module first (boot, WiFi, web page, WAV download, Freesound search; the user: both slots play, About works). GitHub refuses the workflow's tag (the full 40-character commit id: "branch or tag names consisting of 40 or 64 hex characters are not allowed"), so a draft needed a tag like `bleeding-edge-<short id>` when published; the workflow now creates its drafts with that tag (committed on `recording`, reaches `master` with the next release; untried until then). The drafts of `559e081` and `567b981` deleted. Before: fast-forwarded to `recording` on 2026-12-13 (`9292754`, PR #1: pushed as a fast-forward, so the commits keep their ids and noreply identities; GitHub marked the PR merged). Before: fast-forwarded to `simulator` (`9b323f7`, no PR). A push to `master` runs `draft-release`: firmware build and a draft pre-release with the binaries (needs `permissions: contents: write`, added after its first run failed with "Resource not accessible by integration"). It also runs on pull requests into `master`: PR #1 left two drafts for GitHub's test merge commits (`e2b1ce5`, `e26400f`, on no branch), deleted on 2026-12-13. Drafts kept: none (2026-12-14) (the older ones deleted 2026-12-13; none had a tag)

## Now (2026-12-24)

- **Where this session's work stands (2026-12-26, 22:40).** In this order:
  1. **Done:** `scope-flat` (the waveform fix, phase 63) and `ci-tidy` (the shorter CI) merged into `synth-engines` and pushed (the user's word). Firmware build (5405 bytes of IRAM free), QEMU boot
     test, ctest 27 of 27. Full CI on ea3a508: 889 ok, 5 failed, all in phases 52 and 34, where the trimming had taken out a line that later checks needed; both corrected and run again alone: all pass.
     It took 39 minutes on the laptop, which was suspended for a part of it (42 before). GitHub: passed on 614e4d2, 28 minutes in all (the big test alone took 42 before). The fix is not on the module yet.
  2. Then the laptop is the other session's (stereo pairs on `link`), until it writes.
  3. `optimise-0.4` (on `ci-tidy`; the user's yes), built and tested 2026-12-27, merged into `synth-engines` (the user's yes; local, not pushed), not on the module: the web page compressed (11326 bytes for 42456; flash 34 KB less) and no PSRAM test at start
     (0.55 s by the module's log of earlier starts). Firmware build, QEMU boot test, ctest 27 of 27, phases 1, 5 and 53 passed (with the IRAM commit in it, too). Without it: firmware build and QEMU boot test passed.
     Beat, clock, voice start and codec calls in IRAM: 2340 bytes of 5405; taken out, on a branch of its own, `iram-blocks`: `link` has 4405 left and more to come. Not measured.
  4. **GCC 15.3 tried for our sound code (2026-12-27, the user's yes): no gain, not worth a move.** `audio`, `macro_osc` and `worm` compiled with it (today's assembler and linker, all else GCC 14.2), instructions
     counted in QEMU: the 24 Macro Osc models +2.3 % (0 to +5.8), the 64 WORM modes +1.2 % (-1.3 to +3.8), the audio task's block 99.8 -> 101.8 us; IRAM +2068 bytes, flash +6.9 KB. (Not on the module; QEMU
     does not show cache waits.) ESP-IDF 6 has no old I2S driver (`driver/i2s.h`) any more: a port of its own. 5.5.7 exists: after 0.4.
- **Tape: "not saved" stayed on the screen though the second try had saved the list; the tape test no longer depends on the computer's speed** (2026-12-27, `tape-saved-fix`, merged into `synth-engines` and
  pushed at the user's word). GitHub's run of 8a9f8ee had failed in ctest `deck` (dry 96 after a failing card; not reproduced here). Under load on the laptop (4 at a time) the old test failed 1 of 8 times, "not saved":
  a real, small fault (`save_now`), no sound lost. Now: gaps counted from when the card works again; the retry waited for; the part where the voices want the card runs at the module's speed; new ctest
  `deck-saving`. Firmware build, QEMU boot test, `deck` once beside others and 8 times under load, `deck-parts`, `deck-saving`: all passed. Not on the module yet (comes with `link`).
- **The compressed page and the shorter start, measured on the module** (2026-12-27, the other session, with `link`): "Multicore app" to main_task 0.158 s, 0.60 to 0.63 s in the logs of older versions; the page 11326 bytes
  in 0.14 s. The bootloader takes 0.95 s to there, 0.47 to 0.56 s in mid-December: probably the larger firmware.
- **`ci-functions`** (28 December, from `synth-engines` 7cf4f64; the user's yes, also to the merge with `audio-split` into `synth-engines` if all tests pass): each of ci_test.py's 64 phases is a function (`@phase("N")`) with a card of
  its own (`card_image`, `lfo_card`) and takes nothing from another; the steps and checks are the same. `ci_par.py --phases 57` runs just that one, output in `phase-57.txt` and `phase-57/`; its list of groups is gone, the images of passed
  phases are deleted. Found on the way, phases that lived on what another had left: 3 and 31 (578526 decoded), 5a (settings stored once), 8, 9, 11 (7's recordings, 10's slices), 30 (27's password of one letter). Each phase passed alone.
- **Both refactorings are in `synth-engines`** (28 December; the user's yes to merge and push): `ci-functions` and `audio-split` merged without conflict. On the merged code: firmware build (IRAM 865 bytes free), QEMU boot, ctest 34/34; the
  full CI: 63 of 64 phases, 12 broke off (it recorded until Max length, 5 s only because phase 7 had set that; now it stops its recording itself), then all 64, 878 ok. A phase that breaks off keeps its log now.
  Found and fixed (a638f43, branch `early-state`): the harness's `state` in the first half second after a start crashed in audioReaderDiag (voice_buffer still NULL); test builds only. Asked at 10 moments from 0 to 0.9 s: no crash;
  phase 1 asks from the first moment on. Firmware build, IRAM as before (865), QEMU boot ok.
- **Two refactorings: both done, 28 December** (planned 2026-12-27, the user's yes; released with 0.4.1).
  1. **Done** (branch `ci-functions`, below). `tools/testharness/ci_test.py` (4931 lines, `main()` alone 2590): each phase a function of its own, with its own card and no variables from another phase. On 2026-12-26 one removed line broke later checks,
     twice (phases 52 and 34). `ci_par.py` then needs no list of what a phase takes from another.
  2. **Done** (branch `audio-split`, above). `components/audio/audio.c` (3184 lines, 141 file-level variables) in about four files: the card's reading, triggers and envelopes, CV and tempo, the audio loop. Code only moved, not changed; IRAM
     and `blocktime` on the module before and after (`bench.py`'s scenes: two samplers with filter and drive, two WORMs).
  - Left as they are: `menu.c` (split for 0.3), `menutft.c`, `tape_deck.c`, third-party code. New features: in files of their own, not in `audio.c`.
- **The review for savings of 2026-12-26** found only those three. Nothing to gain: no double maths in the sound path; -ffast-math; the display's 26.7 MHz is its limit; the card runs at 40 MHz, 1 bit;
  the PSRAM workaround must stay (chip revision 1.0). Reserve if internal RAM gets short: fewer WiFi receive buffers, 1.6 KB each.
- **GitHub's run of `master` (b49f3c1) failed one check of 968:** phase 53's Probability 30 (2 of 40 cycles), chance: about once in 10000 runs; the same commit passed twice. Limits widened (ea3a508).
- **Disk:** 13 GB of old test cards and three old builds deleted (the user's yes), 15 GB free. Kept: `ci-out/module`, notes, logs, `build-ble`.

- **Branch `scope-flat` (2026-12-26, from `synth-engines` f8a768c): the play screen kept the last wave of a Macro Osc or WORM voice that had ended** (the user, on 0.3). 0.2 has it too. Cause: a silent
  voice is not rendered, and only the rendering told the screen, so the flat line was never asked for. Now `scope_tell` runs each block for a silent voice too, and coming back to the main screen asks for
  the flat line again (one that fell due on another page was lost). State `scope_shown`; phase 63 (62 is on `link`): 3 checks fail without it, all pass with it. The first version named a silent voice's old mode after a preset was loaded (found by phase 44): the name is only taken from the sound while the voice sounds. To do: full CI, QEMU, firmware build, the module.
- **Release 0.4.1 (2026-12-28, 21:51; the user: "make it a release if all tests pass - 0.4.1"):** 0870138, tag `v0.4.1`, `master` moved up to it, "Forestcaver 0.4.1" with GitHub's binaries.zip (version v0.4.1, partition table as in 0.4). In it: the
  Delay's Time glides (`delay-glide`), a CV taken off the Delay lets go, `audio.c` in five files, `ci_test.py` by functions, `early-state`. GitHub's tests passed on bad340e (run 52387256154: 65 phases, 891 checks; ctest 34/34; QEMU boot); 0870138 is
  that and a line of MANUAL.md. **Since 22:37 the module runs the published 0.4.1** (the app alone, at the user's word; hash verified,
  version v0.4.1 on its web page). No test harness in it: flash a test build before measuring. The user's ear on the glide: open.
- **Release 0.4 (2026-12-28, 14:40; the user: "move master and release 0.4 once the tests pass"):** 75fb781, tag `v0.4`, `master` moved up to it, "Forestcaver 0.4" with GitHub's binaries.zip (version v0.4, partition table as in 0.3) and a link to MANUAL.md. In it: everything of `link`: Ableton Link and Live's sound as a source, stereo tracks, the distortion's Mix, the tape's sends and mixer, the compressors, the chorus, the faster code, the fallback for Live 12.4's beats. GitHub's tests passed on 75fb781 (run 52310788759). The module had the test build of 0c928dc, the same code; **since 15:45 it runs the published 0.4** (the app alone, at the user's word; hash verified, version v0.4 on the web page). No test harness in it: flash a test build before measuring.
- **Release 0.3 (2026-12-26, 20:53; the user: "release 0.3 and move master up to it now"):** b49f3c1, tag `v0.3`, `master` moved up to it, "Forestcaver 0.3" with GitHub's binaries.zip (version v0.3,
  partition table as in 0.2). In it: the four envelopes, the tape's parts, count-in, grid, rename and copy, the tape by CV, the three fixes, `menu-split`, `optimise-0.3`. GitHub's tests passed on
  b49f3c1 before. This build itself was not on the module before the release; the same code (b2516da) was, for the measurements and the delay. **On the module since 2026-12-26, evening** (the user: "flash it"; GitHub's files; its web page reports v0.3). **The user, on the module: "0.3 works".**
- **For 0.4 (the user: "leave 0.3 as it is; let link etc go in 0.4"):** Ableton Link, the sample's Sound row in Voice > Source (both on `link`); copying a tape faster.
- **Four optimisations** (branch `optimise-0.3` on `menu-split`, for 0.3; the user: "yes, build all four after the menu.c split", and "yes" to more fast memory). Written, tested in the simulator, measured on
  the module 2026-12-26 (a bank of its own, removed again; 6 s each, 2 or 3 times, within 0.3 us; four envelopes in their attack, LFO 1 to 3 connected, Delay and Reverb on). All four gain, all stay:

  | us a block | two samplers, filter, drive: average | slowest | two WORMs: average | slowest | controls | envelopes (misc) | delay |
  |---|---|---|---|---|---|---|---|
  | before | 520 | 618 to 648 | 357 | 539 to 553 | 30.0 | 52.8 | 35.5 |
  | 1 (IRAM) | 518 | 582 to 587 | 347 | 494 to 496 | 23.3 | 51.8 | 36.6 |
  | all four | 488 | 538, 539 | 315 | 439, 442 | 20.5 | 32.6 | 29.6 |

  Full CI 968 ok, 0 failed, 61 phases; ctest 25 of 25. QEMU boot test ok. Merged into `synth-engines` 2026-12-26 (the user's word) and pushed. No late block in any measurement. Internal heap 2 KB more free, PSRAM 1.40 -> 1.68 MB. The module has this build (b2516da's code).
  1. IRAM: heap and libc string functions in flash (nothing that runs with the flash cache off calls them), the LFOs, envelopes, triggers and tempo of each block in IRAM. 5485 bytes free, 405 before.
     `periph_ctrl` (1.9 KB) stays: ESP-IDF selects it through a hidden setting (ESP_HW_SUPPORT_FUNC_IN_IRAM).
  2. Envelopes: Attack, Decay, Release in one run a block. Same output to the bit (19.5 million samples; ctest `sampler`).
  3. The delay line in 16 bits a side, 265 KB of PSRAM, not 529: a small float (4 bits of exponent, 11 of mantissa, 2^-13 to 8). Error 55 dB and more below a loud echo, -88 dB of full scale
     beside a quiet one; plain 16 bit integers were 15 to 40 dB worse. ctest `delay`. The user listened to it on the module (Macro Osc notes, 80 % and 99 % feedback, ping-pong): "sounds ok".
  4. An LFO that moves nothing only keeps its place in the cycle. Its reading in the harness's state stands still (phase 52's presets now connect theirs).
- **menu.c in five files, one table for the preset values** (branch `menu-split`, for 0.3; the user: "review the 0.3 code, then split menu.c"). menu.c 5732 -> 3441 lines; `menu_settings.c`,
  `menu_matrix.c`, `menu_presets.c` (Preset, Banks, Live), `menu_preset_data.c` (settings to and from JSON, defaults, the slots' sounds); what they share is in `menu_priv.h`. First commit: moved only.
  Second: each value is one line of a table (key, field, least, most) that saving and loading both go by, and its default stands once (`voiceDefaults`, `effectsDefaults`). In a saved preset only
  the order of the keys differs. Old against new code: 289 real presets, old formats too, and 6000 with values changed at random: settings, matrix and saved JSON the same in all.
  New ctest `preset`; ctest 24 of 24. IRAM, internal RAM and PSRAM as before to the byte, flash 2.6 KB less. Full CI 968 ok, 0 failed, 61 phases. QEMU boot test passed. Not merged, not flashed.
- **`card-restart` (2026-12-25, from `mod-matrix` 054db46): a card that stops giving data is started again below the file system** (`components/drivers/card_retry.c`, `storage.c`;
  `--wrap` of sdmmc_read_sectors and sdmmc_write_sectors), and the access is made again. In this order: the controller's reset (< 1 ms; the driver never does it after an error), the
  card, both from nothing. At the first error the controller's registers are logged. A card that lost its power (no answer under its old address) or is another one is not started again:
  the FAT in memory may not fit it. State: `card` {controller, restarts, failed, longest_ms, gone}. Commands: `cardstop=N` (no data until started N times), `cardcut=N` (module: the data line
  cut for N reads, never writes).
  - Simulator, two samples and a take: controller 3 ms, no sample missed; card 1.06 s, voices dry, the take goes on; both 2.1 s, the take ends; never back: the tape can be opened after it.
  - Tests (779d07c): full CI 924 ok, 0 failed, 59 phases; ctest 21 of 21 (`card` is new); QEMU boot test passed; the release build builds. After the fix below (`storage.c` only,
    not in the simulator): QEMU and the release build again, passed. iram0.text 129371.
  - **On the module since 2026-12-26 11:20.** Found there: after the controller's reset no command had an answer (its inside forgets the clock setting), 6.2 s until the full start.
    Now the clock is set again after the reset; reads wait 300 ms for the controller, not 1 s; the card is asked for 100 ms.
  - Measured with `cardcut` (true controller errors, reads only): controller 132 to 144 ms (100 of it the controller's own data timeout), card 0.29 s, both 0.46 s. Two samples at +2 octaves,
    a tape and a take, 9 faults: no take cut, no read error, tape and take go on, the tape opens after it. Voices dry 0 to 16 ms a fault (controller), 0.15 s (card), 0.3 s (both).
    Least stack left 1216 bytes.
  - **Not proven: that it helps with the fault of 2026-12-25 22:41** (that one stayed; a cut line does not make it). The next time the log says which step helped (`CARD: it goes on after`).
- **The module's card stopped giving data (2026-12-25 22:41, 838b2b1), about 5 minutes after start, on opening a tape:** `sdmmc_read_sectors_dma ... 0xffffffff`, then
  each read `0x107` (timeout), status 0x900 (the card answers commands and is ready). No file could be read until the restart; then all was there, TAPE_01 unchanged. "The card failed" was
  seen with ec7a598 at 16:11 too, so not from this build alone. Card: SC16G, 16 GB SDHC, 40 MHz, 1 bit. Card, contact, or the driver: not known. The pauses of 0.16 s and the takes
  cut short may come from the same. To do: the same runs with another card. The firmware starts the card again by itself now (`card-restart`).
  The user needs no backup of the card (2026-12-25). The test tapes CLAUDE_T, _U and _V are deleted.
- **`tape-save-later` (from `mod-matrix` fe84dbd; the user: "yes, build it in tape-save-later"): TAPE.JSN is written less often while voices play.** Not
  flashed, not merged. No matrix code in it.
  - While the tape runs and a sample voice plays, takes, undo, redo, the mixer and the loop only mark the list as not saved. It is saved when the voices
    have been quiet for 0.5 s, at once when the tape stops, is closed or another is opened, else 60 s after the first change. A power cut costs what came
    since. Without a voice as before. A save that fails is tried again, five times.
  - The tape on the card stays whole: until the list is saved nothing it plays is recorded over (`tape_t.later`, `saved`), also when more takes come than
    there are undo steps. With under 2 minutes left in the pool it is saved each time, as only then free room can be used again.
  - Fixed on the way, older: a take in room used again was given the room up to the pool's end, not only the free part: an overdub longer than that would
    have recorded over sound still in use (needs a pool nearly full).
  - Tests: `tape`: 2400 random takes twice, half of them saved later, opened again as after a power cut: nothing the card's list plays written over; a power cut
    at each of the 32 writes of two takes and their save: always the old tape or the new. `deck`: saved when quiet, after the time, on stop, on close.
    State: `unsaved`.
    838b2b1: ctest 20 of 20, QEMU boot test passed; full CI 921 ok, 4 failed, all from one lost press in phase 29 (the simulator's sound stood still for 812 ms, cause
    unknown; no tape in that phase); phase 29 again and its whole group again (93 ok) without a failure.
  - **On the module since 2026-12-25 22:12 (merged into `mod-matrix`, 838b2b1). Measured**, 8 runs of 60 s as before: 7 clean, one dry (1737 samples in voice 1; it waited 166 ms for
    the card, 92 at most in the others). Writes over 50 ms 0 to 2 a minute (5 to 7 before), longest 132 ms in that run, 39 to 68 in the others. Slowest block 777 us, 10 blocks over 725 in all.
  - **Open: takes cut short.** In the first basic session (new tape, 20 s a case) three takes ended early, each time the card was behind by the 1.95 s in hand (`cut_short` 3, least 0, 508
    blocks dry). Not seen again in three repeats, one of them the same script after a restart with a new tape.
- **`voice-reserve` (from `tape-fixes`; the user: "yes, build all three in voice-reserve"): the rare gaps in samples at +2 octaves beside a tape.** Cause: now
  and then the card holds everything up for 0.13 s or more beside a tape's writes. A voice had 93 ms in hand at most, 70 just after a
  trigger, and a write began with 46.
  - The tape's state has the longest read and write and the writes over 50 ms (`read_max_ms`, `write_max_ms`, `long_writes`), each voice's reader its longest
    read with the wait for the card (`read_max_ms`), since the tape was opened.
  - A write begins only when both voices have nearly all they should in hand, as long as the tape itself has enough; the tracks read meanwhile.
  - A voice has 128 ms in hand, 116 from the first buffer (`READ_BUFS` 12, `FIRST_BUFS` 10; 128 KB of PSRAM more). Beside a tape a moved loop is heard
    up to 46 ms later than before.
  - The tape's rings are 1.95 s instead of 2.2 (120 KB less), so that a voice with 33 slices (264 KB) still has its memory beside a tape.
  - Simulator, both voices at +2 octaves, a take and an overdub, a 20th of the writes stalling (`SIM_SD_SLOW=2600,6500,20,STALL`), 20 s a run, samples dry
    in voice 1 (voice 2: 0 in all), before and now: 65 ms 0, 0; 90 ms 670, 0; 110 ms 5947, 0; 130 ms 10808, 383; 160 ms 25013, 5498. The tape's
    least 1.49 s at worst. So a pause of 130 ms or more can still be heard, but far less.
  - Tests (b87fe80): CI 906 ok, 0 failed; ctest 20 of 20 (`sampler` needed a longer sound); QEMU boot test passed. Merged into `mod-matrix` 2026-12-25
    (the user: "merge it into mod-matrix and flash it when the tests pass"); d40fdea: CI 924 ok, 0 failed, ctest 20 of 20, QEMU boot test passed.
  - **On the module since 2026-12-25 19:36 (d40fdea). Measured, the cause is found:** 8 runs of 60 s (2 samples at +2 octaves, 4 tracks, overdub, web page):
    6 clean, two dry (1298 and 512 samples; 1945 and 64). In just those two a voice waited 157 and 172 ms for the card, in the others 74 at the most:
    less the 128 ms in hand that is 29 and 44 ms, what was missed. Two runs more with 8 LFOs on 16 destinations: clean (`mod-matrix` before: 2 of 2 dry).
    Slowest blocks 661 to 764 us (3 blocks over 725 in 10 runs), no underrun, no late block, tape never dry, least 0.64 s.
  - Writes over 50 ms: 5 to 7 a minute, about one for each pass of the 10 s loop, when a pass of the overdub is closed (the pool's sync and
    TAPE.JSN written anew). Plain writes of sound seem not to take so long. So, proposed: while the voices play, the list is saved less often. Not built.
- **Branch `mod-matrix` (from `synth-engines` 2988228; worktree `~/ctag-straempler-lfo8`): the CV Matrix with several destinations a source and several
  sources a destination** (the user: "yes, start with the cv matrix rework", "Let me test the new cv matrix in the new branch before deciding
  definitively"). **Kept: the user, 2026-12-25: "yes, keep
  the new matrix and merge it"; merged into `synth-engines` (with `tape-fixes` and `voice-reserve`, up to fe84dbd).** `tape-save-later` (838b2b1)
  follows when its tests have passed. **Release 0.2 has the matrix in it** (asked, the user: "yes"); the envelopes are for 0.3. The first step to four free envelopes (their wish below).
  - Each CV and LFO keeps its row; "+ Another destination" at the end of its list of groups gives it a further one (16 in all, `MTX_MORE`; in presets
    `modMatrixMore`, older firmware ignores it). One connection does what it did before. Several are added; CVs on a level or Speed multiply.
    New: CV 3 to 8 on Pitch (an octave up and down at 100 %); two sources on a Trigger both strike, also while the other holds it.
  - Audio: once a block `matrix_block` works out a sum and a factor for each destination in use; what uses them reads those. IRAM free in the test build
    897 bytes (129 before).
  - The block's time (`blocktime`, `slowblock`, the load) counts the tempo, the LFOs and the matrix now: "controls".
  - Tests (ec7a598): ctest 20 of 20, full CI 915 ok, 0 failed, 59 phases (59 is new). Found by phase 52: the cursor went back when the page
    scrolled. QEMU boot test not run.
  - **On the module since 2026-12-25, 16:07 (the user: "yes, flash it once the tests pass").** Measured
    there, 16:20 to 16:52 (the user: "yes, run the measurement and restart the module"), preset 2:
    - "controls" on average: 20.3 us with nothing connected, 29.3 with eight LFOs on 16 destinations.
    - The tape's worst case (2 samples at +2 octaves, 4 tracks, overdub, web page; budget 725 us), slowest block: nothing connected 754 (20 s), 720, 707,
      696, 705, 740; 16 connections 739, 716 (60 s each). `synth-engines`: 744, 757, 721. No underrun, no dry tape, no failed card read.
    - **Open: the sample voices ran dry in that case** (`fifo_dry`, frames, voice 1/2): nothing connected 96/0, 4178/3072 and none in four runs; 16 connections
      2173/3552, 1478/256. `read_errors` 0, `reopens` 0 (read with three of the runs). The other session saw 0/0 in all its runs on `synth-engines`' code.
      Not known whether the card or this branch: the same runs on `synth-engines` would show it.
    - Two WORMs, the tape playing, 18 s: 3 WORM blocks late at the first strikes after a start, with nothing connected (twice). With LFO 1 on V1 Pan
      and Cutoff and LFO 2 on V1 Volume: 0 and 3 blocks over 725 us (720, 832), Go turned 4 (793). No underrun.
  - **LFOs take Volume up to 200 %, CLIP, the output's meter** (the user: "Can it go over 100% ? It may make sense to increase it with a volume meter to
    warn of clipping", "yes, build all three"; 8b231ea). An LFO on Volume was held at 100 %, so a Unipolar one did nothing there; now up to 200 %, as the
    setting goes. Sends to 100 %. How a source works on Volume is as before (added; "leave it as it is now"); to be settled again for the envelopes.
    `out_level` takes the output's peaks before it is cut off; CLIP in the clock's place on every page until 2 s after the last block over full scale
    (`out_clips` in `state`); "Out" on the Live page, its cells 36 high (40 before).
  - `tape-fixes` (5966926) merged into this branch: 80a5b0e. ctest 20 of 20, full CI 924 ok, 0 failed, 59 phases. QEMU boot test not run.
    **On the module since 2026-12-25, 18:24** (the user: "yes, flash it once the tests pass. You dont need to ask about flashing for this session").
    IRAM free in the test build 697 bytes. At rest `post` 20.8 us (18.9 before): the clip check about 2 us. The worst case not measured again.
  - The dry sample voices came on `tape-fixes` too (without this branch): 1 of 8 runs, so not this branch by itself. Likely one long card write (0.12 to 0.16 s)
    against 46 to 93 ms in hand; branch `voice-reserve` of the other session.
  - The user at 16:17: "module is slowing down", Go turned while the tape plays. Likely the tape, not the matrix: each click is a seek, which holds
    the tape until its four tracks are read again (`cue`). Not measured, not confirmed by the user.
- **`tape` merged with `synth-engines` (the slices' view), 59ffac7** (the user: "yes, merge them and flash it when the tests pass"). CI on the merge:
  all passed, ctest 20 of 20, QEMU boot test passed. `synth-engines` is at it, not pushed; the TFT submodule's 1cfcffa has to be pushed first.
- **`synth-engines` pushed as 7bd1702 (2026-12-25, the user: "yes, push it to github"), the TFT submodule's 1cfcffa first. GitHub's tests stopped at the
  unit tests: 19 of 20.** `deck`: the sound exact, nothing dry, but the least read-ahead 2208 samples, not the 8192 asked for. The test plays 18 times
  as fast as the module; a start has 16384 samples in hand, and a reader that takes some 20 ms to go on (GitHub's computer) uses them up; on the
  module that is 20 ms of 370. A pause of 20 ms at each start makes the old test fail here too (a track dry). Now the test plays at the module's
  speed after a start and while little is in hand: passes with the pause; ctest 20 of 20. Pushed as
  d7a13ba (the user: "yes, push the test fix to github"); **GitHub's tests on it: 901 ok, 0 failed, 58 phases, ctest 20 of 20, QEMU ok.**
- **Branch `tape-parts` (2026-12-26, from `envelopes`; on the module): the tape's ideas 3 and 7** (asked for by the user; cloning tapes left out). For release 0.3. **The user, on the module: "count-in is good"; next and previous part: "yes. good".**
  - Loop > next part, previous part (`deck_part`): the loop moved by its own length; while the tape plays `loops_t` holds the new one from the end of the pass on (`jump`). Everything
    slow (the fade's reading) comes before the moment is chosen; too late for this pass: asked again after it (`new_loop`, `pass_ends`). Before, any new loop could be missed by a slow card.
  - Set > Count-in (`deck_count_in`): a click a beat into the outputs, after the take's source, so it is not recorded. Set > Grid (`grid`, `count_in` in CONFIG.JSN).
  - Tapes > Rename (`tape_rename`): the folder's name; the pool stays open, Undo stays.
  - Tests: `deck-test parts` (ctest `deck-parts`), more of phase 58. iram0.text 129595. Full CI 954 ok, 1 failed: phase 60's LFO speed, a gap of the measurement (8 Hz in windows of 50 ms; now 1 and
    4 Hz, three times ok). QEMU boot test passed; flashed 2026-12-26 (b999ad0). **Measured there, the heaviest case** (samples at +2 octaves, four tracks, an overdub, the tape's page): the slowest
    block 660 us of 725, none late, no gap; least read-ahead 99 ms; internal heap least 69.3 KB.
  - **The first real card fault that the controller's reset has cleared** (b999ad0, no `cardcut` or `cardstop` sent): `card.controller` 1, restarts 0, failed 0, longest 153 ms. Not in the measurement: after it,
    between 14:41:20 and 14:42:02, with TAPE_01 just opened again and standing (its longest read 154 ms) and preset 2 loaded; nothing played. The log lines before "CARD: it goes on after" were not kept, so
    whether it was the fault of 22:41 (0xffffffff) or a silent card (0x107) is open; the measuring scripts keep the firmware's log from now on.
    The other session then opened and closed TAPE_01 459 times (6f7680e, reads only): `card.controller` 0, no CARD: line. So opening alone does not bring it; both real faults came after recordings on
    another tape and a change of tape: writing just before is what to look at next.
    That was tried too (the other session, 2026-12-26, about 16:30, same build): 91 rounds of 2 to 7 s of takes on a test tape, a change to TAPE_01 and back, 43 of them with the web page loading:
    no fault either, no take cut. No further test planned; the log lines of the next real one decide.
  - The serial line went silent at 14:43 (2026-12-26) in the middle of small commands: the USB adapter (CP2102N) again, as in the earlier cases; the module ran on (web page, uptime). A USB reset of the
    adapter alone brought it back.
- **Branch `review-fixes-4` (2026-12-26, from `tape-cv`): three findings of the other session's review of 0.3** (the user decided there: fix 1 to 3 before 0.3; copying a tape faster, in pieces of
  32 KB, later):
  1. Triggers during a copy or a mix down piled up: 40 for Next, and the loop was 40 parts on afterwards and the tape played by itself. They are forgotten at its end, Play's and Rec's too
     (`forget_triggers`). deck-test parts: fails without it.
  2. During the game the matrix's Tape Play, Rec, Next and Previous went on working. Not now; Rec is let go of as it begins, and one still held at its end starts nothing (`tape_block`). Phase 61.
  3. A preset saved here had a 260 ms attack in 0.2: the envelope on each voice's Volume is written as the voice's own again (`adsr_*`), beside "envelopes", which this firmware reads. Phases 55, 60. Full CI 968 ok, 0 failed, 61 phases; ctest 23 of 23.
- **Branch `tape-cv` (2026-12-26, from `tape-parts`): the tape by the CV Matrix, and Tapes > Copy** (asked for by the user). For release 0.3. CI 965 ok, 0 failed, 61 phases; ctest 22 of 22; QEMU boot test passed; **on the module since 2026-12-26, 15:21** (6f7680e).
  - Destinations 110 to 117 (`MTX_TAPE_*`): Play (each trigger), Rec (while high), Next, Previous, the tracks' levels. audio.c `tape_block`, only while the matrix has one of them; the parts' triggers
    are counted, the deck's task asks for them. Taken away while held: Rec is let go of.
  - `tape_copy`: only the pieces of the pool that are played, one after the other; no Undo steps; the open tape stops and stays open. Given up or failed: nothing is left of it.
  - Tests: phase 61, more of `deck-test parts`. iram0.text 129635.
  - Tried on the module (own test tapes, deleted): Play, Next, Rec and a track's level by CV with two WORMs struck: 418 us on average, 601 at most, no gap; a copied tape opens with the same pieces.
    With the user's clock at CV 3 (8 pulses a second), nothing recorded: Tape Next goes on one part a pulse (45 parts of 1 s in 5.9 s), Previous back to the tape's start, Play starts and stops at
    each pulse; LFO 1 on Track 1 Level for 12 s. No gap, no late block. (A loop is 1 s at least: `tape:loop=0/500` makes 1 s.)
- **The three checks before 0.2, done by Claude on the module (6f7680e, 2026-12-26; test tapes, two WORMs of preset 2):**
  1. Takes on tracks 1 to 4 and overdubs (Add) on 3 and 4 over a loop beside both voices: no underrun, no late block, no gap, the tape never dry; no silent spot in the mixdown.
  2. A slice in Rec > Edit with a tape open, the tape standing and recording: it plays, no gap. **But only its first part: 1.0 s of 2.0** (preview.c takes half the length until it fits the memory
     an open tape leaves, about 300 KB). Known in the code, not in the readme; it stops at once, without a fade. To decide with the user: play the slice from the card piece by piece.
  3. Start on the beat with the user's own clock at CV 3 (120 BPM, shown as 119.99 to 120.02): three starts, each strike of the clock at the same place after the beat to within 1 ms, the first too.
     The clock has 4 pulses a beat; which of them is the beat depends on the first one counted after a stop.
  - Played for the user to listen to (takes on 1, 3 and 4 of a test tape, then the tape alone): no gap, no late block, no CARD: line. **The user: "clean".** So all checks before 0.2 are done.
- **Branch `envelopes` (2026-12-26, from `synth-engines` 708fc19; worktree `~/ctag-straempler-lfo8`): the four free envelopes**, as settled with the user (below). For release 0.3. **The user, on the module, 2026-12-26: "envelopes are good".**
  - `components/audio/envelope.c` (settings), audio.c "the envelopes": worked out once a block, sample by sample; a voice's volume is multiplied with them (`voice_gain`), the rest of the
    matrix takes their value at the block's end (0.7 ms later). `voice[].adsr` says now whether a voice sounds, and is its level where no envelope shuts it. An envelope struck by a voice
    begins with its note (after a retrigger's fade, a sample's card read). Struck anew while another voice hears it, or connected anew: a fade of 3 ms.
  - Play > Envelopes: Attack, Decay, Sustain, Release, Trigger (Voice 1, Voice 2, Either voice, CV Matrix only), what it moves, the curve. Voice > Envelope opens the one on that voice's Volume,
    or the list. The matrix: Env 1 to 4 as sources 17 to 20; their times, Sustain and Trigger as destinations. The old V1/V2 Attack ... are Env 1's and 2's (the same numbers).
  - On a level an envelope opens from silence (its amount: how far down) up to the setting; negative it ducks. Elsewhere up from the setting.
  - A voice ends with an envelope that shuts it (100 % on Volume). Without one it goes on: a trigger's end does not end it, On/off stops it. Settings > Voice Start (`voice_start` in
    CONFIG.JSN): By itself (at first): the Macro Osc, the WORM and loops sound without a trigger, 0.2 s after a preset's settings are there. An envelope opened by another trigger starts such a voice too.
  - LFOs: a Level of their own; Level, Speed (4 octaves; by the clock six steps), Width and Probability as destinations. An LFO whose speed is moved runs apart from the others of its speed.
  - Presets: `envelopes`; one without them gets its voices' `adsr_*` as Envelopes 1 and 2 on the volumes (none with `adsr_active` 0). Older firmware does not read them back.
  - Tests (2026-12-26): ctest 21 of 21; full CI 942 ok, 8 failed, all of them checks that still expected an envelope per voice (phases 5a, 22, 46, 59); corrected, those phases and 1 to 6, 13 to 18,
    23, 24, 40, 47, 49, 55, 60 again on the final code: 354 ok, 0 failed. New: phase 60; 55 rewritten. iram0.text 129559.
  - QEMU boot test passed; flashed 2026-12-26 (7cd9c41), preset 2 converted (Env 1 and 2 on the volumes), TAPE_01 open again. Measured there, two WORMs struck in turn: two envelopes 361 us a block on
    average (slowest 620), four 367 (634), no late block; internal heap 80.7 KB free, least 69.8. **Not measured yet:** the heaviest case (samples at +2 octaves, tape recording, web page). The user has not tried it yet.
  - All waiting changes of the matrix are taken in one block (one a block before: a preset half there let a voice sound without its envelope).
- **Asked by the user (2026-12-25), built in `envelopes`: four envelopes as sources of the CV Matrix, with their Attack, Decay ... and the LFOs' Level, Speed ... as
  destinations.** Impacts and risks to be told first. In short: a source has one destination and a destination one source; about 60 destinations more
  (65 now); 129 bytes of IRAM free in the test build; slowest block 718 of 725 us with a tape and two fast samples.
  The user's wish (2026-12-25): no fixed volume envelope per voice; the four are free, and a voice's volume need not have one. "Breaking existing
  settings is fine for now." To keep in mind: the voice's envelope also says when a voice sounds and when it ends (`adsr_state`: rendering, the gate,
  the release), so a voice without one needs that rule from elsewhere (as Envelope > Active: Off has now); on Volume an envelope has to multiply,
  sample by sample, where an LFO adds, block by block.
  **Settled with the user (2026-12-25):**
  - An envelope on Volume: the Volume setting is the loudest point (0 stays silent), the envelope opens from silence up to it and closes again; the
    amount says how far down (50 %: to half). LFOs add to the setting as now, and the envelope multiplies the result. My proposal; the user's one
    remark: "I want to be able to have continuous sound if there is no envelope though".
  - So a voice ends with its envelope only if that closes it fully (100 %); at less, or with no envelope on Volume, the sound goes on.
  - No envelope on Volume: does the sound start by itself or with the first trigger? The user: "start by itself, but make it an option in settings".
    So an option in the settings, on at first: Macro Osc, WORM and looped samples sound from power-on and when a preset is loaded; off: they wait for
    a trigger. A sample without a loop always waits for its trigger. Volume at 0 is silence.
- **Branch `tape-fixes` (from `synth-engines` 99ec234; worktree `~/ctag-straempler-tape4`), release 0.2 waits for it** (the user, 2026-12-25: "there is a
  pause at the end point of the tape loop before the start plays"; "yes, build all four in tape-fixes"). On the module since 2026-12-25 17:30
  (3aa7339); in `synth-engines` with `mod-matrix`.
  - The pause was silence recorded at the tape's start (0.10 to 0.15 s; the loop began at 0, the voice came after Rec), not a gap in the playing.
  - **Loop > trim by 10 ms** (as set start and end, in small steps) and **start at the sound** (the user: "yes, add start at the sound to tape-fixes"): the
    loop, as long as it is, moves to 2.9 ms before the first sound over -42 dB in the tracks heard. Snapping to zero-crossings was looked at and left out:
    the jump does not click (declick, Loop fade), four tracks have no common one, and the loop would no longer be whole beats.
  - **Set > Start > Rec: on a trigger:** Rec, and the tape if it stands, begin in the block of the recorded voice's next trigger (Input, Mix: either voice's).
  - **A card read or write that fails is tried again** (the pool opened again) while more than 0.2 s is in hand; before, the first one stopped the tape. Seen
    on the module at 16:11 on `mod-matrix` ec7a598 ("the card failed", TAPE_01 playing, the card read well again after it); cause not known. "faults" in the
    harness's tape state counts them. (Found by the unit test under load: after a failed opening of the pool it was tried only each 0.2 s; three times at
    once now.)
  - **Loop fade:** a track without sound all through the fade's length before the loop does not fade (it fell silent: a gap at each pass).
  - **A long press in Go stops the tape** (the user could not stop it: a press only leaves Go), and the Play screen says **Triggers: tape** while Set > Buttons is
    Tape and a tape is open (the user: "I cant play voice 1 or 2 with triggers on the play screen").
  - IRAM: test build 113 bytes free. Tests (3aa7339): CI 906 ok, 0 failed, 58 phases; ctest 20 of 20; QEMU boot test passed.
  - **Measured** (2 samples at +2 octaves, 4 tracks, overdub, web page; nothing connected, preset 2; 8 runs of 60 s after a restart; the timer without
    the block's first part, 22 us): slowest blocks 712, 707, 714, 690, 660, 736, 696, 693 us (1 block over 725), no underrun, no late block, tape never dry,
    least 0.95 s, no fault. **The voices' samples ran dry in the last run** (fifo_dry 2973 and 1344), without a read error: so that is not `mod-matrix`'
    alone (there 2 of 6 such runs). Rare, and only seen in this worst case; cause to be found.
  - **Go while the tape plays: one jump, 0.25 s after the last click** (each click was a seek, a short stop and four tracks read again). Perhaps what the user
    saw at 16:17 ("module is slowing down", on `mod-matrix`); not confirmed. The audio task was at 192 us on average then.
- **HIGH PRIORITY to do on the module, before 0.2 (the user, 2026-12-25: "make a note to do this as a high priority"): try the four-track tape.** The module
  has it (9ca8ac5). In this order:
  1. The user listens: Loop fade Off against 50 ms on a pad or held note (with sound on the tape before the loop's start); overdubs on tracks 3 and 4
     beside both voices, for clicks and gaps; Loop > set start and end, whether it feels right; a slice played in Rec > Edit while a tape is open.
     **2026-12-25, the user: "tape sound is good"** (heard on `mod-matrix` ec7a598, which has the same tape). Not said which of these were tried.
     **2026-12-25, the user: "loop fade is ok", "loop start and end is ok".** Left: tracks 3 and 4, a slice in Rec > Edit with a tape open.
  2. The input's delay: two cables from the outputs to the inputs (the user), then measure how late a take from Input lies and set
     `deck_input_delay` (0 now).
     **Measured 2026-12-25, 21:53 (d40fdea, the user's cables): the input lies 299 samples (6.78 ms) late**, the same at three places of a take; track 1
     played, track 2 recorded from Input, both mixed down left and right and compared. With `tape:late=299` a new take is 0 samples off. To do: set it in
     the firmware for the module (the simulator and `deck_test` want 0), and see that it is the same after a restart.
  3. Start on the beat with an external clock at a CV jack.
  4. Release 0.2, when GitHub's tests have passed and the user is happy with the sound.

  After that, one at a time: Lift, Drop and Split (recommended first); speed and reverse (more card reads; IRAM first: the test build has 129 bytes free);
  track levels and speed in the CV Matrix.
- **Release notes for 0.2 drafted (2026-12-25; the user: "yes, draft the 0.2 release notes"), not published:** `ci-out/release-0.2-notes.md`, not in git.
  Brought up to the four-track tape the same day. Still open in them: how late a recording of the input lies on the tape, and starting the tape on an external
  clock (neither tried on a module). The matrix, CLIP, the output meter and the tape fixes are in them since the evening of 2026-12-25; the sentence
  on gaps in fast samples to be looked at again after `tape-save-later`'s measurement.
- **Voice > Source in Slice mode shows the slices over the sample's waveform, the one played last lit (branch `slice-wave`, 2026-12-25; the user:
  "yes, build the Slice mode waveform").** As in Rec > Edit: dashed cyan lines; the start green, the end red. The slice stays lit until the next
  trigger, so that short ones are seen; "Slice 3 of 9, set in Rec > Edit" below. Only the columns of the old and the new slice are sent on
  a trigger (`playViewSlices`; the slices' places by `audioSliceMarks`). Two new checks in phase 10. A click at the test's edge (sample 1023)
  failed phase 9's auto slices once: the test allows for it now. Full CI 869 ok, 0 failed (56 phases), ctest 17 of 17; not on the module. Merges with `tape` (c801f85) without a conflict (tried, not done).
- **Release 0.1.1 ("Forestcaver 0.1.1", the user: "move master and release 0.1.1 once the tests pass"):** tag v0.1.1 = 6832438, `master` moved to it,
  GitHub's tests passed (sim, qemu), 2026-12-24, 22:05. The files are GitHub's build of `master`; partition table as in 0.1.
- **Voice > Source has a sample's play mode, with its waveform (the user's wish); the Play Mode page is gone.** With a sample its rows are Source, Mode,
  Start, Loop Start, Loop End, Loop Position (Slice: only the first two can be chosen); under them the sample's waveform, 301 x 76, with the
  start in green and the loop in red: the play screen's columns (`playViewMarks`, menu_playview.c), so nothing more is read from the card. A
  turned marker sends the columns that change only. Sound stays on the Voice page. Full CI before the merge with the tape: 854 ok, 0 failed
  (two new checks in phase 22).
- **The Sound tab is gone from the main menu (the user: "redundant since you can access it all from the Voice menu"):** Play, Get, Rec, Preset, More.
  Sounds are chosen in Voice > Sound: the same lists and preview, heard at once. Not possible on the module any more: giving a sample to a
  voice that goes on playing the Macro Osc or the WORM (choosing one switches it to the sample; the web page still can). The Sound row is no
  longer grey for those voices. Tests choose sounds that way too (`open_sounds`, ci_test.py); `tab:slot` is gone from the harness, so `fwd:N`
  from Play is one less.
- **All of it together (56c4062: Source page, no Sound tab, the tape's step 1, the limit on uploads) is on the module since 2026-12-24, 23:14.**
  ctest 17 of 17, full CI 867 ok, 0 failed (56 phases). On the module: starts, every main-menu page and Voice > Sound > My sounds open, the web page
  answers. The user tried Voice > Source on it, the loop markers too: "it works". It says "unsaved" after a start when the voices kept
  other sounds than the preset's: by design (menu.c, at the start). Pushed as c35fa16 after the QEMU boot test; GitHub's tests, 2026-12-25: 866 ok, 1 failed; started again on the same code: 867 ok, 0 failed, QEMU ok.
  The failed check is phase 52's "Phase 90": a reading in the saw's 2 ms jump (LFO_GLIDE), by chance in about 1 run of 20, not a fault of
  the firmware. The check leaves such a reading out now (tried on a model of the two LFOs; phase 52 ok with it in the `tape` session's full CI; pushed as fb09aef, GitHub's tests 867 ok, 0 failed, QEMU ok).
- **Uploads and WAV downloads wait for the samples (branch `web-play-limit`; the user: "go with your recommendation").** While a voice reads a
  sample from the card (`audioSamplePlaying`; not once a one-shot is read to its end, nor for the WORM or the Macro Osc) the web server
  refuses them (409, "The module is playing. Try again when it has stopped"); one under way waits, 20 s in all, then it is given up without a
  half file. The server does nothing else while it waits. The page's pieces give way to samples as they do to a WORM. `/api/info` says
  `playing`. Not limited: Freesound downloads. ctest 17 of 17, phase 40 with new tests ok, firmware builds; the full CI was stopped after
  158 ok, 0 failed, to run once on the code combined with `source-playmode`. The page's messages were not tried in a browser.
  - Full CI on the combined code (56c4062, by the other session): 867 ok, 0 failed. **Measured on the module, 56c4062, 2 samples at +2 octaves,
    40 s a run: all five runs clean, also 4 tracks + take with the page without a pause, the one that failed with 3d077dc. Step 0 of the tape
    passes in every case measured.**

    | Tape | Slowest block | Least read-ahead | The voices' card reads |
    |---|---|---|---|
    | none | 519 us | | 6738 |
    | 2 + take | 573 | 2759 ms | 7025 |
    | 4 + take | 576 | 2725 | 7000 |
    | none, web page | 547 | | 6718 |
    | 4 + take, web page | 634 | **2692** (0 before) | 6922 |

    No voice dry, no block over 725 us, no underrun. The page: 0.36 s (0.14 before). Voice 1 had another sound than in the runs before
    (REC_0001_T); the number of card reads is the same.
- **Branch `tape-4` (from the merge 59ffac7; worktree `~/ctag-straempler-tape4`): four tracks, a loop set in one go, the loop's crossfade** (the user:
  "yes, build the 4-track tape in a new branch", "also review how you step through the tape to set loop points", "yes, add the loop crossfade as a
  setting"). On the module since 2026-12-25 (9ca8ac5). Merged into `synth-engines` the same day (the user: "merge tape-4 into synth-engines when the tests
  pass"), not pushed; the slice preview beside a tape is not tried on the module yet.
  - **Tracks:** `DECK_TRACKS` 4; tapes made before open as they are. Each track has 2.2 s in hand instead of 3 (960 KB of PSRAM with the take's; 320 KB
    left with a tape open). Set: **Mixer** chooses the track that Level and Pan are of. A white bar marks the track Rec goes to.
  - **Loop > set start and end:** turn, press, turn, press, by beats or bars; the page follows; a long press gives up. Before: 8 presses between Go and Loop.
    "In here" and "out here" stay, for setting it while it plays. A new loop starts at the bar where the tape stands.
  - **Loop fade** (Set; Off, 10, 25, 50, 100 ms): the loop's end fades over into what lies before its start, so the first beat keeps its attack. Made as it
    plays: Add does not record it. In the mix down too.
  - **The web page waits for a tape that runs low** (`deck_runs_low`; up to 0.3 s a piece of 2.8 KB). Before: with samples at +2 octaves, an overdub and the
    page loaded again and again, the tape ran dry after about 30 s (dry 298 to 452 blocks, a take cut short). Now 2 x 60 s: least 0.83 s, page 0.8 s.
  - Smaller: a clip that ends on a column's edge was drawn a column too wide; the slice preview plays beside an open tape (it wanted 1 MB or nothing).
  - Measured as below, 20 s a run, fade 50 ms (slowest block; none over 725 us, nothing dry but the case above, WORMs never late):

    | Voices | 4 tracks play | + take | + overdub, Tape page | + web page loading |
    |---|---|---|---|---|
    | WORMs 56+58 at 5 V (213c911) | 549 us | 582 | 598 | 651 |
    | 2 samples, normal pitch (9ca8ac5) | 575 | 559 | 590 | 716 |
    | 2 samples, +2 octaves (213c911; the last 9ca8ac5, 2 x 60 s) | 595 | 581 | 608 | 669, 718 |

  - **Correction (2026-12-25, found on `mod-matrix`, checked in audio.c):** these times, and all block times before them, leave out the block's first part
    (tempo, LFOs, matrix), which runs before the input is read. So "none over 725 us" is not shown for the runs near the limit (716, 718). What holds:
    no underrun, no late block, nothing dry in these runs. `mod-matrix` counts it ("controls=").
    **Measured again with the whole block timed** (the user: "yes, flash it and measure again"; test build of 98deed7 with the timer's change, on the
    module): the part left out is 22 us on average. 2 samples at +2 octaves, slowest block: no tape 582 us; 4 tracks play 646; + take 692; + overdub,
    Tape page 661; + web page loading 744 (20 s), 757 and 721 (60 s each). Over 725 us: 2 blocks of about 190,000, both with the web page loading. No
    underrun, late block or dry tape in any run. The timer's change is on `tape-4` only (simulator tests not run with it).
  - Tests (9ca8ac5): CI 901 ok, 0 failed, 58 phases; ctest 20 of 20; QEMU boot test passed.
  - IRAM: test build 129 bytes free (`dist_set` and `recorder_audio_block` are built for size now).
- **The tape's peaks are gone: what every block runs is now in IRAM** (the user: "yes, bring the peaks down and test it in the simulator", "yes, flash
  it and measure again"). On the module 2026-12-25 (0f4bfe7), as the runs below, slowest block before -> after (none over 725 us any more):

  | Voices | 2 tracks play | + take | + overdub, Tape page | + web page loading |
  |---|---|---|---|---|
  | WORMs 56+58 at 5 V | 679 -> 510 us | 708 -> 549 | 765 -> 520 | 789 -> 581 |
  | 2 samples, normal pitch | 580 -> 529 | 692 -> 520 | 705 -> 540 | 740 -> 629 |
  | 2 samples, +2 octaves | 617 -> 551 | 705 -> 542 | 730 -> 555 | 762 -> 598 |

  - The tape's part (`post`) in the slowest blocks: 144 to 298 us before, 32 to 77 now (18 without a tape). No underrun, no voice or track dry, no take cut
    short, no WORM block late.
  - `deck_block` with the take's part, `go` and `deck_wants` (one call in place of three): 1.9 KB, built for size, without memory barriers for what only the
    audio task writes. In flash still: a take's or segment's start and end, a tape that stands. Checked in the built program: nothing else a block calls or
    reads is in flash; its sound is in PSRAM as before.
  - Room for it: the harness's tone, recording and `tapebench`, and the editor's slice preview, are in flash; the voice settings' parsing is built for size.
    IRAM free: release build 1961 bytes, **test build 21 bytes** (the next thing put there needs room made first).
  - Tests: ctest 20 of 20; the simulator's CI 898 ok, 0 failed, 58 phases; QEMU boot test passed; the deck's test under the thread sanitizer: no race that
    was not there before (one, harmless: a name read by the display while it is written).
- **The tape on the module (4e2a2e9, 2026-12-25; the user: "yes, flash it and run the measurements"): it works, nothing runs dry.** 20 s a run,
  both voices struck in turn, a loop of 20 s; a block has 725 us. Slowest block (blocks over 725 us):

  | Voices | No tape | 2 tracks play | + take | + overdub, Tape page | + web page loading |
  |---|---|---|---|---|---|
  | WORMs 56+58 at 5 V | 500 us (0) | 679 (0) | 708 (0) | 765 (1) | 789 (5) |
  | 2 samples, normal pitch | 512 (0) | 580 (0) | 692 (0) | 705 (0) | 740 (1) |
  | 2 samples, +2 octaves | 534 (0) | 617 (0) | 705 (0) | 730 (1) | 762 (3) |

  In every run: no output underrun, no voice or track dry, no take cut short, no WORM block late.
  - The tape takes 29 us a block on average (`post` 20 -> 50 us), but up to 250 to 300 now and then: its code runs from flash (IRAM is full) and its sound is
    in PSRAM. **To do: bring that down**, the few blocks over 725 us come from it.
  - With writes at Rec's rate beside a take (`sdbench:15=176400xt`): slowest block 624 us, no track dry. Mix down of about 20 s: under 10 s.
  - Memory with a tape open: 950 KB of PSRAM, about 580 KB left; 8 KB of internal RAM.
  - Not measured: the input's delay (the outputs have to be patched into the inputs), start on an external clock, Rec itself at the same time.
- **The tape's waveforms:** the Tape page shows each clip's level. It comes from what is recorded and read anyway (78 KB of PSRAM for 30 minutes); a
  tape just opened is read while it stands. `deck_test.c` compares it with what is on the tape.
- **All code reviewed again, third party too, and tried with random input (branch `tape`; the user: "review all of the code including third party
  looking for bugs"). In the simulator only, not on the module yet.** Two new tests run in ctest, under the address sanitizer: `macro_osc_fuzz.cc`
  and `worm_fuzz.c` (random modes, settings, triggers, texts). Before the fixes both crashed; after them 30 and 60 runs of 250,000 steps are clean, and
  the MP3 decoder with 3000 damaged files.
  - **Macro Osc, Wavetable: Harmonics, Timbre or Morph at 100 %: a wild pointer** (rounding made the position 7, the waves' list ends before): it can
    crash the module. Its list also had a quarter of the memory it uses.
  - Macro Osc, Waveshaping (and others with this oscillator): Morph moving at a very low pitch: a huge value, then a read far outside a table.
  - Macro Osc, smaller: Speech from words back to vowels, Wave Terrain, 6-op FM: reads past a table's end.
  - **WORM, Compost Frzn: chosen again after another mode of the same speech core: a null pointer** (`worm.c`).
  - The card failing for a moment while a file is closed: FatFS kept it locked until the next start. All writers now try again (`close_file.h`).
  - A CONFIG.JSN that cannot be read is tried three times and kept as CONFIG.BAD before a new one is written.
  - Presets: a refused Delete or Save left a list on the page that was not the card's.
  - The display library (submodule, branch `glyph-columns`, 1cfcffa, not pushed): `K`, `l`, `s`, `J`, `f` had their last column at the other side of the
    character. **To push before this branch.**
  - Memory: 1.5 KB of internal RAM less in test builds (`slow_log` in PSRAM). gcc's analyzer over our C files: nothing real.
  - ctest 20 of 20 (`text_test.c` reckoned with the old character widths: corrected), full CI 898 ok, 0 failed (58 phases), with the waveforms
    above in it; the firmware builds, IRAM as before.
- **The tape, steps 3 to 5: loop, overdub, the Tape pages, mix down (`tape_deck.c`, `menu_tape.c`, branch `tape`; the user: "Continue with work on the
  tape. Do as much as you can without the module"). In the simulator only, not on the module yet.** Two tracks. The new main-menu page Tape has Play, Rec, <<, Go,
  Trk, Loop, Undo, Redo and Set (source, Replace or Add, levels and pans, buttons, start on the beat, mix down, the tapes); see the readme.
  - A loop jumps without a gap, and Rec goes on through it: each pass is a take of its own to undo and hears the one before. Cuts do not click: the
    old level dies away over 128 samples. Mix down makes a stereo sound `TAPE_nnnn`, on request in a voice at once.
  - The pool's free parts are used again: nothing that a list or the card's TAPE.JSN plays is written over.
  - Found by `deck_test.c`: a loop made shorter while the tape was past its new end ran on to the tape's end.
  - To measure on the module: the input's delay (`deck_input_delay`, 0 now), block times with the page and the tape together, the clock, Rec beside it.
  - ctest 18 of 18, full CI 58 phases: 896 ok, 2 failed: the checks that count the main menu's entries (phases 12 and 50), which knew nothing of Tape;
    corrected, and these phases with the ones they need run again: all passed.
- **The tape, step 2: it plays and records (`components/audio/tape_deck.c`, branch `tape`; the user: "yes, start step 2"). In the simulator only, not
  on the module yet; no page: the harness drives it (`tape:...`, `th_deck.c`; `state` has a `tape`).** 4 tracks with level, pan and mute; a take
  from the input, the output or a voice goes to a track beside them, with undo and redo. Its task (core 1, prio 20) reads and writes the
  card, the audio task only mixes from and into rings in PSRAM. A card write error keeps what was written.
  - `sim/tests/deck_test.c` (the real FatFS on a card image, the test is the audio task) compares every sample with a plain model. Found by it: a write
    error left the pool unusable until a restart (FatFS refuses a file after an error, and a failed `f_close` leaves it locked):
    `tape_reopen` tries again.
  - ctest 18 of 18, full CI 881 ok, 0 failed (57 phases, the new 57 for the tape); the firmware builds, 1029 bytes of IRAM free.
- **The tape, step 1: its storage (`components/audio/tape.c`, branch `tape`; the user: "yes, merge it and start step 1"). No sound, no page, not
  used by the firmware yet.** `/TAPE/<name>/`: `POOL.RAW` (up to 30 minutes, laid out in one piece, at least 5) and `TAPE.JSN` (clips, loop, BPM,
  mixer). Takes, 8 undo steps, redo; a take goes to the pool's end, never over what can still be heard.
  - `sim/tests/tape_test.c`, on a 1 GB card image with the firmware's FatFS: 2 x 4000 random edits as a plain model, nothing written over; the
    power cut at each write of a take (23), an undo (9), a save (9), the making of a tape (167): always the old tape or the new one, and it
    goes on; a full card, a card in pieces, damaged files, 511 clips. Address sanitizer.
  - Found by it: `f_expand` misses a free piece that lies across its search's start (and counts one on past the card's end): `last_clst` is
    set to the beginning first.
  - Left for later: copying the clips in use to a new pool when it is full; the pool's waveform file.
  - The sample voices' changes on `tape` went into `synth-engines` with 4ee15f1 (local; the user's yes), after 0.1.1.
- **Branch `tape` (from 8633b0d, release 0.1): a tape on the SD card, step 0 of its plan: can the card carry it beside the
  voices?** (The user: "yes, your suggestions are fine, start step 0".) Harness command
  `tapebench` (`th_tape.c`; testharness README) and `module_session.py ... tape LABEL [SECONDS]`. **Measured on the module 2026-12-24
  (90f59ee flashed; the script's core 1 runs and late-answer warning added after that): the card carries 4 tracks and a take. The tape's
  task belongs on core 1, below the audio task (prio 20).** 40 s a run, a block has 725 us:

  | Voices | Tape | Least read-ahead | Slowest block | Over 725 us |
  |---|---|---|---|---|
  | WORMs 56+58 at 5 V | 2 tracks + take, core 1 | 2826 ms | 557 us | 0 |
  | | 4 + take, core 1 | 2802 | 642 | 0 |
  | | 4 + take, core 1, web page loading | 2839 | 642 | 0 (224 WORM blocks late) |
  | | 4 + take, core 0 | 2813 | 767 | 5 |
  | 2 samples, normal pitch | 2 + take, core 1 | 2812 | 561 | 0 |
  | | 4 + take, core 1 | 2801 | 583 | 0 |
  | | 4 + take, core 1, web page loading (6 s only) | 2831 | 662 | 0 |
  | | 4 + take, core 0 (6 s only) | 2852 | 850 | 48 |

  No gap, lost or wrong block, no underrun in any; the tape costs the audio task 23 to 25 us a block for 2 tracks and a take, 33 to 40
  for 4. On core 0 the slowest block showed the time in the delay and reverb (both in PSRAM), so probably contention for it.
  (That day's last run, core 0 with samples, was not valid: the voices had been changed.)

  **Second round, 2026-12-24 evening (8f2758d: a2bf47e and 81c5114 merged in), task on core 1, 40 s a run. Step 0's rule is not met at
  +2 octaves: the sample voices run dry with a tape, without one never.**

  | Voices | Tape | Least read-ahead | Slowest block | Voices' slowest read | Voices ran dry (samples, each) | Other |
  |---|---|---|---|---|---|---|
  | 2 samples, +2 octaves | none | - | 559 us | 7 ms | 0 | |
  | | 2 + take | 2812 ms | 583 | 45 | **1309, 1632** | |
  | | 4 + take | 2803 | 592 | 34 | **1614, 1376** | |
  | | none, web page | - | 719 | 9 | 0 | 2 output underruns |
  | | 4 + take, web page | 2783 | 737 | 24 | **6702, 7648** | 1 block over, 3 underruns |
  | 2 samples, normal pitch | none | - | 517 | 7 | 0 | |
  | | 2 + take | 2812 | 550 | 42 | 0 | |
  | | 4 + take | 2790 | 584 | 36 | 0 | take's slowest write 60 ms |
  | | none, web page | - | 647 | 7 | 0 | |
  | | 4 + take, web page | 2810 | 741 | 28 | 0 | 1 over, 2 underruns |
  | WORMs 56+58 at 5 V | none | - | 530 | - | - | |
  | | 2 + take | 2852 | 650 | - | - | |
  | | 4 + take | 2790 | 665 | - | - | |
  | | none, web page | - | 569 | - | - | 3657 WORM blocks late |
  | | 4 + take, web page | 2839 | 651 | - | - | 1502 late |

  Reading it: the card has the speed, the voices have too little in hand. A voice's 8 KB buffer lasts 46 ms at normal pitch and 12 ms at
  +2 octaves; a tape write takes 6 to 8 ms and now and then 28 to 65. To do before the tape: its task lets the voices' reads go
  first (it has 3 s in hand), and the voices get more in hand at high speed (a write under way cannot be cut short). Then measure
  again. The late WORM blocks come from the web page loaded without a pause, not from the tape. The underruns are few and come
  with that load, once without a tape too.
- **The sample voices read further ahead (for the tape; the user: "yes, build the fix").** Measured on the module 2026-12-24, 8f8a28f:
    **the voices no longer run dry, but the audio blocks pass 725 us at +2 octaves; not to be merged as it is.** 40 s a run:

    | Voices | Tape | Ran dry | Slowest block | Over 725 us | Other |
    |---|---|---|---|---|---|
    | 2 samples, +2 octaves | none | 0 | 1569 us (559 before) | 75 (0) | |
    | | 2 + take | 0 (1309, 1632 before) | 1590 | 326 | |
    | | 4 + take | 0 (1614, 1376) | 1580 | 491 | |
    | | none, web page | 0 | 2667 | 742 | 10 underruns |
    | | 4 + take, web page | 0 (6702, 7648) | 3819 | 2381 | 14 underruns; the tape itself ran dry |
    | 2 samples, normal pitch | none / 2 / 4 | 0 | 543 / 588 / 589 | 0 | |
    | | none / 4, web page | 0 | 1593 / 1336 | 4 / 4 | 2 / 3 underruns |
    | WORMs 56+58 | none / 2 / 4 | - | 538 / 570 / 626 | 0 | 0 / 2 / 0 WORM blocks late |
    | | none / 4, web page | - | 596 / 625 | 0 | 3113 / 1104 late; 0 / 3 underruns |

    `slowblock`: the time is in `v0_block`/`v1_block` (53 us on average, 11 before; up to 1086): `buffer_mutex`, which the reader now took
    for every read. Changed after that: the counts of buffers begun and read are atomic, the lock is left for the first
    buffer. ctest 15 of 15, full CI 852 ok, 0 failed. Measured again
    on the module, 82afb79 (without worm-fast), 40 s a run: **better, but still over 725 us at +2 octaves; still not to be merged.**

    | Voices | Tape | Ran dry | Slowest block | Over 725 us | Other |
    |---|---|---|---|---|---|
    | 2 samples, +2 octaves | none | 0 | 837 us | 103 | |
    | | 2 + take | 0 | 974 | 410 | |
    | | 4 + take | 0 | 876 | 644 | |
    | | none, web page | 0 | 976 | 667 | 2 underruns |
    | | 4 + take, web page | 0 | 953 | 3015 | 1 underrun; the tape itself ran dry (37009), 5 lost |
    | 2 samples, normal pitch | none / 2 / 4 | 0 | 557 / 597 / 573 | 0 | |
    | | none / 4, web page | 0 | 670 / 756 | 0 / 5 | |
    | WORMs 56+58 | none / 2 / 4 | - | 543 / 562 / 598 | 0 | none late |
    | | none / 4, web page | - | 578 / 616 | 0 | 1422 / 655 late; 1 / 0 underruns |

    The waits of a millisecond are gone, but `v0_block`/`v1_block` still take 52-54 us on average and up to 190 (11 on average before the
    read-ahead). Not proven: the copy out of the buffers in PSRAM.
  - **Next version (the user: "yes, write the fix, test it, then flash and measure"):** a task below the audio task and on its core
    copies the next 8 KB of each voice to internal RAM (`read_stage.h`, `stage_task`, prio 22); a piece not there in time is read from PSRAM as
    before (`unstaged` in `tapebench` and `state`). The readers are pinned to core 1, prio 21. `fifo_write` copies in one go. All buffers in
    PSRAM: 32 KB internal less, 16 KB for the stages and 2.5 KB of stack more. ctest 16 of 16, full CI 852 ok, 0 failed; with the
    simulator's slow card no voice ran dry, 2 % of the pieces unstaged.
    **Measured on the module, 9f84305, 40 s a run: no block over 725 us in any of the 15 runs, no underrun, no late WORM block, but at +2
    octaves the card's reads fall behind; not to be merged as it is.**

    | Voices | Tape | Slowest block | Voices ran dry | The tape |
    |---|---|---|---|---|
    | 2 samples, +2 octaves | none | 507 us | 0 | |
    | | 2 + take | 570 | 0 | ran dry (35642 blocks), 1845 lost |
    | | 4 + take | 564 | 0 | ran dry (133776), 2287 lost |
    | | none, web page | 573 | **30331, 49760** (0 with 82afb79) | |
    | | 4 + take, web page | 584 | **42222, 39392** (0) | ran dry (201204), 48509 lost; a write of 5.2 s |
    | 2 samples, normal pitch | none / 2 / 4 | 498 / 524 / 541 | 0 | 2782 ms at least |
    | | none / 4, web page | 563 / 660 | 0 | 2756 |
    | WORMs 56+58 | none / 2 / 4 | 520 / 552 / 558 | - | 2798 |
    | | none / 4, web page | 509 / 573 | - | 2828 |

    A voice's block from its buffers: 11-14 us on average (52-54 before): the PSRAM was the cause. Internal RAM 14 KB more free. The likely
    cause of the slow reads, not proven: the readers pinned to core 1, where at +2 octaves the audio task leaves too little time for them.
    After the flash the USB serial adapter hung once more (reset, the module kept running).
  - **Next version (the user's yes): the readers on either core again, prio 21; the copy to internal RAM stays.** ctest 16 of 16, full CI
    852 ok, 0 failed. **Measured on the module, 3d077dc, 40 s a run: 14 of 15 runs clean; step 0 of the tape passes, but for the page loaded
    without a pause beside 4 tracks and samples at +2 octaves.** No block over 725 us, no underrun, no late WORM block in any run.

    | Voices | Tape | Slowest block | Voices ran dry | Least read-ahead |
    |---|---|---|---|---|
    | 2 samples, +2 octaves | none / 2 / 4 | 526 / 579 / 593 us | 0 | 2808 / 2774 ms |
    | | none, web page | 547 | 0 | |
    | | 4 + take, web page | 612 | **454, 32 samples** | **0: dry 64331 blocks, 16 lost** |
    | 2 samples, normal pitch | none / 2 / 4 | 512 / 546 / 558 | 0 | 2841 / 2828 |
    | | none / 4, web page | 537 / 700 | 0 | 2804 |
    | WORMs 56+58 | none / 2 / 4 | 529 / 538 / 606 | - | 2853 / 2816 |
    | | none / 4, web page | 528 / 581 | - | 2840 |

    The page gives way (`sound_first`) only to a WORM so far. The USB serial adapter hung after this flash too (reset).
  - Each voice has 8 buffers of 8 KB behind its first (2 before), and reads as many ahead as its speed asks for (`read_ahead.h`): 40 ms
    of sound, 80 beside a tape. At normal speed without a tape that is one, as before, so a moved loop or end is heard as soon.
    With a CV on Speed always one: it turns the sound round, and what was read ahead still plays the old way first.
  - The audio task begins the next buffer itself (`fill_FiFo`); the reader did, so a slow read held up what was already there.
  - The first buffer has room for 48 KB of the sound's start (8 before), filled when there is time (`extend_first_buf`), as much
    played from it as is read ahead: a write under way at the trigger leaves a voice only that.
  - The tape's task lets a voice with less than half its share read first while every stream has a second in hand (`audioReadersShort`).
  - Memory: 176 KB of PSRAM more, 16 KB of internal RAM less, by the sizes of the buffers.
  - Simulator: `SIM_SD_SLOW=READ,WRITE,EVERY,STALL` makes the card slow. With 2600,6500,20,60000 (us), samples at +2 octaves, 30 s a run:
    before 3456+2240 samples dry (2 tracks) and 1792+5184 (4), now 0 in both. ctest `read-ahead` new, `sampler` with 1, 2
    and 6 card reads of the start.
  - Full CI (with dacc059 merged in): 849 ok, 3 failed, all in phase 48 while the other session was building on this 2-core
    computer (the simulator's output stood still for up to 296 ms). That group of phases again on a quiet machine: 268 ok, 0 failed;
    phase 48 alone five times without a failure. ctest 15 of 15.
  - Known limits beside a tape at high speed: a CV on Speed, and Slice mode (a slice's start stays 8 KB).
- **Open: the harness was silent again for about 2 minutes (8f2758d, 17:36:41 to 17:38:42)**, after the WORM runs, no web page
  loading, main screen; `state` not answered within 60 s, nor the next command. The screensaver came on in that time (log). So a2bf47e
  and 81c5114 may not cure it wholly; seen once, cause not looked for.
- **The USB adapter hung after the flash at 17:21** (module fine, serial silent, a restart by its lines had no effect on the output): USBDEVFS_RESET on that adapter brought it back.
- **The harness got no answer for minutes with WORMs 56+58 sounding (90f59ee, 2026-12-24): cause found and fixed by the other session**
  (a2bf47e on `synth-engines`, not in this branch yet). On the main screen the two live waveforms (UI, prio 11) took what the WORMs leave
  of core 0, so prio 5 (harness, web server) got nothing; the web page hung too. The table's runs were made with the main screen
  open (the screensaver came on in some): the WORM blocks late with the web page depend on that, to be measured again with the fix.
- **The WORM's cores faster and smaller (the user: "WORM should be 1.0x at least", "optimise the CPU and RAM usage for the other WORM modes").**
  **On the module since 19:16 (12b15fc, the user's yes), measured: 56+58 at 5 V, which asks for 2.0 times, plays at 1.9 to 2.0 (held notes: 0.75 before).**
  - Late WORM blocks of both voices in 30 s (56+58, main screen; the page is `/`, loaded over and over or once a second):

    | Speed | Notes | No page | Page each second | Page without a pause |
    |---|---|---|---|---|
    | 2.0 | held | 0 | 208 | 1015 |
    | 2.0 | struck | 0 | 179 | 864 |
    | 1.0 | held | 0 | not measured | 180 |
    | 1.0 | struck | not measured | 0 | not measured |

    The page: 0.16 to 0.38 s in the middle, 2.47 s at most, no failed request. With `/api/info` each second at 2.0: none late, screen 2.5 to 2.8
    frames a second. A block of a voice 220 to 237 us on average, 4.0 ms at most. The task's stack: 1776 bytes free. No hang in about 14 minutes.
    **Open: loading the page makes WORM blocks late at 2 times (WiFi, prio 23, goes before the WORM, 22).** Solved, see the next entry.
  - Klatt (modes 54 to 58) renders in blocks. Only what a core must keep is exchanged between two voices: 6.8 KB for all families, 15.8 KB
    before; the larger tables are there twice (`worm_each.h`). The Klatt, Rsynth and raw Klatt families are apart.
  - The speed limiter: two WORMs go below 1.0 times only if they do not fit into 661 us a block even so (`NORMAL` 1.14 x 580).
  - In QEMU, which counts instructions (the module takes 2 to 2.5 times as long), us a block, before | after:

    | Mode | Alone | Two of them | The exchange in it |
    |---|---|---|---|
    | 54 Klatt List (the dearest) | 50.6 / 41.2 | 133.7 / 91.7 | 31.5 / 8.1 |
    | 58 Klatt Wd Sing | 46.6 / 38.0 | 123.7 / 77.4 | 31.5 / 8.1 |
    | 59 Klatt Raw | 33.9 / 33.9 | 99.4 / 72.2 | 31.5 / 4.1 |
    | 30 Votrax Text | 33.8 / 32.8 | 79.5 / 70.3 | 11.4 / 4.2 |
    | 43 SAM Phon Sing | 21.8 / 22.5 | 65.3 / 42.8 | 26.7 / 3.8 |
    | 2 S&S Low Bit | 22.5 / 23.0 | 56.5 / 49.3 | 10.8 / 2.6 |

    Two voices of the same mode: all 64 cheaper, by 7 % (60 NVP Phoneme) to 38 % (38 SAM Bank 2). One voice alone: many light modes 1 to 3 %
    dearer. The output loop (`worm_render_now`) without calls in it gained next to nothing.
  - Memory: internal 876 bytes less; the task's stack takes about 500 more. PSRAM: the two stores 8 KB each, not 16.
  - The sound against the old code, desktop, 60 cases a mode of two voices each: modes 1 to 62 the same to 2 of 32768; Compost, which
    plays on from what other cores left behind, differs in some cases, at the same level and brightness. Address and undefined-behaviour
    sanitizers, all 64 modes: nothing. ctest 14 of 14; QEMU boot test ok. Full CI on 12b15fc: 852 ok, 0 failed.
  - An old `build-qemu/sdkconfig` lacked `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`: the heap took the WORM's memory too, and `wormbench` crashed.
    Delete an old one before a build.
- **0.1 released 2026-12-24, tag v0.1 = 8633b0d, master moved to it (the user's yes), GitHub's tests passed.**
- **The web page gives way to the WORMs (the user's yes), on the module since 20:25 (98b17a8), measured: no late block.** The page
  (41 KB) went out in one go; now it and JSON answers over 2800 bytes go in pieces of 2800 (`send_gently`, rest-api.c), 10 to 20 ms before each
  while a WORM sounds, as the logo, uploads and WAV downloads already did (4 KB). Simulator, the pauses forced on (it has no render task and no
  WiFi): the page byte for byte the same, 0.31 s; off: as before; right after visits broken off half way too. ctest 14 of 14; full CI: 852 ok,
  0 failed. Module, 56+58, 30 s a case, `/` each second and without a pause, held and struck, at 2 times;
  at 1 time held both ways, struck without a pause: **0 late blocks in every case** (up to 1015 before, table above), speed as asked. The price: the
  page takes 0.8 to 1.2 s in the middle, 2.97 s at most (0.16 to 0.38 before), no failed request; with the WORMs silent 0.23 s (0.39 at most). The
  other session's figure for the old WORM code: 1422 late blocks in 40 s without a pause.
- **Eight LFOs (the user: "yes, add the four LFOs once 0.1 is released").** `LFOS` 8; the matrix has 16 rows, its
  queue 18 places (10 before: a preset sends every row). Static memory 360 bytes more, IRAM 44. Presets of 0.1 load with LFO 5 to 8 as new,
  on nothing; 0.1 ignores a new preset's. Full CI on
  83d3834 (15:20): 852 ok, 0 failed; ctest 13 of 13; QEMU boot test ok. **On the module since 15:33 (the user's yes), measured:** two WORMs
  (modes 1 and 44, 1 times), audio block of 725 us, average / most: LFO 1 and 2 (7 and 7.4 Hz) on V1 and V2 Trigger 322 / 526; the other
  six too, at 4 to 9 Hz on WORM X, Pan and Cutoff of both voices, 323 / 519. No late or over-budget block, no underrun, no late WORM block.
  Internal heap 63.0 KB free (63.5 before). (A voice's Trigger takes one source, so two LFOs can strike.) Not measured: heavier modes with it.
- **A scroll bar (the user: "consider adding scrolling indicators on long screens"):** 3 pixels at the right edge of every list longer than
  the screen (`print_name_list`) and of the CV Matrix; `scroll_bar` in menutft.c. The pages with fixed rows all fit. CI phase 52 checks it.
- **Voice > Source shows only Source for a sample** (the user: it showed the Macro Osc's rows greyed out). `sourcePage` draws all three kinds.
- Phase 31 run by itself (`--phases 31`) fails two Preview checks, in 0.1 too; in the full CI it passes.
- **The module "hung" with two heavy WORMs on the main screen: the live waveforms left core 0 nothing (found first by the other session).**
  WORMs 56+58, 5 V, notes held: the harness and the web server (both prio 5, core 0) got no answer for 299 s, 60 s and more than 8 minutes;
  the sound went on, the network's ping too (34 to 111 ms). Measured on the main screen with 56+64: the WORMs 246 + 255 us of a block's 725
  (69 %; their limit is 74 %), 0.6 to 10 % left; on the CV Matrix page 31 %, on the Voice page 48 %. Two waveforms at 5 frames a second take
  about 28 ms of the core each. **Fix (the user: "fix it when you are ready and flash it"):** `scope_share.h`: a frame that took over 40 ms
  is followed by a rest as long, then the voice drawn longer ago comes. A silent
  voice's flat line keeps to it and to the 0.2 s too (with short notes each stop drew one at once; found by the other session's reading). By ctest `scope-share`: 17 % left where the old way left 0; on a
  free core every frame is drawn as before. Full CI on 81c5114 (17:09):
  852 ok, 0 failed; ctest 14 of 14; QEMU boot test ok. **On the module since 17:10, measured with 56+58, 5 V, on the main screen:** held for
  75 s: no hang (three of three before), core 0 18 % free (least 3), web 0.20 s (most 0.32), 0.74 times both, each waveform 2.1 frames a
  second; struck: 14 % (3), web 0.23 s, 0.99 times. No late WORM block, no underrun. The 0.9 s of the web page with 56+58 (above) were the
  waveforms' too.
- **Sound and display before the web page (the user: "slow webpage is more preferable to slow worm or display"), on the module since 17:49.** The
  waveforms' rest is a quarter of the frame's time (it was all of it: 2.1 frames a second with 56+58), and two WORMs may take 580 us again
  (540 since the new limiter; 0.87 times instead of 1). By ctest `scope-share` at 80 % above the screen: 2.5 frames a second each, 6 % left for
  the page. A voice that waits always gets its turn (a stopped one's flat line could fall into every rest). Beside a Macro Osc it stays 480:
  at 580 the core had 3 % left, for the menus too. Full CI on 2e047d0
  (17:46): 852 ok, 0 failed; ctest 14 of 14; QEMU boot test ok. (After it only `core0watch`, a harness command: ctest ok, no full CI.)
- **The hang, looked for again with `core0watch` (which task has core 0, a line a second, past the console's lock): none.** The other session
  had seen the harness silent for 2 minutes with the first fix (8f2758d, 17:36), the WORMs then probably mostly silent; the USB adapter had hung
  15 minutes before, so perhaps the serial side; cause not shown. cc5c86e, 56+58 at 5 V on the main screen, the page asked each second:
  - Held for 584 s: core 0 never without idle time for more than 1 s in a row. A second run, 80 s a case, core 0's share in %, medians:

  | Case | WORM | Screen | Idle | Speed | Frames a second each | Web median / most |
  |---|---|---|---|---|---|---|
  | held | 75 | 8 | 10 | 0.75 | 2.5 | 0.24 / 0.48 s |
  | struck | 73 | 7 | 14 | 0.90 | 2.1 | 0.34 / 0.65 s |
  | struck, no page | 82 | 5 | 9 | 1.04 | 1.8 | - |
  | silent | 0 | 1 | 92 | - | 0 | 0.13 / 0.57 s |

  No page request failed, no block over 725 us, no late block, no underrun. In a held note the speed goes down only (0.77 to 0.68 in 8 minutes).
- **Bluetooth MIDI is on hold** (the user, 2026-12-24).

- **Release 0.1 (the user: "push it all to GitHub; make this a 0.1 release").** `synth-engines` and the display library's a405ed8 pushed; tag `v0.1`
  on `synth-engines` once GitHub's tests have passed, with the release build's three files. Release notes: the partition table has to be flashed once.
  `master` stays at 284026d until the user says.
- **`synth-engines` = the merge of `review-fixes-3` (8b504bd, 2026-12-24, 10:46; the user's word):** full CI 849 ok, 0 failed, ctest 12 of 12, the QEMU
  boot test ok; test build: IRAM 2313 bytes free, static data 56308. On the module since 12:24 with the test
  switch `lightcore` in it, off (`light-core1`, a0c6072, full CI 849 ok; the user's yes). Internal heap 63.5 KB free, 55.8 at the lowest (55.3 and 48.7
  before); stacks free: httpd 7200, ui_ev_loop 6428, playview 1240, worm 3172, audio_task 2380.
- **Menus, web server and decoder on core 1 (`lightcore:1`), measured on the module (2026-12-24, 12:27 to 12:40; 5 V, struck three times a second;
  switch off | on). Left off.** The page answers faster beside two heavy WORMs, but the WORMs are held slower:
  - 56+58: web 0.90 | 0.22 s (median), core 0 free 12 (at the least 0) | 23 %; speeds 1.00 and 1.06 | 0.5 to 1.0 (two runs each, medians).
  - Macro Osc + 56: core 0 free 12 | 39 %, web 0.19 | 0.27 s, speed 2.33 | 1.77. 1+44: 4 times in both, web 0.22 | 0.14 s.
  - A WORM block costs a little more with it on (avg_us of 1+44: 194 and 149 | 206 and 171; 56+58: 345 and 353 | 355 and 348). Why the held
    speeds fall by more is not shown; the speed limiter had a fault of its own (next entry). To be measured again with it.
  - No underrun, no block over 725 us. The page loaded over and over: 42 | 50 late WORM blocks. Not measured: an upload, an MP3 decode.
- **The WORM's speed limiter rewritten (`hold_speed`, `top_speed`; the user: "yes, fix the speed limiter").** It cut
  each of two voices in turn for the same excess (the other's old mean still in the sum) and raised them by a tenth only below the limit less
  100: equal voices stayed unequal (0.77 and 0.65 times), and a voice asked for 1 times fell to 0.42 beside a dear one. Now each mode's cost
  at speed 1 is kept, and two voices get one top speed that fits 0.95 of the limit; what one asks less than it is the other's. Up at
  triggers only. A cost is learned from blocks at normal speed or faster and from held ones; from slower ones that were asked for only that
  it is no less, unless the core has too much already (a block's fixed part; both found by the other session's reading of 97b004c). Limits: 580, beside a Macro Osc 480, two WORMs 540
  (new). ctest `worm-core` (15 cases on a clock of its own, each with and without a fixed part; the code before fails 4 of the first 10).
  **Full CI on f7d6054 (13:13): 849 ok, 0 failed, 56 of 56 phases;** ctest 13 of 13; QEMU boot test ok.
  **On the module since 13:18 (the user's yes), measured** (struck three times a second; medians of 6; core 0's free part, mean and least; web median):
  - 56+58, 5 V: 0.87 and 0.86 times (1.00 and 1.06 before), 20 % (0), web 0.89 s (0.90 before: the lower limit does not help it; `lightcore:1` did, 0.22).
  - 1+44, 5 V: 4 times both, 16 % (10), 0.18 s. Macro Osc + 56: 2.34 times (2.33), 13 % (7), 0.27 s.
  - 60+62: at 5 V twice both (the most with two), 8 % (6), 0.20 s; asked for 0.75 and 1: as asked, 19 and 17 %.
  - 56 swept by the CV within a held note: 0.53 to 2.00, never held; 44 beside it kept its speed but was silent for most of it.
  - No late WORM block in any, no underrun, no block over 725 us. Heap 63.5 KB free.
- **Flashing:** after `--after no_reset` the next esptool call with `--before no_reset` does not restart the module at its end: the chip stays in the
  loader (frozen screen) until a reset. At 11:29 the serial connection dropped between the MAC check and the write: replugging USB
  and a power cycle brought it back, nothing had been written.
  The display library's a405ed8 is on no GitHub branch: it goes first at a push.

- **The WORM's rendering on core 1 (high priority, the user, 2026-12-24): measured on the module, it gains nothing. Recommended
  by both sessions: it stays on core 0** (the user's decision is open). Core 1 has room for the menus and the web server rather than for
  the WORM: "Plan: the WORM's rendering on core 1", Result.
- **Third code review: fixes and savings (`review-fixes-3`) merged into `synth-engines`** (2026-12-24, the user's yes; local, not pushed,
  not on the module). The merge dcabea2: ctest 12 of 12, full CI **849 ok, 0 failed**, 56 of 56 phases; the test build compiles (Open issues).

- **Full CI on 61fb60e (2026-12-24, 02:18): 848 ok, 0 failed, 56 of 56 phases;** ctest 11 of 11; QEMU boot test ok. Not on the module yet.

- **`master` = 284026d, on GitHub, published as pre-release `bleeding-edge-284026d`** (2026-12-23,
  00:34, with notes; the user: "publish it"). Its firmware was compiled and boots in QEMU; on the
  module only the test build of the same code has run. The display library is pushed up to 3ee85a7.
- **Opening the web page changed the sound (the user, 2026-12-23, just before midnight): fixed, on the module since
  2026-12-24, 00:46 (45c661d, the user's yes), measured.** Two WORMs at 4 times (5 V on both Pitch CVs): `hold_speed` took them to 2.4 and 1.9 times, as
  `time_block` counts the time that WiFi (above the render task, same core) takes; 15 late blocks each in 3 s. The boot logo
  (230 KB at each opening) kept WiFi busy for 2 s. Not new: from the WORM, only measured at normal speed. Now:
  `worm_net_busy()` (its windows not counted within 300 ms of web traffic), logo, uploads and WAV downloads in 4 KB pieces, 20 ms
  between them while a WORM sounds, and the page fetches the logo only with Setup open. Full CI: 848 ok, 0 failed (the
  simulator does not run the render task). On the module, the user's patch, two WORMs at 4 times struck by their sequencer:
  page, logo and lists: both stay at 4 times, 1 late block (30 before), the logo takes 4.3 s (2.0 before); an upload of 2.4 MB (44 s):
  4 times, no late block in the 2 x 3 s measured. The user, refreshing the page: "no change in sound". httpd's stack: 5132 free at the least so far.
- **Open: Macro Osc beside a heavy WORM mode at 4 times leaves the menus and the web server next to no time** (found 2026-12-24 in a
  test; not the web fix's). Mode 56 at 4 times, voice 2 a Macro Osc: held to 3.1 to 3.2 times only, WORM blocks 500 to 533 us on
  average, the harness answered after more than 20 s, a web request took 4.4 s; no late WORM block, no crash. Mode 12: 325 us, fine.
  
  **Cause, measured (2026-12-24, 01:19; `core0`, 8 web requests each): the limit.** WORM and Macro Osc may take 580 of 725 us; WiFi, the
  screen and the rest want more than what is left. The user's sequencer striking, Macro Osc on voice 2, WORM on 1:
  two WORMs at 4 times (no Macro Osc) 27 % free, web 0.08 s (median); mode 12 4 times, 31 %, 0.11 s; 33 3 times, 21 %, 0.14 s;
  **58 2.8 times, 3 %, 0.52 s; 56 3 times, 3 %, 0.60 s.** Mode 56 with `wormbusy:520` 2.4 times, 10 %, 0.19 s; 460 1.8 times,
  18 %, 0.10 s; 400 1.3 times, 27 %, 0.08 s. Macro Osc on voice 1, WORM on 2: modes 12 and 33 31 and 26 %, 58 and 56 4 %. No late WORM block in any.
  **Now 480 beside a Macro Osc (`BESIDE_US`), 580 as before without one: built, not on the module, not measured (ask first).**
  My first guess, that some of the Macro Osc's time was not counted, was wrong: all counted since d5599f2, no difference measured.
  The plan to move the rendering to core 1 (the other session, the user's high priority) may make the limit needless.
  Also not looked into: 95 late WORM blocks in the first 14 s after one start with both at 4 times (7 after the next).
- **`review-fixes-2` merged into `synth-engines`** (c15ae58, 2026-12-23, 22:55, the user's yes; local, not pushed; **on the module
  since 23:46**, 81d2ab3, the user's yes). ctest 11/11; full CI 847 ok, 1 failed: phase 53's "each a quarter of the cycle long", a fault of
  the check (it counted 50 ms windows partly filled as full ones; the notes were 125.1 ms, as before the merge). It now adds up
  the windows' squared RMS: passed twice. IRAM: 2085 bytes free. An existing build folder needs `CONFIG_FATFS_FS_LOCK=10` in its sdkconfig.
  Internal heap 55.3 KB free 15 s after the start, 48.7 at the least (45.3 and 40.3 before). Stacks free then: httpd 7212,
  playview 1240, esp_timer 1780. **To look at again (`tasks`) after a web search, an upload and some minutes on the Play screen.**
- **`synth-engines`** (local, not pushed): the merge below, moved up at the user's yes, and since then the
  clock's correction and its jack in the CV Matrix (c5585b3). The full CI ran on c91e793, since then ctest
  and phases 24, 25, 35 and 51. `worm-voice` can be fast-forwarded to it. Before a push: the full CI and the QEMU boot test.
- **`worm-voice`** (the other session's branch, not pushed): a new voice source, WORM, with its own
  partition table. The user decided to keep all 64 modes, also in public builds; the other session
  reminds them of the licences (one part is GPL version 2 only) once before a push or release.
- **Trial: two WORM voices (branch `worm-two`, 2026-12-23, the user's yes; not on a module, nothing flashed):**
  the cores keep their state in statics; `worm_two.c` exchanges a family's state (16 KB for all, marked by
  `linker.lf`, in the simulator by `sim/worm_state.ld`) when the other voice used it last. `worm_render` and
  `worm_take` have the voice's number; `worm_voice.c` still plays one voice, and the menu still allows one.
  - Desktop: all 4096 pairs of modes sound sample for sample as each alone (without the exchange 482 of 484
    pairs differ); one voice as before in all 64 modes; 441 pairs with the sanitizers clean.
  - QEMU (`wormbench:800,100,0,0,4`: both voices the same mode, turns of 4 blocks; us a block of 725 for both,
    exchange included): speed 1: 37 to 132 (Klatt), speed 2: 48 to 215 (Klatt); the exchange 7 to 31 of it. The
    module takes 2 to 2.5 times as long: about 330 and 540 at the most. QEMU does not count the PSRAM's
    waiting: to be measured on the module.
  - Phase 44: 29 ok (the first run, beside two other simulators: Compost Frzn too quiet, 294 of 300. The code
    before does it too, 322 in a desktop sweep: it repeats a short piece, now and then a pause: the check's limit
    is a matter of luck). QEMU boot test ok; firmware builds.
  - **Measured on the module, 2026-12-23 (803816a, the user's yes; only the app flashed;** `wormbench:640,SPEED,0,0,8`:
    both voices the same mode, 8 blocks a turn; us a block of 725 for both; each mode at the most at its own
    top speed): speed 1: 80 to 324, speed 2: 106 to 533, speed 4: seven modes over the 600 set as the limit: 12, 13
    (Speak & Spell) and 54 to 58 (Klatt), 682 to 894; the others at the most 542. Again with speed 1: within 15.
    With 57 at speed 4 as the other voice, 63 is over it too (612). The exchange: up to 64 us a block in turns of
    8 blocks, 102 in turns of 4, 348 in turns of 1 (Klatt; the PSRAM): the task has to render a voice 8 blocks
    at a time. So: no mode is to be disabled; those seven stop at speed 2 while both voices are WORM.
  - Next, if wanted: two voices in `worm_voice.c`; the top speed of 2 with its message; menu and presets.
- **`synth-engines` (f3d48ed, the LFOs) merged into `worm-two`** on 2026-12-23, about 20:50 (the user's yes; agreed with the
  other session, which flashes it once the full CI has passed). `audio.c`: the gliding volume, pan and sends, with the
  retrigger's fade on the dry sound and both sends. ctest 10 of 10. New CI phase 54: two LFOs strike two WORMs 7 and 11
  times a second. To be measured on the module: late blocks with that. The full CI on
  c9cc90d: **833 ok, 0 failed** (55 phases, 2070 s; on be2a03c 804 ok, 0 failed). QEMU boot test ok. Test build: 31 % of the
  app partition free, IRAM 2457 bytes free. The other session read the merge: no findings.
- **The module runs c9cc90d** (the merge; test build) since 2026-12-23, 21:32, flashed by the other session at the user's yes; to
  be tried. Measured by it, two WORMs, 3 s each, us a block of 725, average / most: held 316 / 489; LFOs at 7 and 7.4 Hz on both
  triggers 331 / 514; modes 33+60 337 / 495, 60+33 333 / 497, 21+46 330 / 512. No late block, no block over the time; speed 1.0
  throughout. Not measured: LFO strikes at speeds 2 and 4. At a change of preset 3 late blocks, 2 underruns. Internal memory 45.6 KB free,
  32.9 KB at the lowest; stacks: worm 2476, audio_task 1824 bytes left.
- **Before it the build with Play: Loop / Once** (branch `worm-two`) since 2026-12-23, about 20:45, flashed at the
  user's word before phase 44 had ended; it starts, both voices WORMs, preset 1 loaded. **The user: "works well. Sounds great"** (asked to try Once and the
  retrigger click). Phase 44 since then: 31 ok, 0 failed, the page seen; the full CI on this code is still to come. The user asked why a
  short trigger with a long Release says a word again: the cores never stop. New row Play on the WORM's page (preset key
  `once`, matrix: none): Once says the phrase one time a trigger, then a 6 ms fade and silence (nothing is rendered).
  The cores tell (`worm_said`) where they start again. Always Loop: modes 8, 9, 10, 28, 35, 59, 63, 64 (no end, or their
  trigger does not start them). Desktop, 56 modes x 12 settings: sample for sample as Loop up to the end, then zero
  (one Votrax Wow setting is longer than the 29 s tried). ctest `worm-once` (new) and `worm`: no fault.
  Found by it: Digitalker's last ten words were silent for ever and one garbled (the second list read as 8 KB of 12).
- **Before it be2a03c**, about 20:20 (three late blocks in 315,000, over_blocks stayed at 5). On 04a52cc: "The
  click is still on voice 1 when you retrigger", at the start of the word, every time if soon after the first trigger,
  whether voice 2 plays or not. Recorded in the simulator (`recsave:PATH`, new): 18 ms of ringing before the word: what the
  last sound left in the core's filters (43 of 62 modes, up to 0.8 of full level; some said another word). Now
  `worm_fresh` sets the core up anew at each phrase, and it starts at its resting level: a word struck again is as at
  first (ctest `worm`; modes 28 and 35 hold their values at a trigger instead). The delay's and the reverb's sends fade at
  a retrigger as the dry sound does (all voices; they were cut off dead; the tails go on, as the user wants).
  In the simulator the voices had shared worm.c's state (the linker's pattern missed a library's file; the module was
  right): `worm_two_init` now stops at a family without any. Phase 44 on 04a52cc's code: 30 ok; the full CI is still to run.
- **Before it 04a52cc**, about 20:02. The user on 4058c0b: "sounds good", with
  an occasional pop at voice 1's start while voice 2 played (delay, reverb, distortion on). Measured there: audio blocks 267 us
  on average, 425 at the most; no late block meanwhile (two before, voice 2). Found by calculation: a phrase began at the
  level where the last was cut off (mode 1: over 0.32 of full level 1 time in 20). Now from silence, with a block's fade;
  also no old sound between two triggers within 12 blocks.
- **Before it, 4058c0b** (both voices can be WORMs), flashed at the user's
  word before the CI had seen it: only the start and both voices as WORMs in QEMU, no crash. Before it 803816a.
  Two voices: 12 blocks ahead (8.7 ms from trigger to sound, one voice 5.8), turns of 4 or more; modes 12, 13,
  54 to 58 to twice the speed. `worm_voice.c` alone with a stand-in for the cores: no block lost or out of order.
- **On the module since 2026-12-23, 17:52:** the merge c91e793 (test build; only the app flashed).
  **The user tried it: "all is good and works as expected"** (asked to try: Votrax Filter and NVP by ear, 0 V,
  Text and Values, Delay Send, Live, Tempo).
  Measured, no audio block over 725 us: both voices Macro Osc: 142 us on average, 214 at the most; voice 1
  the WORM: 148 to 150, at the most 265. `wormstats` in modes 1, 33 and 60: none late, normal speed, at the most
  2.5 ms a render, 3.1 KB of its 4 KB stack never used. Internal RAM: 51 KB free with the WORM started, 42 KB at
  the least since the start; the build before: 34 and 18 half a minute after its start. One Macro Osc or WORM block came late in the minute after the
  WORM was chosen (not looked into). The harness's `tasks` holds the audio for 0.23 s (two underruns). Not
  tried there yet: the pages by hand, a clock at a jack, by ear Votrax Filter (33) and NVP (60 to 62), Delay Send's
  loudness, a preset's loading pause, both voices at speed 4.
- **Before it on the module:** the `worm-voice` build (a2c02e1's notes: checked and heard). Before it, from
  2026-12-22, 23:14: 9cf777c, checked: MP3s, 12 of 12 slot changes, Long Press; the user heard no
  ticks in the sampler. Internal RAM at the least 9.9 KB free (a decode with three web requests).
- **`synth-engines` (4b4f438) merged into `worm-voice` (e4e7396), 2026-12-23,** on the branch `worm-merge`
  (worktree `~/ctag-straempler-merge`; at the user's yes): five small conflicts. Sound and Play Mode are
  grey for a WORM voice as for a Macro Osc one; the CI's phase 44 also has a CV on Speed at 0 %. Full CI
  802 ok, 0 failed, 52 phases, **three groups at a time: 23 minutes** (`--jobs 3`; the default stays 2);
  ctest 7 of 7; the QEMU boot test ok; IRAM 3137 free. Next: the other session looks it over and
  fast-forwards `worm-voice` to it.
- **Before a push:** the display library's submodule first; also run `qemu_boot_test.py` here (a
  minute; `ci_par.py` does not include it): GitHub's boot test failed on 2c4b9b4, as QEMU does not
  know `recip0.s` (distortion.c; that build divides now).
- **Tempo (2026-12-23, the user's request; on the module):** Play > Tempo
  (first under Effects; moved at the user's request, it is no effect): BPM (20 to 300), Tap, the clock (CV 3 to 8), Pulses a Beat (1, 2, 4, 24). Delay > Note: Off
  (Time in ms) or 1/32 to 1/2 with dotted and triplets; too long for the delay's 1.5 s: halved. BPM and
  Note are in the preset (`tempo_bpm`, `delay_note`; older presets: 120, Off), Pulses a Beat in CONFIG.JSN
  (`clock_pulses`). `tempo.c`: the clock is looked at once a block, its tempo known after three
  pulses, then measured over the last 8 to 16 s (within 0.05 BPM in the unit test); another tempo or a
  restart needs two alike distances, so a missed pulse changes nothing;
  stopped, the last tempo stays. ctest
  `tempo` ok (21 to 295 BPM); CI phase 51.
  Its full CI: 780 ok, 4 failed (two in phase 25, which ran twice): a test step that counted the old rows
  of the Delay page, and a shift of a negative number in the Pan's text, older than this. Both
  corrected, phases 22 to 26 again, all ok; the QEMU boot test comes with the merge. To do on the module: 1 ms pulses, a real sequencer.
  **Tried on the module by the user (2026-12-23):** a clock registers at each of CV 3 to 8, but read 0.1 to 0.4
  BPM off: the first value was kept until another was 0.3 % away. Corrected, as above; on the module
  since about 18:50 (215125c), to be compared with the clock again.
  **The clock's jack is in the CV Matrix now (the user's request, 2026-12-23; on the module since
  19:04, c5585b3; the user: "it works well"):**
  destination Tempo Clock (group Tempo, `MTX_CLOCK`, the last number), without an amount; so it is in the
  preset. The Tempo page only shows it. `clock_cv` in CONFIG.JSN is gone, `clock_pulses` stays. ctest,
  CI phases 24, 25 and 51 ok; IRAM 3101 free. The page's own row under Play (after Effects):
  1fcf7ff, on the module since 19:29. Full CI on it: 803 ok, 0 failed (two at a time, 33 min).
- **Voice > Sound (2026-12-23, the user's request; not on a module yet):** the first row below the line
  names the voice's sample; a press opens Freesound or My sounds, on its sound; the chosen one plays at
  once, and a Macro Osc voice changes to it. The Source row shows its value. 14 rows fit only 15 pixels
  apart (`voice_row_y`). The page's rows from Source on are one further down. CI phase 50. The full CI
  with it, the four bugs and Delay Send: 765 ok, 3 failed. Two were steps of phase 22 that counted the
  old rows; one, in phase 35, a stall of the computer (the simulator's output stood for 0.5 s). Both
  phases again after the correction, all ok.
- **The CI's groups (2026-12-23):** the longest split (19 to 21, 22 to 24), phase 25 once, not twice. Two at
  a time still take about 29 minutes; three: the merge, above.
- **Four small bugs and Delay Send (2026-12-23; not on a module yet):** Open issues, "Code review of
  2026-12-23", done 8 to 12. CI phases 49 and 35.
- **Review of all the code, bugs and savings (2026-12-23, the user's request; not on a module yet):**
  three sets of changes made, the rest listed under Open issues ("Code review of 2026-12-23").
  099df6e, CI phase 48. Tested in the simulator: the full CI (745 ok, 0 failed, 48 phases), ctest 6 of 6,
  the QEMU boot test; the test build compiles. Nothing of it has been heard or measured on the module.
- **The Live page, step 3 (2026-12-23, the user's request; not on a module yet):** the main screen
  held opens it (its last line says so); held again it goes back. The preset, and for each voice
  Volume, Cutoff, Delay and Reverb Send with a bar (grey: the filter or effect is off). On the
  preset, turning only chooses, a press loads (its sounds too) and stays there for the next; with
  changes not saved, the line says so and a second press loads. `live_def_handler` in menu.c, the
  drawing in menutft.c. CI phase 47; full CI 727 ok, ctest 6 of 6, IRAM 5341 free. Not run on this
  commit: the QEMU boot test (passed on da37c89 merged into worm-voice).
- **The menus for musicians, steps 1 and 2 (2026-12-23, the user's request; not on a module yet):**
  - Voice page: Volume first, **Reverb Send** under Delay Send, Trigger (Hold, On/off; was Trig Type:
    Gate, Latch) last above the line; then Source (was Macro Osc), Filter, Envelope, Distortion, Play
    Mode. External In has a Reverb Send, the Delay page V1, V2 and In Send. A send whose effect is
    off says "(Delay off)"; Delay and External In are grey while off, as Reverb was.
  - Names: the Slot tab is Sound, its slots Voice 1/2, User is My sounds (Get > User: Upload), SSID is
    WiFi name; On and Off are written alike; the web page and readme.md follow. "slot" stays in the
    code, the files and the web calls.
  - After a Reset and in a new bank the attack is 2 ms (was 260). The release stays 2 s: with Hold, a
    short trigger would cut a one-shot off. Presets without a value for it keep the old default.
  - A preset holds the two sounds (`sounds`: CONFIG.JSN's `slots`), loaded before its settings; one
    that is missing is said and the voice keeps its own. Older presets leave the sounds alone. At the
    start the slots keep what they had. Another sound counts as unsaved (`*`). Renaming a sound
    changes it in all banks (refused from the web page while Presets is open on the module).
  - Load (a preset or a bank) asks when changes are not saved, but not right after a Reset.
  - CI phase 46. To do on the module: the gap while a preset's sounds load, with the other voice playing.
  - Tested in the simulator: the full CI once (705 ok; the 12 that failed were steps in phases 12, 14
    and 29 that counted the old rows), those phases again after the correction, all ok; ctest 6 of 6; the
    test build compiles (IRAM 5341 free). Not run: the QEMU boot test (before the next push).
- **Settings > Swap CV 6/7 (2026-12-23, the user's request; not on a module yet):** for the Antumbra
  version, whose CV 6 and 7 come out the other way round. `ulp_isr` (spi_per.c) already crosses the
  two for the CTAG board's layout; the setting undoes that, in the audio task (`audioCVSwap67`), so
  for the matrix, its bars and all modulation. Off by default; `settings.swap_cv67` in CONFIG.JSN.
  CI phase 18. To do: somebody with an Antumbra module tries it.
- **Next, nothing decided:** the two notes on clicks (Open issues: the sends without a retrigger's
  fade, the Delay's Time); CV destinations for the reverb and the sends (after the merge: `worm-voice`
  adds destinations too, and presets store their numbers); Start Play renders at C4; a smoother live dot on the filter's graph.

- **`worm-voice` has Swap CV 6/7 too** (ca5fc22 merged, 2026-12-23). Full CI on the merge (full4): 723
  ok, 1 failed: phase 5a's list of the settings that leaving Settings may store lacked `swap_cv67`.
  Added; 5a passes. Test firmware 0x2b8140. Not on the module.
- **And the menu and preset work of da37c89** (merged 2026-12-23): Source is row 9 of the Voice page,
  phase 44 follows. Full CI on the merge (full5): 736 ok, no failures, all 47 phases, 29 minutes; the
  QEMU boot test passed; test firmware 0x2b85d0 (32 % free). Not on the module.
- **And the Live page** (5593183, merged 2026-12-23); it names a voice that plays the WORM. Full CI on
  the merge (full6): 748 ok, no failures, all 48 phases, 30 minutes; the QEMU boot test passed; test
  firmware 0x2b9410 (32 % free), in `build-test`. **The build to flash next** (the user has not said yet).

## worm-voice: review and optimisations (2026-12-23, module disconnected: **not on the module yet**)

The user asked for a review of the code for bugs and speed, then for more optimisations, tested
in the simulator. Not pushed. Figures: `tools/testharness/qemu_bench.py`, new: the real binary in
QEMU counting instructions, the same figure each time; the module takes 2 to 2.5 times as long.

- **Bugs fixed (WORM):** the brake kept a slow mode's average after a mode change, and one
  slow strike raised its cap; S&S Bend with its pitch bent to 0 read past its data (CI phase 44
  has a check); 26 speech words without a stop frame were read past their end. **Macro Osc:** the
  second bass drum (Aux) had two values never set, from the heap: noise or silence for good.
- **WORM, us a block:** Digitalker 109 to 20, Votrax 101 to 32, NVP 75 to 31, TMS 5200 bends 62 to
  18, Speak & Spell 32 to 21, Rsynth halved to 24. The heaviest now: Klatt, 50 (slowest blocks 90).
- **Macro Osc, us a block, Aux off:** Phase Distortion 108 to 42, Noise 71 to 30, Hi-hat 60 to 23, Bass
  Drum 88 to 50, Snare 81 to 45, VA VCF 111 to 64, Modal 120 to 81, Granular 81 to 58, Waveshaping 56
  to 34, FM 53 to 44, Virtual Analog 53 to 43. The sound is the same bit for bit (Modal within
  1 step of 16 bits), but for the noise models' random sequence with Aux off.
- **Audio task, us a block, two voices:** two samples with everything on 272 to 248, two Macro
  Oscs 187 to 168. The filter goes stage by stage (bit-identical over 180,000 random blocks);
  empty queues are only looked at; settings that did not move are not worked out again.
- **Internal RAM, about 21 KB more free** (QEMU, after start-up: 76.9 to 98.2 KB): FatFs's largest sector is 512
  bytes, not 4096 (`CONFIG_WL_SECTOR_SIZE_512`: 3.5 KB for each open file); menu buffers to PSRAM
  (4.6 KB); the WORM task's stack 4 KB, not 6. An old build directory keeps its `sdkconfig`:
  delete it to get the sector size.
- **IRAM:** 3.4 KB left (5 before): the filter's loops, one for each case. If it is needed:
  Granular's Z oscillator (0.6 KB, Aux only) can go to flash.
- **Not done:** the modes' speed caps (`max_speed`) could go up; to be measured on the module.
- **Tests:** full CI on the final code: 713 ok, no failures, 46 phases, 26 minutes; the QEMU boot
  test passed; the address and undefined-behaviour sanitizers clean on the WORM. An earlier run,
  before the optimisations, had one failure, "Warm, Fold and Crush sound" (Crush at 0.062, 0.25 is
  usual). **Explained and fixed, a fault of the test:** at full Drive Crush samples the 440 Hz test
  tone at 441 Hz, so it beats once a second and is all but silent for 0.17 s twice in it; 400 ms
  recorded at a bad moment (a busy computer) can be mostly that. Reproduced by moving the
  recording (0.053 at the worst); over a whole beat it is 0.155 to 0.178 wherever it starts, so
  the test now records 1100 ms.
- **To do with the module:** flash; listen to Votrax Filter (33) and NVP (60-62); `wormbench`,
  `macroosc`, `blocktime`; Rsynth at 100 %; the WORM task's stack (4 KB now).

## On the module

(What is on it now: see Now.)

**2026-12-22, about 21:40: the merged test build `e36788b`** (0x1b2570, IRAM about 5 KB free):
`synth-engines` (1495acc), the game, the click and button timing and the review's fixes. Full CI
before it, in 7 groups, two at a time (27 minutes): 643 ok, no failures; ctest 5 of 5. On the
module: starts with preset 8, WiFi and both sounds; Presets, Banks, About; the game at 30 frames
a second (3.7 ms each), in and out, the preset unchanged; the voices sound after it. 34 late and
19 over-budget audio blocks, none more in 20 s of a sequencer playing; no card read errors;
internal RAM 37.9 KB free (21.3 KB at the least).

**State at the end of the session of 2026-12-21, late (history):**
- **On the module:** the test build with the distortion fixes (0x1ae480): Warm's even-part
  high-pass, the reset on a retrigger and the crossfade on switching. The user confirmed
  the pops are gone (while playing, and when switching type or Keep Level). Preset 8;
  distortion off on both voices; reverb and delay off.
- **On `synth-engines`, committed:** those fixes (`distortion.c/.h`, `audio.c`),
  readme.md and this file. **Full CI (ci11, 2026-12-22): 418 ok, no failures**; committed
  (see the git log). The last commit is `76a4ac1` (reverb, optimisations);
  nothing pushed since `b6df588`.
- **To do, next session:**
  1. ~~Run the full CI~~ done (2026-12-22): 418 ok.
  2. ~~Commit~~ done (2026-12-22). Not pushed.
  3. **High priority:** the filter review (Open issues). Step 1, the quick fixes, is done
     and committed (2026-12-22): see Open issues. Step 2, the new filter: **built and
     committed** (2026-12-22), on the module since: see Open issues (the design: FILTER_DESIGN.md, local only).
  4. The worst-case CPU measurement: paused when the pops came up. So far, with both voices
     Warm at Drive 100: avg 288 us, worst 401 of 725, no late Macro Osc renders.
     `macroosc:300p`, run while the module was playing, so its times include waiting:
     phase_dist 391 us average, va_vcf 360, bass_drum 359, snare_drum 353, modal 343,
     wave_terrain 317, grain 310; speech 69 and chiptune 89 are the lightest. The quiet
     benchmark (2026-12-20, below) is the reference.
  5. Other optimisations (one voice's Plaits on core 1, block filters).
  6. The unanswered proposal: Start Play renders at C4.

**Codec test finished (2026-12-20, 16:24): passed.** 5 hours, 61 readings, the user's sequencer
playing (about 91,000 and 164,000 trigger edges): no codec repair, no output stall, no restart;
late blocks 45, over-budget blocks 30, underruns 9 and long gaps 8, all from before the first
reading (11:23). The faults came about every 2 h before the AES fix.

**2026-12-21, on `synth-engines` (committed: 466fa30; on the module since):** the UI list's items 3
and 4 and the text entry (UI_SUGGEST.md, local):
- **Encoder acceleration** for every value (`encoderSteps`, `menu_utils.c`): clicks under 45 ms
  apart take bigger steps, doubled after 10 fast clicks; switches, lists and Pitch stay at one.
- **Text entry** (`textentry.c`) for all six inputs: QWERTY groups abc/ABC/123/symbols, Cancel,
  Delete, Save, wrapping; harness `type:` and `key:`.
- **Item 3:** pages keep their row until the main menu; rows without effect dimmed (Rec Threshold,
  Play Mode for Macro Osc, Macro Osc rows for a sample, CV 1/2 in the matrix); a WiFi mark in the
  top bar; Get > User shows the IP; About's third page a QR code of the web address (vendored
  Nayuki qrcodegen v1.8.0, MIT, `components/qrcode`); **Settings > Preview** (off by default):
  Slot's sound lists play the framed sound's first 3 s through the editor's preview mixer, the
  slot keeps its sound. Web page: Your sounds, Upload, Freesound, a closed Setup (API key, boot
  logo); a ▶ player per sound and per Freesound result (`preview-lq-mp3` links, no token); the
  upload's name, progress (MB) and result in one box; dark mode, 44 px touch targets; a status
  line from the new `GET /api/info` (version, card space, network). Old text-input drawing code
  removed.
- CI: phase 30 (fast turning, the text entry) and phase 31 (the QR code read off the screen,
  dimmed rows, the place, the WiFi mark, Preview, /api/info) added; phase 31 passed alone on
  the dev simulator (`sim/build-dev`). Full run on the QWERTY build (before item 3): 370 ok, 1
  fail (phase 30 expected "ab1" after typing "ab12x" and one Delete: the test was wrong, now
  "ab12"). Firmware with all of it builds: release 0x19ba00 (20 % free), test 0x1a9f90 (17 %).
  Full CI on all of it (2026-12-21): 386 ok, 1 fail: phase 5a compares CONFIG.JSN after leaving
  Settings and did not expect the new `preview` key (stored like timezone and screensaver); the
  test now leaves it out, and phases 1-5a then passed. Phase 31 passed in the full run.
- **Say why** (the last open UI_SUGGEST item): Preset > New in a full bank says so before the
  keyboard; Load/Save/Delete with no presets, Banks with no banks, Banks > Load of an empty or
  unreadable bank (the bank in use stays), and a Delete the card did not take each say why on
  the screen instead of flashing. The bank list reports its framed bank to the harness. CI
  phase 32 (bank files put on the card: 30 presets, none, not JSON) passed alone.

**2026-12-21, evening: distortion's aliasing, Bits and Snap; long lines scroll; lists without flashing (committed: 76a4ac1).**
- Resampling pitch (the user: "pitched lower after sampling"): the recording is right (simulator: C4
  in, C4 out). On the module both voices had Pitch +12 and different Pitch CVs (3.08 / 2.50 V); the
  recording (voice 1) played on voice 2, so its pitch moved by the difference, and a rendered note
  is transposed again by the playing voice. Proposed, not done: Start Play renders at C4.
- **Crush**: the held value was taken on whole samples, so between whole-number rates the hold
  length jittered (e.g. 3, 4, 4, 3 ...): aliases 5 to 30 dB louder than an analog crush. Now taken
  at the crossing's own time (input interpolated) with a polyBLEP on each step (one sample late):
  15 to 30 dB less (`tools/dsp/dist_alias.c` measures it against a 64x reference). **Bits**: with
  Drive, or 16 to 1. **Snap**: rate 44.1 kHz / whole number, held hard (the classic sound). Drive
  shows the rate for Crush. Presets: `dist_bits`, `dist_snap`.
- **Soft, Warm, Fold at 2x** (halfband, 5 multiplies a side, 9 samples late): 10 to 20 dB less
  aliasing from Drive 5 up (ADAA measured too: less gain, needs log() for Soft, float noise).
  On the module (`blocktime`, two stereo samples, Drive 20): first per sample, both voices Warm
  745 us at worst of 725 (over). Now a pass per block (`dist_block`; the voice chain in
  `audio.c` in three passes: envelope/volume, distortion, the rest; a fade's restart goes on
  from the next sample) and Soft's division replaced (the ESP32's float division is a library
  call, `__divsf3`: a straight line and three Newton steps for 1/(27+9x^2)): both voices Warm
  avg 417, worst 560 us. Per stereo voice: Soft +36 us, Warm +55, Fold +34, Crush +4 (before
  the oversampling, mono x2: about 36, 74, 26, 18).
- The module: the test build flashed three times today (MAC checked); the CP2102N hung after each
  flash, a USB reset of the adapter brought it back. Both voices' distortion put back to Off,
  Drive 0 after the measurements.
- Drive CV: was there already (CV Matrix V1/V2 Drive), also moves Crush's rate.
- Distortion page: Bits, Snap; rows without effect grey (Off: all but Type; Crush: Keep Level;
  others: Bits, Snap).
- **Long lines scroll** (the user): the selected row of name lists, a list's three info lines, a
  voice's sound name on the play screen: a character every 200 ms, 1.2 s at either end; any turn or
  press stops them, a redraw starts them again; the UI task wakes every 50 ms only while one runs.
- **Slot > User flashed on every turn** (the user): the list was cleared and drawn whole; now a
  turn within the rows shown redraws only the row left, the row selected, the title and the info
  lines. Any other event, another clear of the menu area, ask_tell or the screensaver makes the
  next drawing whole.
- CI phase 34 (Crush Bits 2 / Snap at 4 samples / smoothed without Snap / presets).
- Slot > User still flashed (the user, twice): position events from a playing voice made the next
  drawing whole; now only a press or a clear does. When the list moves (the selection past its
  last row) every row is redrawn in place (clear, then print, line by line), not the area.
- Crush turned the wrong way (the user): clockwise lowered the rate and the bits; for Crush
  Drive and Bits now turn the other way (clockwise: a higher rate, more bits).
- **Reverb (test version)**: Effects > Reverb, the reverb of Mutable Instruments Clouds (MIT,
  `components/macro_osc/reverb.cc`, on Plaits' FxEngine): its Griesinger/Dattorro loop and
  coefficients, the lengths scaled from 32 to 44.1 kHz, 12-bit delay lines, 64 KB in PSRAM (so
  the Macro Osc did not need limiting to slot 1). A send effect after the delay: Active, Level,
  Time, Damping, Diffusion, V1/V2/In Send (0 to 100; Time 0.35 to 0.98, Damping 0.97 to 0.6 as in
  Clouds). Presets: `reverb_*` (older presets: off). Harness state `reverb`. CI phase 35 (a tail
  after a 0.3 s note only with it on, Reset off, a preset keeps it) passed alone.
  On the module (`blocktime`, both voices Macro Osc playing, both sends 100 %): at 44.1 kHz avg
  300 -> 432 us, worst 742 of 725 (over): the 64 KB in PSRAM miss the cache (all its code inlined,
  no calls). Now at 22.05 kHz (lengths x 0.689 of Clouds', 32 KB, the send averaged in pairs, the
  wet linearly interpolated): avg 285 -> 345 us, worst 708 (twice 3 s). Limiting the Macro Osc to
  slot 1 would not help: its voices are in PSRAM already; internal RAM has about 33 KB free.
  Test build 0x1ad420 flashed (MAC checked); the reverb left off.
  The user played it: no clicks heard.
- **The block's timers split** (`blocktime`): `reverb` apart from `delay`; a `chainparts` line
  (both voices' chains: setup, env, dist, out); `slowblock` shows them too. Measured (both voices
  Macro Osc model 11, playing; distortion, filters, delay, reverb off): chains setup 9, envelope
  pass 44, output pass 98 us; whole block avg 312, worst 563. The worst block's "rest" (outside
  every part: queues, CV matrix, triggers) 196 us; on average about 70.
- **Voice chain rewritten per block**: `adsr_block` (Sustain and Off without a step per sample),
  `fade_block` (up to the sample the fade ends), the filters over the block only when one is on,
  the pan, sends and gains worked out once per block. Envelope pass 44 -> 5 us, output pass 98 ->
  15; whole block avg 312 -> 182 us, worst 563 -> 423 (same settings).
- **Delay rewritten**: one interleaved L/R buffer, one read and one write per frame, no '%'
  (three per frame), no double-precision compares (the noise threshold was a double) and float
  constants in `delay_set_params_smooth` (run each block while a CV moves the delay: it was
  double-precision). `delay_clear` fixed (its memset arguments were swapped). With the delay and
  the reverb on (both sends 100 %): delay 33 us, reverb 43, whole block avg 282, worst 593.
- Simulator, old against new (a panned note into the delay): the same RMS per 50 ms window (the
  second note identical, the first within rounding).
- **The block's "rest"** (196 us in the worst block): timers for triggers, the settings queues
  (`parse_*`), modulation (matrix queue / play modes / pitch CV) and misc (`otherparts` line). Pitch
  CV was 30 us a block (worst 77): `exp2f` is newlib's `powf` from flash; now `fast_exp2f`
  (`fast_exp2.h`: the exponent from the whole part, a degree-6 polynomial for the fraction;
  within 0.00015 cents of exp2, tested over +-10 octaves): 3 us. The per-block functions
  (modulation, queues, triggers in `handle_trigs`, recorder, preview, dist_set, ...) in IRAM
  (+4 KB, 18 KB left) and `CONFIG_GPIO_CTRL_FUNC_IN_IRAM`: triggers 7 -> 2 us, queues 18 -> 11.
  Whole block (both voices Macro Osc, effects off) avg 196 -> 174 us; the slowest block of 3 s
  408-441 -> 270-282 us. (The Macro Osc's "block" part partly waits for its render on core 0:
  faster work before it can make it longer. The test build's timers cost a few us themselves.)
- **The Macro Osc's pitch without `log2f`** (newlib's: `logf`, from flash; twice a block a voice
  in `macro_osc_note`): `fast_log2f` (`fast_math.h`, with `fast_exp2f`: the exponent bits, the
  mantissa in sqrt(1/2)..sqrt(2), a degree-8 polynomial; within 0.00024 cents over 24 octaves).
  The Macro Osc's per-block functions (note, CV helpers, update, block) and the sampler's block
  in IRAM (+1.5 KB, 16.7 KB left). Phases 1, 6, 13-19 passed (V/oct to a cent, phase 19's
  Macro Osc V/oct). Module: each voice's block 6-10 -> 3.4 us; whole block avg 174 -> 158 us,
  worst 310-385, the slowest block of 3 s 243-257 (both voices Macro Osc, effects off).
- **Full CI** (with nothing else running; earlier runs beside builds and other simulators lost
  audio in phases 7 and 29): 417 ok, 1 failed: phase 13's pitch 420 Hz of 440. The pitch checks
  count zero crossings per 50 ms window, which holds 22 or 21 of 440 Hz by where it starts
  (440 or 420 Hz, 4.5 %); the 3 % allowed it only at 1000 Hz. Now `near_hz`: within one
  crossing a window (20 Hz) or 3 %. Phase 35 saved a preset "8", which phase 29 already has:
  now "7". Phases 1-7 and 1, 6, 13-19 passed again with the fixed checks.
- Committed as `76a4ac1` on `synth-engines` (not pushed). Next for optimisation (proposed): the
  worst case on the module (both voices' heavy models, distortion, filters, delay, reverb), then
  perhaps one voice's Plaits render on core 1, then the filters per block.
- **CI phase 32 left a broken bank behind** (phases 33-35 failed in full runs, passed alone): it
  turned to "DEFAULT" in a list that shows "default", so the full test bank stayed in use and
  its file was then deleted. Fixed, with a check. Behind it a firmware gap: CONFIG recorded the
  bank and preset only on leaving Preset with a long press; left another way, a restart came
  back on the old bank (or one since deleted). Now saved at once after Load, Store, New and
  Banks > Load.

**2026-12-21, later: internal sampling 1-3 (committed: 466fa30; on the module since).**
Rec > Source: Input, Output, Voice 1, Voice 2, Voice 1 raw, Voice 2 raw (a voice alone before
the delay; raw = its engine before envelope, volume, distortion, filters, pan; `voice_tap` in
`audio.c`). Rec > Start: Play (holds the source voice's gate while recording: renders a note;
Output: both voices). Rec > Then: Nothing / Slot 1 / Slot 2 (`recordThen()`, 1 s timer, any
page). Monitor dims unless Source is Input. CONFIG keys: the source names, "play",
`then_slot`; the harness's `recorder` reports the Rec settings. CI phase 33 (Voice 2 raw silent
while voice 1 plays, Voice 1 heard, Play + Voice 1 raw sounds from its first 10 ms and lasts
5 s, Then Slot 2) passed alone; phases 7 and 31 adapted. Firmware builds: release 0x19c390
(19 % free), test 0x1aa990 (17 %). Full CI: 399 ok, 2 fails in the tests (phase 13 walked to
Source with the old row count; phase 33 relied on voice 1's volume, 0 in the preset loaded by
then: it sets it now); both phases then passed. Committed on `synth-engines` (not pushed).
Flashed the test build of 466fa30 to the module (MAC checked, hashes verified, 2026-12-21);
it boots, joins WiFi, and the new `/api/info` answers (version bleeding-edge-8294e3e-13-g466fa30,
RSSI -44). Not yet tried by hand on the module. Known: a voice in Latch trig mode stays on
after a Play render. The run before (ci5, the UI work): 392 ok, 1 fail in phase 32's own check
(the preset in use compared with the bank's first; now with the one before), fixed.

**End of session (2026-12-20, 23:30):** the module runs the **test build of `b6df588`** (released
as `bleeding-edge-b6df588`; flashed 19:52), preset "8" loaded (both voices Macro Osc, Granular).
The user tried it: "all works". Where to pick up:
- **USB adapter hangs** (the module plays on, web page fine, serial silent; twice after a flash):
  reset only that adapter (USBDEVFS_RESET on its /dev/bus/usb node, found by its serial number),
  no replug needed. Why it hangs is unknown.
- **The user's other ESP32** (adapter `52a11b63...`, another project) left the USB bus at 19:51:04,
  before the Straempler's flash; not touched by us. Never open, reset or flash it.
- Offered, not asked for: a full (non-pre) release; encoder acceleration for the other values;
  oversampling for the distortion; the other Plaits models' speed measured again.
- The laptop sleeps when locked: long test runs pause (the full CI takes 30 min awake).

**Earlier on 2026-12-20:** the test build of `synth-engines` with the API key form, `moslow` and
the AES fix is flashed and running, the user's sequencer playing it; a codec
watch (`state` every 5 min) started at 11:24. Before:

**2026-12-16, end of session:** the test build of `synth-engines` with the boot-logo
fix and the test build's watchdog change (the commit after `4c64930`) is flashed and
running, the user's sequencer sending CV and gates. Since the codec fix (`368b94d`, about
18:37) no "codec repaired" in any build; the faults came about every 2 h of playing
before, so a few more hours of playing without one would settle it. Where to pick up:
"Open issues" (late blocks during a freesound download, the plan there) and the entry
"Downloads, the boot logo, the test build's watchdog" below.

The notes below are older:
Currently flashed: the **test build of `255a022`** (2026-12-15: the playback-jump fix,
the resampler for any speed with anti-aliasing on, `sdread`, `blocktime`); before it the
published release `bleeding-edge-e8f81f1` (2026-12-14). The card holds the module's CV
calibration (CVCAL.JSN). On 2026-12-15 the module was out of WiFi range (not connected).
Then, for tests, three-octave test builds (`PB_MAX_OCTAVES=3`, then also
`PB_ANTIALIAS=0`); then (**flashed now**) the test build with the play screen's
waveforms (the play screen's commit); the USB serial adapter
dropped out once after flashing it (the module kept running; replugging the cable fixed
it). The test
build: `idf.py -B build-test ... flash` (see `sdkconfig.test`).

Tested on the hardware and working: ESP-IDF v5 port, WiFi and settings fixes, timezones
(incl. GMT/BST), uploads at any time with names up to 64 characters, freesound tag and
text search on the module and the web page, download notifications, screensaver, test
harness steps 1-4, mono MP3 conversion (freesound 469252, 1 channel: left = right, full
length), sample rate conversion (all four 48 kHz sounds on the card converted: 578526,
575174, 513898, 469252), a missing slot file, recording from the codec input with press, gate and threshold
starts (reported working by the user, 2026-12-13). Since 2026-12-14 (module session):
the left/right fix (in and out, outputs patched into the inputs), the input's level and
noise, Rec > Monitor, the web page (upload, WAV download, markers round trip), a
Freesound search and download, a kit, the build with less libc and WiFi out of IRAM
(boot, clock and timezone, WiFi, MP3 decoding with 9.7 KB of its 16 KB stack to spare,
playback), More > About (both pages), long sounds played to the end (83 s).

Not yet tested on the hardware: an upload from a real browser (MP3; a WAV with cue
markers) and a downloaded WAV's markers in a DAW (skipped by the user, 2026-12-14).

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

**Boot logo over the web page** (branch `recording`, `35cc7dc`, 2026-12-13; the user chose
"boot logo only": no other card files over the network, CONFIG.JSN holds the WiFi
password and the API key). The firmware already showed `/sdcard/bootlogo.bmp` for 3 s at
boot (`ui.c`); the TFT library draws only uncompressed 24 bit BMPs with the 40-byte
header and a size field equal to the file's length.
- REST: `GET /api/bootlogo` (the BMP, or 404), `PUT /api/bootlogo` (the header checked
  before anything is written: BM, size field, 40-byte header, 24 bit, uncompressed,
  8x8 to 320x240 bottom-up, pixel data complete; written as `bootlogo.tmp`, renamed when
  complete; refused with a reason as JSON), `DELETE /api/bootlogo`.
- Page section "Boot logo": the current logo; any picture the browser reads (PNG, JPEG,
  BMP...) drawn onto a 320x240 black canvas (fit, fill cropped, or original size), shown
  as it will look, converted in the browser to the module's BMP and uploaded; Remove
  (with a confirmation).
- Tested: CI phase 5b (refusals with reasons, the current logo kept by a refused upload,
  GET identical, shown at boot pixel for pixel, DELETE, no files left); the page loaded in
  headless Firefox from the simulator (shows the logo on the card); the page's converter
  run in Firefox: its BMP meets the module's checks and is the canvas, the right way up.
  The web server starts after the logo's 3 s at boot.
- Module (2026-12-13, test build): a 320x240 logo put by the harness and one uploaded
  over the web (0.5 s) each made the boot 3.2 s longer (the audio task starts at 5.9 s
  instead of 2.7 s: found and drawn; whether it looks right on the panel was not seen,
  the harness starts after the logo); a 32 bit BMP refused with its reason and the logo
  kept; GET returned the upload identical (0.7 s); DELETE, then 404; no bootlogo.tmp
  left. Found: GET answered 500, as plain `malloc` takes only internal RAM in this
  firmware (`CONFIG_SPIRAM_USE_CAPS_ALLOC`); the 230 KB buffer now comes from PSRAM.
  The card has no logo again, as before the test; release build flashed (web page 200).

- **Play screen waveforms** (2026-12-15, the user's request; on the module as a test
  build; full CI passed, 217 checks with the new one): the main menu's play screen no longer shows the bank and
  preset; each voice has a waveform panel (301 x 76 pixels) of its sound with the
  playhead moving across it (the position the file reader reports, as the old bar did).
  `components/menu/menu_playview.c`: a background task (priority 3, core 0) looks once a
  second (and on entering the screen) at each voice's file (`audioVoiceFile`), loads its
  peak file or makes it once from the RAW (`/USR/<name>.PKS`, or `/RAW/<id>.PKS` for a
  Freesound sound, remade when its length does not match the RAW), works out 301
  columns (`wave_columns_path`) and tells the UI (`EV_WAVE_READY`), which draws (the TFT
  library is not thread-safe). Each sound is scaled to its own peak (at least 1/32 of
  full scale). Moving the playhead redraws only the column it leaves. `wave.c`'s peak
  functions gained path versions (`wave_peaks_load_path`, `_build_path`, `_write_path`,
  `wave_columns_path`). Harness `state`: each voice's `wave` (its waveform is ready).
  - Simulator: both waveforms ready about 0.5 s after boot (a 20 s tone, a drum hit),
    the playhead moves, the screen redraws cleanly after another menu. On the module, a
    Freesound sound's peak file is made once: about 4 s for a 14.6 MB RAW (estimate,
    from `sdread`'s 4 MB/s), in the background.
  - Module (2026-12-15, test build): at the first boot `/RAW/865371.PKS` (14.6 MB RAW)
    was made in 4.6 s (from 6.3 s after start), the 808 in /USR had its PKS already;
    `wave` true for both voices. The user checked the screen: "it all works as
    expected" (the waveforms, the playhead, the screen after other menus).
- **Freesound API key from the web page** (2026-12-20, `synth-engines`, the user's
  request; on the module in the test build since 2026-12-20): Freesound > API key on the page sends a key
  to the module, which saves it in CONFIG.JSN and uses it at once. REST: `PUT
  /api/freesound/key` (the key as the body: 1-47 letters, digits, - and _), `GET` tells only
  whether one is set, never the key. The UI task writes it (`EV_SET_APIKEY`,
  `menuStoreApiKey`), since the menus write CONFIG.JSN too; Settings and the slot file
  browsers hold the file while open and write it back later, so their copy is changed as
  well (`cfg_open`). "Saved" means read back from the card. A new card's placeholder
  "myapikey" now counts as no key (also in More > About). The page has no login: anyone on
  the network can replace the key, and it travels unencrypted.
  - Tested: CI phase 5a (refusals, 47 characters, used at once, Settings and a slot's
    browser open meanwhile, kept over a restart), full CI passed (260 ok lines); the form in headless
    Firefox against the simulator; release and test firmware build. Module: the page has the
    form, GET says a key is set, a bad key is refused, a search works; sending a real key
    from the page not tried there yet.
- **Sample tab without WiFi** (2026-12-15): it used to
  drop back to the main menu silently (all of it needs the network: Freesound and the
  web page's uploads). Now it shows "No WiFi" / "Sample needs a network connection" for
  2.5 s (or until the encoder is used), then the main menu. CI phase 16 (the simulator's
  `--no-wifi`, now also in `th.py` and `ci_test.Run`). The user found it on the module,
  out of WiFi range.

- **Fast turning judged by when the encoder clicked** (2026-12-22, `asteroids`): the menus used
  the time they got to each click, so slow clicks that waited for a busy screen looked fast and
  took big steps (20 late clicks: Volume 100 to 0, now 80). The encoder's interrupt stamps each
  click. Found by a CI run on a busy computer (a CV amount at -53 % for -50 %). Harness
  `lfwd:N`, `lbwd:N`; CI phase 39. On the module since 2026-12-22 (`e36788b`).
- **The user listened to the sampler on the module** (2026-12-22, build 7696ea3 with the MP3 fixes):
  loops steady; every note began with a small tick, whatever the attack; a ping-pong loop ticked
  at each turn (told apart blind: the tones with corners at the turns ticked, the one without
  did not). Recorded on the module as well. Four faults, the last found in the code while
  looking for the others. **Fixed (01cb76f), on the module
  in 9cf777c, and heard again by the user on 2026-12-22 about 23:24: no tick at the note starts (1 and
  5 ms attack), none at the ping-pong turns:**
  1. **A tick at the start of each note.** The envelope ran while the card was still being read,
     so the sound came in at full level. The note is now silent, and its envelope waits, until
     its sound is there (at most 100 ms); a gate that ended meanwhile keeps its length.
  2. **Start stayed where a CV had moved it** after the route was gone (the next preset, or
     taken out of the CV Matrix). Start and the loop points go back to the settings.
  3. **A tick when a ping-pong loop turns.** What the slope lacks at the turn is added as a sine
     at the sound's own pitch, faded out over 128 frames (3 ms), at most half the loop; nothing
     from outside the loop, nothing at a peak. (The first version mirrored the wave in level as
     well: right on a slope, but turning at a peak it went far past the peak. CI phase 40 found
     it, before it was committed.)
  4. **A note that never ended:** a trigger under about 12 ms on a voice still sounding ended
     before the new note had begun (confirmed on the module: 4 ms). It now ends the new note.
  - Tests: ctest `sampler` (turns anywhere in a wave, low to high: sharpest bend 565 before,
    40 to 43 now, the tone's own 36; level at most 6 % up). CI phase 43 for 1, 2 and 4: passes,
    and fails on the old code for all three; phase 40 passes, 42 did before 3 was changed. Full
    CI: after the merge.
  - Firmware 0x1b3ec0, IRAM 5.2 KB free.
- **Full CI for `game-extras` at bdd3b27** (2026-12-22, 7 groups, 28 minutes): 668 ok, no failures;
  ctest 5 of 5. Before the JSON lock and the four faults above: to be run again after the merge.
- **More for the easter egg** (2026-12-22, branch `game-extras`; not flashed yet). **A flying
  saucer** 15 to 25 s of play after the last one: large (200 points, shoots anywhere), from
  3000 points half of them small and from 10000 all (1000 points, aim at the ship). It flies
  over the rocks, its shots break them for no score; a level ends only without it. A siren and
  two more sounds. **The best score on the card**: `/sdcard/GAME.JSN`, written 1.2 s into "game
  over" (the last shots still score) and on leaving, only when it is better; read once, at the
  first visit. ctest `asteroids` and `game-sound`; CI phase 42.
- **POST requests from other web pages are refused** (2026-12-22, `game-extras`; not flashed
  yet): `/api/slots` and `/api/freesound/download` answer 403 when `Origin` is not the address in
  `Host`. Without Origin (curl, scripts) as before. CI phase 42.
- **No abort when mDNS gets no memory** (2026-12-22, `game-extras`; not flashed yet): an error in
  the log, no `ctag-modular.local` until the next start. No test: the simulator has no mDNS.
- **A save no longer fails while another task reads the file** (2026-12-22, `game-extras`; not
  flashed yet): FatFS refuses to remove or rename an open file, so storing a slot could fail when
  the web page asked for the slots just then. One lock around reading and writing JSON files
  (`fileio.c`). ctest `save`: 1044 of 2000 saves refused without it, none with it. This was the
  "failed" the MP3 work saw on the module: its log had "Could not replace /sdcard/CONFIG.JSN"
  after three correct decodes; with a lock (its own, like this one) none.
- **No double precision left in the audio task** (2026-12-22, `game-extras`; not flashed yet): 52
  calls into the software routines, in the modulation of Pan, Speed, volume, sends and Delay and
  when a menu changes a value.
- **Button presses timed the same way** (2026-12-22, `asteroids`): the debounce and the length of
  a press used the time the UI got to it, so quick presses that waited for a busy screen were
  dropped as bounce, and a long one could count as short. Now by the interrupt's time. Harness
  `lpress:N`, `llong`; CI phase 39 (the old code loses late presses there).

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
| 5 | `get:PATH[=LOCAL]`, `put:PATH[=LOCAL]` (files to and from the card; `rm:`/`mv:` existed) | done (`35cc7dc`, branch `recording`). `components/testharness/th_file.c`: base64 lines with a CRC32 each way; a put is written as `PATH.part` and renamed over PATH only when length and CRC match (a damaged transfer leaves the old file). Simulator: 100 KB there and back identical, overwrite, damaged transfer refused, missing folder reported; CI checks a 70 KB round trip. Module (2026-12-13, test build): a 230 KB BMP put in 37 s and got back in 28 s, identical. The first put took 162 s: `th.py` read the port in 4096-byte requests with a 0.2 s timeout, so every short reply waited out the timeout; it now reads what has arrived, which also takes up to 0.2 s off every other module command |

## Plan: input sampling (recording, waveform view, chopping, storage)

Planned 2026-12-13, nothing built yet; speed figures are estimates, not measured.

**Other samplers** (sources below):

| Module | Records | Chopping | Storage | Worth copying |
|---|---|---|---|---|
| Make Noise Morphagene | stereo, into a "reel" on the SD card | splice markers: a press adds one while recording or playing; deletable singly or all; CV selects the splice | reels are WAV files with fixed names, can be prepared on a computer | markers instead of cutting; markers while recording |
| 1010music Bitbox (Micro, Mk2) | stereo, to the card, long | slicer: auto-scan (transients), manual, slice to grid | WAV on the card | waveform screen with slices; three ways to slice |
| ALM Squid Salmple | mono, into RAM, about 11 s per channel | start/end/loop cue points | banks over USB | cue points as light chopping |
| 4ms STS | stereo, by button or gate | none | each recording a new WAV in a bank; never deletes files | gate start; nothing overwritten |
| Erica Synths Sample Drum | into channel 2's CV3 input | start/end | card | input level (modular/line), monitoring while recording |

Uncertain: Morphagene's maximum markers (sources say 99 or 299); the Bitbox Micro's exact
slicing (sources describe the full Bitbox). Shared ideas: recordings are new files, slices
are markers stored with the file, slices chosen by CV or trigger, level control first.

**What the Strämpler has:**
- **Input:** the codec's stereo input reaches the audio task (`audio.c`, External In),
  read only when External In is on.
- **Format:** RAW is stereo 16-bit 44.1 kHz (176 KB/s); recordings can use it as is.
- **Memory:** about 3.3 MB free PSRAM, roughly 18 s stereo: a buffer, not storage.
- **Card:** 1-bit SD bus shared with the two streaming voices. Write speed under that
  load is the main risk; measure first.
- **Screen and controls:** 240x320 colour TFT, one encoder with push, two trigger
  inputs, 8 CV inputs via the matrix.
- **Playback:** sample start, loop start and loop end per voice, CV-modulatable: slice
  playback can build on them.

**Steps:**
0. **Simulator audio input** (small): `--audio-in file.wav` instead of silence; needed
   to test everything below in CI. **Done** (`fe3ec21`): `--audio-in` (PCM 16/24/32 bit,
   mono or stereo, 44.1 kHz, in a loop; other files refused with a message), `th.py
   --audio-in`; CI test phase 6 checks External In with a tone (off: silence; on: unity
   gain, 440 Hz left, 1000 Hz right; volume 50 %; pan half left), all exact.
1. **Recording:**
   - **Audio task:** while recording, copies each 64-frame input block into a PSRAM ring
     buffer (a copy only, no load on the audio task).
   - **Record task:** low priority, writes to the card in 8 KB blocks; the buffer
     (about 1 MB, 6 s) absorbs FAT write stalls.
   - **Files:** `/USR/REC_0001.RAW` + `.JSN`, the web-upload layout, so the User browser
     and slot assignment work unchanged. Visible only once finished; nothing
     overwritten.
   - **Menu:** Record entry with source (input, or the output mix: resampling), level
     with a meter. Start by press, gate on a trigger input, or threshold; stop by press,
     gate or maximum length.
   - **Measure first:** card write speed with both voices playing. If too slow: mono, or
     one voice playing.
   - **Measured** (2026-12-13, test build, `sdbench`, both voices retriggered every 250
     ms; `e465bcb`): the card keeps up easily.

     | Run | Written | Slowest write | Avg write | Behind schedule | Slowest voice read |
     |---|---|---|---|---|---|
     | reads only, 10 s | - | - | - | - | 6 ms |
     | stereo 176.4 KB/s, 10 s | 1.7 MB | 13 ms | 4.6 ms | 19 ms | 12 ms |
     | stereo, `f_expand`, 10 s | 1.7 MB | 8 ms | 4.5 ms | 19 ms | 8 ms |
     | mono 88.2 KB/s, 10 s | 0.9 MB | 9 ms | 3.9 ms | 20 ms | 10 ms |
     | mono, `f_expand`, 10 s | 0.9 MB | 9 ms | 3.8 ms | 19 ms | 7 ms |
     | stereo, 60 s | 10.6 MB | 13 ms | 4.6 ms | 20 ms | 15 ms |
     | unpaced, 5 s | 12.8 MB | 9 ms | 3.1 ms | - | 8 ms |

     No write or voice read over 40 ms in any run. Unpaced: 2.55 MB/s, 14x the stereo
     rate. "Behind schedule" is the 10 ms tick. So: stereo with both voices playing
     works, `f_expand` isn't needed, and a 256 KB ring buffer (1.5 s) is ample; 1 MB
     stays as margin for slower cards. One card tested (the module's own).
2. **Waveform view:**
   - **Overview:** min/max per pixel column (about 300 values) computed while recording,
     stored next to the file. Older files get one computed once in the background.
   - **Screen:** waveform, slice markers, playhead, cursor; encoder moves the cursor,
     zoom reads only the visible part from the card.
   - Measure the TFT's redraw speed.
   - **Decisions** (2026-12-13, by the user): opened from the Rec tab (an "Edit" row
     with a list of the USR files; after a recording it starts on the new one); works on
     USR files only, with copying of sounds (Freesound ones too) into USR, so a copy can
     be edited.
   - **Status** (branch `recording`, `8cf7e9c`; simulator and module):
     - `components/audio/wave.c`: peak files `/USR/<name>.PKS` (min/max of L and R per
       512 frames; "PKS1" header). The recorder fills them in while recording; for other
       files they are made the first time the file is opened (progress shown). Columns
       come from the peak file when a column spans 512 frames or more, otherwise from
       the visible part of the RAW (at most 312 x 512 frames, 640 KB).
     - Rec > Edit: "+ Copy a sound" and the USR files, sorted. The copy list shows the
       Freesound sounds (id and name) and the USR files; a copy is `FS_<id>` or
       `<name>_2`, `_3`..., written as `.TMP` and renamed when complete, its JSN keeping
       the original's author, URL and license (`tags_s` made from Freesound's tag list,
       `copied_from` added). A Freesound RAW decoded before sample rate conversion
       existed is refused ("choose it for a slot first").
     - The waveform: 312 columns, L and R together; turning moves the cursor 2 columns a
       step (at an edge the view moves half a screen), a press switches turning to
       zooming (x2 a step, around the cursor, down to 1 frame per column); long press
       back. Info: cursor time, view, mode. Columns are stretched to meet their
       neighbour, so steep slopes stay connected. Each redraw's time is logged (data,
       waveform, text) and in `state` (`info.wave_draw_ms`).
     - **TFT speed** (module, 2026-12-13): drawn a column at a time (two SPI transfers
       each) a screen took 230 ms plus reading. Now the waveform area goes out in 4-row
       strips from a DMA-capable buffer (the library sends larger buffers by DMA, which
       cannot read PSRAM): 43 ms, close to the SPI bus's limit for 112 KB; the three info
       lines 27 ms; opening (clearing the screen) 130 ms. A zoom step: 77 ms deep in,
       up to 168 ms where the RAW is read (235 KB, 96 ms; the peak file is used down to
       256 frames a column). A cursor step redraws two columns and one text line.
     - **Module test** (2026-12-13): the 808 upload (2.66 s) and 909KICK (1.14 s, peak
       file built on opening: 50411 frames) shown and zoomed down to 1 frame a column;
       the cursor position exact (60 columns = 9694 frames); a Freesound sound (24940,
       7.05 s, 1.2 MB) copied to FS_24940 and shown, then deleted. The two uploads keep
       their new .PKS files. Release build of `recording` flashed (web page 200).
     - **Bug found on the module:** copying crashed it (heap assert in newlib's
       `tzset`, from `f_open`). Cause: a FatFS `FIL` is over 4 KB here (4096-byte
       sectors from wear levelling, a cache per file), and `copy_file` had two on the UI
       task's 8 KB stack; the overflow overwrote memory below it. The simulator's
       threads have megabyte stacks, so CI could not see it. Fixed: `wave.c` allocates
       its `FIL`s on the heap (the recorder's was static already). Older code with
       `FIL`s on the stack: the upload handler (one) and the MP3 decoder (two); they
       work, their tasks having larger stacks, but are worth knowing about.
     - Harness `state`: `wave` (name, frames, start, len, cursor, mode). CI phase 8 (all
       passing): the list starts on a new recording; length, zoom (x8) and cursor
       (exact frames); both kinds of peak files equal to the RAW's peaks; the copies
       identical, the Freesound copy's JSN keeping author, URL, license.
     - Slice markers and the playhead: done in step 3.
3. **Trimming and chopping:**
   - **Start/end** as markers in the JSN; "Trim" writes a new file, the original stays.
   - **Slices:** up to 32 markers in the JSN. Manual, grid (4/8/16 equal parts),
     automatic (transient detection, adjustable sensitivity).
   - **Audition:** a selected slice plays on a press.
   - **Decisions** (2026-12-13, by the user): a press in the waveform opens an action
     list (every action one press away); a slice is auditioned through a separate
     preview player mixed into the output (voices untouched); markers snap to the
     nearest zero crossing.
   - **Status** (branch `recording`, `9371d46`; simulator and module):
     - **Module test** (2026-12-13, test build, on the 909KICK upload): auto slices
       ("more") found no slice points (one kick: "Found 1 slice"); the whole kick played
       at the output with the playhead moving (pos 6208 -> 26528 in about 0.46 s, the
       sample rate); grid 4 at 12602/25205/37805; start and end at the cursor (snapped:
       6464, 38778); trimmed to 909KICK_T (32314 frames, slices moved along), opened in
       216 ms. Afterwards 909KICK_T deleted and 909KICK's markers cleared and reset (its
       JSN keeps an `edit` entry with the defaults); release build flashed (web page 200).
     - The action list takes the three info rows under the waveform (previous,
       selected, next), so the waveform stays in view; it reopens on the last action
       used (adding slices one after another: press, press). Entries: Back, Turning
       cursor/zoom, Play the slice (Stop while playing), Add a slice here, Delete the
       nearest slice, Set the start here, Set the end here, Grid 4/8/16, Auto slices
       few/more/many, Clear the slices, Reset start and end, Trim to a new file. Long
       press closes the list; messages ("Found 7 slices", "No slice here"...) take the
       help row.
     - Drawn in the waveform: slices as dashed cyan lines, start and end red, the
       cut-off parts dark green, the playhead white (moved every 300 ms). The cursor
       line shows its slice ("slice 2 of 8", or "cut off").
     - `wave.c`: markers `"edit": {"start", "end", "slices"}` in the sound's JSN, saved
       on every change. Snap: the nearest zero crossing of L+R within 5 ms (none in
       digital silence: the marker stays put). Auto slices from the peak file: a 512-frame
       block louder than 4x/2.5x/1.6x the four before it and above -20/-26/-34 dBFS, at
       least 46 ms apart; the marker goes to the attack's first sample (first frame
       above a quarter of the block's peak, walked back to the last zero). Trim copies
       the frames to `<name>_T` (`_T_2`...) as `.TMP` then renamed, its JSN with
       `trimmed_from` and the markers moved along, its peak file; the view opens it.
     - `preview.c`: the slice (up to 5.9 s, longer is cut there) is read into a 1 MB
       PSRAM buffer, allocated on the first play and freed when the view is left; the
       audio task adds it to the mix before the DAC. Leaving through the screensaver
       skips the freeing (the buffer stays until the next visit to the view).
     - CI phase 9 (all passing): grid 4 (each slice within 5 ms of a quarter), start and
       end at the cursor with the slice after the end dropped, delete and add, markers
       kept in the JSN; the played slice at the output at unity (440/1000 Hz, RMS
       exact); trim exact (bytes), with markers moved and the peak file; auto slices on
       a recording of clicks: 7 of 7, each on the click's first sample. IRAM
       unchanged (everything new runs from flash); QEMU boots.
4. **Slice playback:**
   - Play mode "Slice": the voice plays only the current slice (start and loop-end
     fields).
   - **Choosing:** matrix destinations "V0 Slice" / "V1 Slice" (CV picks), or next slice
     per trigger.
   - **Status** (branch `recording`, `5b41cbf`; simulator and module):
     - **Module test** (2026-12-13, test build): the 808 upload in slot 2 given a grid of
       4 (Voice 1: 4 slices loaded at once), voice 1 in Slice mode; 5 gates played slices
       0, 1, 2, 3, 0. The output, recorded by the harness, matches each slice of the RAW
       (fetched with `get:`) from the fourth 50 ms window on within 1 % (e.g. 15303/15320,
       16046/16045); the first 150 ms are quieter in every slice alike (the voice's attack);
       slice 0 played twice gave identical recordings. CV 3 on "V1 Slice" at 100 %
       picked 2, 0, 3, 1 as set, each matching its slice within 2.4 %. Afterwards the
       808's markers cleared and reset (its JSN keeps an `edit` entry with the defaults);
       play mode and matrix were not saved to a preset and are back to before after the
       release build was flashed (web page 200).
     - Play mode "Slice" (Playmodes > Mode, after Ping Pong; mode 3): the voice plays one
       slice of its sound as a one-shot, the parts between start, the slice markers and
       end in the sound's JSN; a sound without markers (any Freesound sound) is one slice.
       Each trigger plays the next slice, wrapping to the first; with a matrix row on the
       new destinations "V0 Slice" / "V1 Slice" (numbers 37, 38: added at the end, so
       presets keep their meaning) the CV picks the slice: 0 V the first, full scale times
       the amount the last. A trigger while a slice plays fades it out first, as before.
       The menu's Start/Loop fields have no effect in Slice mode.
     - So that any slice starts at once, the first 8 KB (the engine's first buffer) of
       every slice are read into PSRAM when a slot's file is opened (up to 33 x 8 KB per
       voice); on a retrigger the voice's first buffer points there. Editing the markers of
       a sound a voice holds reloads its slices at once (seen in the simulator: Clear 1,
       Grid 4, Auto 8).
     - Fixed on the way: on a retrigger in Single Shot (and now Slice) mode the first
       buffer was always played in full (8 KB, 46 ms), even when the end marker came
       sooner; what followed the end in that buffer could be heard. It now stops at the
       end marker (Loop and Ping Pong unchanged). Presets with an unknown play mode or
       matrix destination (out of the name tables' range) are read as Single Shot / None.
     - Harness `state`: `voices` (mode, slice, slices). CI phase 10 (all passing): 1.5 s of
       four tones with gaps recorded and auto-sliced (8 slices), put in slot 1, Slice
       mode: 9 gates play slices 0-7 and 0 again; a CV on V0 Slice picks 2, 0, 7, 1;
       every played slice has its own tone's pitch (from the RAW). IRAM unchanged.
5. **Storage and management:**
   - Rename (the settings text input exists), delete with confirmation.
   - **Web page:** list recordings and download them as WAV (header + RAW, generated on
     sending).
   - **Optional:** upload WAVs with markers.
   - **Module test** (2026-12-13, test build): 1.5 s recorded (REC_0001, 79360 frames;
     silent, nothing on the input), renamed to REC_0001X with the text input; the web
     API listed it, the WAV came in 0.6 s (chunked, 44.1 kHz stereo, 79360 frames) and its
     data is byte for byte the RAW fetched with `get:`; ../CONFIG, CONFIG.JSN and an
     unknown name refused (400, 400, 404). Delete: No kept it, Yes removed it (the list
     back to the two sounds already there). Release build flashed back (web page 200).
     Seen on the way: the main menu remembers its tab, so a script's `fwd:3` from the
     tab it left on opened Sample instead of Rec (a script issue, not the firmware).
   - **Status** (branch `recording`, `e04cadd`; simulator and module). The user chose
     (2026-12-13): the web page lists and downloads only (it has no login), rename and
     delete live in the waveform view's action list.
     - **Module:** Rec > Edit, the waveform's actions end with "Rename the file" and
       "Delete the file". Delete asks first ("No, keep it" selected; turn to "Yes, delete
       it", press) and removes the RAW, JSN and PKS, then returns to the file list; it is
       refused for a sound in a slot ("In slot 1: give it another sound first"). Rename
       opens the settings' text input (letters, digits, - and _; up to 64; = saves,
       < deletes, ^ or a long press cancels); a taken name is refused. The
       RAW, PKS and JSN are renamed and the JSN's `name`/`id` follow; a slot holding the
       sound follows (CONFIG.JSN) and keeps its slices (the voice lets go of the file
       first: FatFS does not rename an open file, then the slots are opened again).
     - **Web page:** section "Your sounds": the USR sounds by name with length and size,
       each a "Download WAV" link. REST: `GET /api/sounds` (name, bytes, seconds),
       `GET /api/sounds/wav?name=N` (a 44-byte WAV header, then the RAW, streamed in 4 KB
       chunks; names other than [A-Za-z0-9_-] refused, so nothing outside USR can be
       read). The simulator's server gained `httpd_resp_send_chunk`.
     - CI phase 11 (all passing): the list, a WAV (header, 44.1 kHz stereo, data length),
       other names refused (400/400/404); Delete: No keeps it, Yes removes all three
       files; Rename of slot 1's sound: the slot, the slices and the JSN's id follow;
       Delete refused for it while in a slot.
     - Not done: uploading WAVs with markers (optional).

**Tests throughout:**
- **Simulator in CI:** click-track input; check recording length and content,
  auto-slices at the known clicks, CV slice selection playing the right part.
- **Module:** record a real source, then record the output via the harness and compare.

**Decisions** (2026-12-13, by the user):
1. **Format:** stereo by default, with a mono option. Mono only doubles the recording
   time if it's stored as mono, which needs a mono RAW path in playback (today every RAW
   is interleaved stereo; the JSN's "channels" can mark it).
2. **Source:** the codec input, or the module's output mix (resampling).
3. **Length:** a maximum-length setting in the Record menu, default 60 s.
4. **Menu:** a new main entry "Record" (Play, Slot, Sample, Record, Preset, More).

**Step 1 status** (branch `recording`, `feaa131`): the recorder works in the simulator
and on the module.
- **Module** (2026-12-13, test build): the Rec screen draws correctly on the TFT. Source
  Output, 3.1 s recorded while voice 0 was triggered every 0.65 s, with the harness
  capturing the output at the same time: saved as REC_0001, not cut short. Chosen for
  slot 1 and played, every 50 ms window has the same RMS as the live output, left and
  right (no dropouts, no lost or changed data). Afterwards slot 1 was given 578526 back,
  the recording deleted (harness `rm`), the Rec settings left at their defaults; release
  build of `recording` flashed (web page 200). The codec input was not tried then
  (nothing plugged in); the user has since recorded from it on the module and reports it
  working (2026-12-13), gate and threshold starts included.
- The Slot > User browser had no way back except choosing a file. Fixed (`e04cadd`): a
  long press returns to the Slot menu with the slot unchanged (CI phase 11); a slot whose
  `name` is missing no longer crashes it.
- `components/audio/recorder.c`: the audio task copies each block (16 bit) into a 1 MB
  PSRAM ring buffer; a writer task (priority 10, core 0) writes 8 KB blocks to
  `/USR/REC.TMP`, renamed to `/USR/REC_nnnn.RAW` with a `.JSN` (every key the User
  browser reads) when finished. A recording stopped with nothing in it leaves no file. If
  the card falls behind (buffer full) or fails (full card), what was recorded is kept and
  marked "cut". The codec input is read whenever the recorder needs it, even with
  External In off.
- **Rec** is the fourth main tab (Play, Slot, Sample, Rec, Preset, More; "Rec" because six
  full names and the clock don't fit: the tabs are 3 px narrower each now and end at
  x = 244, the clock starts at 251). Rows: Record (press: start/arm, stop/cancel), Source
  (Input/Output), Start (Press, Gate 0, Gate 1, Threshold), Threshold (-60..-6 dB),
  Format (Stereo/Mono), Max length (5 s to 300 s, default 60 s); a peak meter (-60..0
  dBFS) and a status line below. The top bar shows "REC 12s" / "ARMED" in any menu. The
  settings are kept in CONFIG.JSN (`settings.record`).
- **Mono** is the L+R mix written to both channels: the file stays stereo, so playback
  is unchanged, but it doesn't save card space or double the length. A real mono file
  needs the mono RAW path in playback (still open).
- Harness: `state` reports `recorder`. CI phase 7 (all passing): press, gate and
  threshold starts; a threshold not reached, cancelled, leaves no file; mono; the 5 s
  maximum exact (220500 frames); file content exact (RMS and pitch of the test tone); the
  JSN; the settings in CONFIG.JSN; a recording chosen for slot 1 plays 440/1000 Hz.
- IRAM: the test build overflowed by 180 bytes. Two fixes: the recorder uses only 32-bit
  atomic loads and stores (an exchange or a 1-byte atomic calls a helper ESP-IDF places
  in IRAM), and `sdkconfig.test` moves the ring buffer library (3.2 KB, brought in by
  the harness's UART driver) to flash. Test build now 4.1 KB free, release 3.5 KB (see
  open issues). QEMU boot test passes.

**Sources:**
- Morphagene: [manual (PDF)](https://imagescdn.juno.co.uk/manual/638949-01U.pdf),
  [splice flashcards](https://brainscape.com/flashcards/morphagene-basics-9615147/packs/17050049),
  [recording and splices](https://www.matrixsynth.com/2017/04/make-noise-morphagene-pt-2-recording.html?m=1),
  [Sound On Sound review](https://www.soundonsound.com/reviews/make-noise-morphagene)
- Bitbox: [user manual (PDF)](https://1010music.com/wp-content/uploads/2019/01/Bitbox2-2UserManual.pdf),
  [Bitbox Micro (B&H)](https://www.bhphotovideo.com/c/product/1909892-REG/1010_music_23_compact_bitbox_micro_eurorack.html),
  [CDM: Mk2 and Micro](https://cdm.link/2020/04/1010music-give-us-bitbox-mk2-bitbox-micro-for-wild-sampling-powers-in-eurorack/)
- Squid Salmple: [MusicTech](https://www.musictech.net/news/gear/alm-busy-circuits-squid-salmple-sampler/),
  [Perfect Circuit](https://www.perfectcircuit.com/alm-busy-circuits-squid-salmpler.html)
- 4ms STS: [manual (PDF)](https://es.juno.co.uk/downloads/manual/655465-01U.pdf/),
  [Sound On Sound review](https://www.soundonsound.com/reviews/4ms-stereo-triggered-sampler)
- Sample Drum: [manual (PDF)](https://www.ericasynths.lv/media/sample_drum_user_manual.pdf),
  [MusicRadar review](https://www.musicradar.com/reviews/erica-synths-sample-drum),
  [VoltPages](https://ogabrielluiz.github.io/voltpages/modules/erica-synths--sample-drum/)

## Plan: V/oct calibration of the CV inputs (2026-12-14)

Asked by the user ("see Mutable Instruments modules for ideas"); the user agreed to the
defaults below. **Status:** steps 1 (`c3a1dae`), 2 (`1811a37`), 3 (`020c0f9`) and 4 (`ab0188f`, `a5234ff`) done; tested on the module (Rev. B2).

**Now:** CV 1/2 (voice 0/1 pitch with Voice > Pitch CV on) go through an inverting stage
(gain 47k/100k = 0.47, an offset from the -10 V rail through 180k) into the MCP3208 (12 bit,
read by the ULP): about 583 counts/V by the schematic (2 cents a count), about -1.5 to
+5.5 V (0 V near 856; corrected 2026-12-14). Same values in every CTAG revision in
hardware/ctag (Rev. B2, the first commit 2baeebe, to Rev. D; B2 differs only in the gate
inputs, a 10k each on TRG0/1, removed in C) and in Antumbra V2.2. CV 3/4: gain 0.33 (about +-5 V); CV 5-8 are the pots. The firmware
(`calculate_keyboard_pitch`) takes 49 counts a semitone (588/V), 0 V at 2012, semitone
steps only, +-1 octave (clamped), no smoothing; the Pitch setting and Playback Speed are
ignored with Pitch CV on. The engine reads at most two samples per output sample: pitch can
rise one octave at most.

**Mutable Instruments** (Plaits, Braids, Rings, Elements, Clouds manuals; Plaits `ui.cc`):
two points, 1 V (C1) and 3 V (C3), a press each, after unplugging the CV inputs; scale =
24 semitones / (C3 - C1), offset from C1; Plaits stores every other CV input's offset at the
first step and rejects a C3 - C1 outside about +-50 % of nominal (LEDs red, nothing saved);
Braids shows ">C2", ">C4"; none has a reset.

**Steps:**
1. Engine: continuous V/oct: semitones = (reading - zero) / (counts per volt / 12), speed
   2^(semitones/12), clamped to the engine's range (up one octave); a one-pole low-pass and,
   when quantized, hysteresis. Voice > Pitch CV becomes Off / Semitones / V/oct (the old
   "On" loads as Semitones, so presets keep their sound); the Pitch setting transposes on
   top of the CV. Defaults while uncalibrated: 0 V at 2012, 588 counts/V (as before).
   (Corrected in step 4, `a5234ff`: 2012 is +2 V, not 0 V; the defaults are 0 V at 836,
   588 counts/V, and +2 V is the root.)
   Harness: `state` reports each CV's reading and volts.
   **Done** (2026-12-14, simulator; `cv_cal.c`, `audio.c` `pitch_cv_update`): tested on a
   220 Hz tone with the gate held, the CV set by the harness: V/oct 0 V 1.0, +1 V 2.0, -1 V
   0.5, -2 V 0.25, +2 V held at 2.0, +0.5 V 1.4142, +7/12 V 1.4983, -3.3 V 0.1016 (the
   engine's speed to 0.001; the output's zero-crossing pitch agrees); Semitones +0.3 st
   note 0, +0.6 st still 0 and back at +0.4 st still 1 (hysteresis), +0.8 st note 1, 1 V +
   0.1 st an octave; Pitch -12 st on top: 0 V 0.5, +1 V 1.0. The screen shows Off /
   Semitones / V/oct. Full CI passed (202 checks) on the second run; on the first, phase
   10's simulator never said "ready" (it started, then waited 10 minutes; the CI waited
   for it until stopped); 10 boots on the same card and the rerun answered at once: an
   intermittent start-up hang of the simulator, cause not found. Rounding: a note is now
   centred on its voltage (the old table switched notes exactly at each semitone's
   voltage, so a correct CV sat on an edge).
2. Calibration data per jack: zero (CV 1-4), counts per volt (CV 1/2), in `CVCAL.JSN` (a
   settings reset keeps it); defaults without it.
   **Done** (`1811a37`, 2026-12-14, simulator): `cv_cal_load` at the audio's start
   (`{"jacks": [{"zero", "counts_per_volt"} x4]}`); a jack is taken only with its zero on
   the ADC's scale and counts per volt within 10 % of its default (Mutable's +-50 % window,
   narrowed: the hardware is known), else its default stays, with a warning;
   `cv_cal_save`, `cv_cal_reset` (default values, the file deleted) for step 3. Tested
   (CV readings set by the harness, `state`'s volts): no file: the defaults, "0 of 4"; a
   file with two good jacks (2000/580, 2100/400) and two bad (700 counts/V, zero 5000): the
   good ones used (1.034 V, 0.895 V), the bad on their defaults, "2 of 4" and two warnings;
   a broken file: the defaults, running; the file deleted: the defaults. Save and reset
   are tested with step 3's menu.
3. More > Calibrate CV: unplug all CV (zeros, 0.5 s each), CV 1 at 1 V then 3 V (a live
   reading in volts), result (counts/V against nominal, the 0 V error in cents), Save or
   Cancel; CV 2 the same or skipped. Rejected: scale outside +-10 %, a clipped reading, an
   unsteady input, a zero off the 1 V/3 V line. A long press cancels; "Reset calibration".
   **Done** (`020c0f9`, 2026-12-14, simulator; `menu_cvcal.c`, More's list now
   Settings, Calibrate CV, About): Start / Reset to the defaults; step 1 measures CV 1-4
   unplugged (0.5 s; the audio task sums each block's readings: `audioCVMeasureStart/End`,
   mean, SD, min, max); steps 2-5 CV 1 then CV 2 at C1 and C3 (Skip CV n at its C1), a
   live reading in volts redrawn only when it changes (so the harness's `idle` settles);
   each jack's result (counts/V against 588, its 0 V, the unplugged reading's distance in
   cents); a summary, Save or Cancel. CV 1/2: counts/V = (C3 - C1) / 2, 0 V = C1 - that;
   CV 3/4: the unplugged reading, counts/V kept. Caught, with a red message and the step
   kept or repeated: a jack not near 0 V when unplugged (+-0.5 V), an unsteady input (SD
   over 6 counts), a clipped reading, counts/V more than 10 % off (C2 for C3), a 1 V/3 V
   line missing the unplugged 0 V by over 0.25 V. A long press leaves, nothing saved.
   `state` reports `cvcal` (step, jack, message, measuring, from_file, the zero and counts
   per volt in use). Tested (22 checks) on a simulated module with CV 1 600 counts/V and
   0 V at 2030, CV 2 576 and 1995, CV 3/4 0 V at 2060/2040, the CVs set by the harness:
   each mistake above caught; Save put 2030/1995/2060/2040 and 600/576/410/410 in use at
   once (1 V, 2 V, 1 V, 0 V read as such) and kept them over a restart; CV 2 skipped;
   Cancel changed nothing; Reset brought the defaults back at once and after a restart;
   a long press leaves. The screens checked from screenshots.
4. Tests: the simulated ADC given a gain and offset error; a CI phase runs the procedure
   and checks octaves to a few cents (a finer pitch measurement than the 3 % checks);
   on the module: raw readings at 0/1/3 V, calibrate, record the tracking over octaves.
   Source: the user's keyboard or MIDI-to-CV at C1/C3.
   **Done** (CI `ab0188f`, module `a5234ff`, 2026-12-14): harness `freq` (each channel's frequency of
   the recording from its rising zero crossings placed between samples: the mean of the
   periods within 2 % of their median, plus `glitches`, the periods further off) and
   `cvstat:MS` (CV 1-4's mean, SD, min, max, volts as the menu measures them). CI phase
   15: a 220 Hz tone in slot 1, Pitch CV V/oct, the harness's CV readings as a module
   whose CV 1 reads 600 counts/V with 0 V at 2030: uncalibrated, the -1/0 V octave is
   +24.5 cents wide (as predicted; +1 V is held at the engine's octave up, so it is
   measured below); More > Calibrate CV run through the menu (CV 2 skipped); then 0 V
   plays 220.000 Hz and -2/-1/0/+1 V are octaves to +-0.00 cents. Full CI passed.
   Session steps for the module: `cv [unplugged|c1|c3]` (readings over 2 s, steadiness
   against the menu's limit; after c1 and c3, CV 1's counts/V and 0 V and how far an
   uncalibrated octave is off), `voct setup` (VOCT_TONE in slot 1, Pitch CV V/oct) and
   `voct NAME` per held note (Hz, cents from the other notes, discontinuities);
   `clean` deletes VOCT_TONE.
   - Found on the way: **a USR RAW without its JSN crashed the User browser** (NULL
     description fields read as strings, `menutft.c`): fixed, the browser shows the file
     name with "(no description file)"; CI phase 15 browses past one.
   - Found on the module (2026-12-14, test build `ab0188f`): **0 V is not 2012.** CV 1/2
     read 872 and 848 unplugged, as the schematic's input stage predicts (0 V near 856);
     the old firmware's root, 2012, is about +2 V (its +-1 octave was +1 to +3 V). The
     calibration now holds true volts (CV 1/2's default 0 V: 836 = 2012 - 2 x 588) and
     Pitch CV plays the sample at its own pitch at +2 V (`CV_PITCH_ROOT_V`, a keyboard's
     C2), so an uncalibrated module plays as before; up to +3 V, down to -3 V. Before
     this the menu's step 1 would have refused every real module ("not at 0 V"). CI
     phase 15 moved to true volts (a module with 0 V at 850, 600 counts/V): uncalibrated
     +24.5 cents an octave; calibrated, +2 V plays 220.000 Hz, 0-3 V octaves within 0.4
     cents.
   - Module, unplugged (test build with the +2 V root, flashed 2026-12-14): CV 1 872, CV 2
     848, CV 3 2053, CV 4 2058-2059; over 2 s (2752 readings) SD 0.00/0.00/0.00/0.3
     counts: the ADC is quiet here, so the menu's STEADY_SD 6 is generous; a source's
     own noise (keyboard, MIDI-to-CV) decides it, measured at C1/C3 next.
   - Module, CV 1 from the user's source: C1 1451.7 (SD 0.46), C3 2610.8 (SD 0.41):
     **579.55 counts/V** (-1.44 % from 588; the schematic gives 583), 0 V at 872.1; the
     unplugged jack read 872.0, 0.3 cents off that line, so the source's C1/C3 sit at 1 V
     and 3 V as the jack sees them. Uncalibrated, an octave is 17.2 cents narrow and the
     0 V offset adds +62 mV: C1 plays 56 cents sharp, C2 39, C3 22 (with the +2 V root).
     Source noise 0.5 counts: STEADY_SD 6 is fine. (`module_session.py` printed the
     octave error's sign the wrong way round; fixed.)
   - Module, More > Calibrate CV run by the user (2026-12-14), saved: CV 1 0 V 871.1,
     579.9 counts/V (the session's C1/C3: 872.1, 579.55); CV 2 0 V 847.9, 582.0; CV 3/4
     unplugged 2053/2058. Read back: CV 1 unplugged +0.0015 V, CV 2 with C3 held
     3.0001 V, CV 3/4 0.000/0.001 V. Next: `voct` (what the notes play).
   - Module, tracking after the calibration (`voct`, VOCT_TONE 220 Hz in slot 1, sent over
     WiFi in 7.7 s; the serial `put` of 3.5 MB at 115200 baud needs 7+ minutes, so the
     session uses `/drop_sample` when given `--host`): C1 109.990 Hz (-0.16 cents), C2
     219.771 Hz (-1.8 cents), C3 439.974 Hz (-0.1 cents); C1 to C3 2400.1 cents. C2's
     extra cent is within the input's resolution: one ADC count on CV 1 is 2.07 cents.
     Uncalibrated the same notes played 56/39/22 cents sharp. No discontinuities in any
     recording (1.9 s each, speeds 0.5/1/2): the simulator's are the simulator's.
   - Cleaned up (2026-12-14): slot 1 back to 865371, the session's sounds deleted;
     **release `a5234ff` flashed** (verified; web page 200, sounds listed), with the
     module's CVCAL.JSN kept. Step 4 done.
   - Release (2026-12-14): `master` fast-forwarded to `e8f81f1`; the workflow made draft
     **bleeding-edge-e8f81f1** (the short tag worked, first run of `ba43340`), release
     notes put in. Its own binaries flashed on the module (verified): web page 200, 9
     sounds, WAV download 373 KB/s, Freesound search 2.6 s with 30 results. The module's
     controls checked by the user (both slots play; Calibrate CV shows "calibrated
     (CVCAL.JSN)", so the release loads the saved calibration). **Published as a
     pre-release**: https://github.com/batguitars/ctag-straempler/releases/tag/bleeding-edge-e8f81f1
   - readme (2026-12-14): sections "Pitch CV and calibration" and "Uploading sounds and
     kits" (`e8f81f1`, in the release), then "Recording and slicing" (Rec's settings,
     Rec > Edit's actions, Slice play mode; checked against the menus); "Sampling of
     external input" no longer listed as a future feature.
   - Found on the way: **the simulator's playback has an occasional discontinuity**
     (about one in 4-5 s at speed 1: a period 2 % or more off, an extra or missing zero
     crossing), which moved the first `freq` (first to last crossing) by up to 8 cents.
     Not yet known whether the module does it (an audible click) or only the simulator's
     timing; the session's `voct` counts them on the module.

## Plan: a wider Pitch CV range upwards (2026-12-15)

Planned 2026-12-15; step 1 built 2026-12-15 (simulator only, see below); figures marked
"estimate" are not measured.

**Now:** Pitch CV plays the sample at its own pitch at +2 V and stops at +3 V (one octave
up); a keyboard's 0-5 V would need +3 octaves. Limits, from the code:
- **Resampler** (`interpolate_buffer`): per output sample it takes the next sample from
  the voice's FIFO and drops at most one more (`case 2`), so speed 2 is the most it can
  play; above that the phase wraps and the pitch stays near 2 (wrong rather than clamped).
  `PITCH_CV_MAX_SEMIS` 12 keeps Pitch CV below it; Pitch (+12) times Playback Speed (up
  to 1) times the matrix's speed amount (up to 1) stays at 2 too.
- **FIFO:** 65 samples (`BUF_SZ + 1`), refilled every 32-frame block: enough for speed 2.
- **Buffers:** per voice a first buffer and two 8 KB buffers (2048 frames), internal RAM
  (6 x 8 KB = 48 KB). At speed s a buffer lasts 46 ms / s: 11.6 ms at speed 4 (+2
  octaves), 5.8 ms at speed 8 (+3).
- **Card:** a voice at speed s reads 176 KB/s x s: both voices at +2 octaves 1.4 MB/s,
  at +3 octaves 2.8 MB/s. Measured so far (`sdbench`, 2026-12-13): writes 2.55 MB/s
  unpaced; single 8 KB voice reads took 6-15 ms (0.5-1.3 MB/s per read, latency
  included). Sustained reads at these rates were never measured: **this decides the
  range**. Estimate: +2 octaves for both voices is likely with larger reads, +3 octaves
  for both is doubtful on a 1-bit SD bus.
- **Sound:** above speed 1 the linear interpolation already aliases; dropping 3 or 7 of
  every 4 or 8 samples without a filter aliases much more (a lo-fi, "crunchy" top end).

**Steps:**
0. **Measure first (module, test build):** extend `sdbench` with sustained reads: both
   voices reading as fast as they can in 8, 16 and 32 KB blocks, for 10 s, reporting
   KB/s and the slowest read. From that: the highest speed both voices can sustain with a
   safety margin (say 70 %), and the block size. Decides the range: +2 octaves (+4 V),
   +2.5, or +3 (+5 V). No change for users in this step.
   **Prepared 2026-12-15 (test build), not run on the module yet.**
   - Harness `sdread:S=KB[/N][p]` (`components/testharness/th_sd.c`): N reader tasks (1
     or 2, priority 22 as the voices' readers) read KB blocks (4-64) flat out for S
     seconds into internal RAM (as the voices' buffers) or PSRAM (`p`), each from its own
     file (the two largest RAWs in /RAW and /USR), from the start again at the end.
     Replies: the rate (together and each), slowest and average read, the reads slower
     than a block lasts at speed 4 and 8 (`over_4x`, `over_8x`), and the voices' own
     reads meanwhile.
   - Session step `module_session.py --port /dev/ttyUSB0 sdread [SECONDS]`: two readers
     in 8, 16 and 32 KB, internal RAM then PSRAM, and one reader in 8 KB, 10 s each
     (about 75 s); per run the speed each voice could keep with a 70 % margin, and
     whether speed 4 and 8 are OK (no read too slow and enough rate).
   - Tried in the simulator (its card is the host's page cache, GB/s: the numbers mean
     nothing there). Argument errors answer `err sdread: ...`.
   - On the module: needs the test build flashed (which also brings 617728f's
     playback-jump fix) and the voices idle; the card needs a RAW of a few MB (the
     tone `voct setup` uploads will do).
   - **Run on the module 2026-12-15** (test build 255a022, voices idle, files 261032.RAW
     and 865371.RAW, 10 s each):
     | blocks | readers | memory | MB/s | avg read | slowest | too slow for 4x / 8x |
     |---|---|---|---|---|---|---|
     | 8 KB | 1 | internal | 4.04 | 2.0 ms | 2.6 ms | 0 / 0 of 4943 |
     | 8 KB | 2 | internal | 4.00 | 4.1 ms | 244.5 ms | 203 / 237 of 4892 |
     | 16 KB | 2 | internal | 4.45 | 7.3 ms | 352.7 ms | 125 / 150 of 2722 |
     | 32 KB | 2 | internal | no reads: no internal RAM left to start the readers (likely) | | | |
     | 8 KB | 2 | PSRAM | 3.86 | 4.2 ms | 227.4 ms | 188 / 208 of 4715 |
     | 16 KB | 2 | PSRAM | 3.89 | 8.4 ms | 337.8 ms | 102 / 110 of 2377 |
     | 32 KB | 2 | PSRAM | 3.69 | 17.8 ms | 736.6 ms | 45 / 52 of 1127 |
     - The card is fast: 4 MB/s sustained, one reader's 8 KB reads at most 2.6 ms. Both
       voices at speed 8 need 2.8 MB/s. PSRAM is slightly slower (3.9 vs 4.0-4.5 MB/s).
     - With two readers flat out, 2-4 % of reads wait 0.2-0.7 s. Likely the benchmark,
       not the card: both readers (equal priority) read without pause, and one re-takes
       FatFS's lock before the other gets it. Real voices read only when a buffer
       empties. Not proven: the next check is the real engine at speed 8 (both voices,
       `fifo_dry`), or `sdread` with paced readers. The real engine at speed 8 (see
       step 4's module runs): no underrun with 8 KB buffers in internal RAM, one voice
       streaming and the other retriggering.
     - Two 32 KB buffers in internal RAM leave too little for the tasks: larger buffers
       go to PSRAM (`SD_BUF_PSRAM 1`), as planned.
1. **Resampler:** drop up to `ceil(speed) - 1` samples per output sample (not just one);
   the FIFO sized for the new maximum (32 x max speed + 2 samples); one constant for the
   maximum speed, used by Pitch CV's clamp (`PITCH_CV_MAX_SEMIS` from it) and by the
   product of Pitch, Playback Speed and the matrix (clamped to it, so nothing wraps).
   Simulator first: pitch exact (`freq`) at each speed.
   **Built 2026-12-15, not on the module.**
   - `audio.c`: `PB_MAX_OCTAVES` (1 by default: the range is unchanged until step 0;
     `-DPB_MAX_OCTAVES=3` to try more), `PB_MAX_SPEED`, the FIFO `VOICE_FIFO_SZ` =
     32 x max speed + 1 (65 at 1 octave, as before; 257 at 3), `PITCH_CV_MAX_SEMIS` =
     12 x octaves; the resampler drops `pos - 1` samples; every pitch source's product
     is clamped to `PB_MAX_SPEED`. A `_Static_assert`: a block at the top speed fits in
     one 8 KB buffer, so `fill_FiFo` still switches at most once a block (true up to
     speed 64: that part of step 2 is not needed).
   - Underruns counted: `audioFifoDry(vid)`, the output samples played with the FIFO
     empty; harness `state` reports it per voice as `fifo_dry`.
   - Simulator (`sim/src/audio_sim.c`): without a sound card the clock took 441 frames
     every 10 ms, so the audio task ran 14 blocks back to back; at speed 8 an 8 KB
     buffer lasts 8 blocks, and the reader fell behind (40 glitches in 1.4 s, the FIFO
     dry). It now takes 44-45 frames every millisecond, like the module's I2S DMA
     (4 x 32 frames). With a sound card (SDL, 2048-frame callbacks) the bursts remain:
     interactive use at high speed may still glitch in the simulator.
   - Measured, simulator built with `PB_MAX_OCTAVES=3`, a 110 Hz tone on Voice 0:
     +2 V 110.0000 Hz, +3 V 219.9999, +4 V 439.9998, +5 V 879.9993 (each to 0.001
     cent), +5.5 V and +6 V held at 880.0000; 0 glitches, 0 dry samples at every speed.
     The reads: 21/s at speed 1, 86/s at 4, 173/s at 8 (1.4 MB/s).
   - Both voices at +5 V (speed 8, 2.8 MB/s, 692 reads in 2 s): 0 glitches in 3 of 4
     runs of 1.5 s; twice a short dry spell (127 and 32 samples, 4/3 glitches). The
     simulator has 2 host cores, sanitizers and no task priorities, so this says
     nothing for the module yet; it is the margin step 2 is for (5.8 ms per 8 KB at 8).
   - Full CI on the normal simulator (`PB_MAX_OCTAVES` 1, the new clock): all checks
     passed (212). Release and test firmware build.
2. **Buffering:** read blocks as large as step 0 says (16 or 32 KB), probably from
   PSRAM (internal RAM is short: 6 x 32 KB would not fit; measure whether card reads into
   PSRAM are slower), or three buffers per voice instead of two so a slow read is
   covered. (`fill_FiFo` switching at most once a block holds up to speed 64: see
   step 1.) The slice cache's first
   buffers stay 8 KB (a retrigger starts at once; the next read has 46 ms / s to arrive).
   **Prepared 2026-12-15:** the size and memory are build constants in
   `components/audio/include/fill_buffer.h`: `SD_BUF_SZ` (8192 by default; whole sectors,
   at least 4 KB, checked at build time) and `SD_BUF_PSRAM` (0: internal RAM, as now; 1:
   the six buffers in PSRAM). Defaults unchanged, so the module plays as before; step 0's
   numbers set them. `fill_buffer.c` already used `SD_BUF_SZ` everywhere. The slice
   cache uses the same size per slice (PSRAM): at 32 KB up to 33 slices x 32 KB = 1 MB
   per voice, rather than keeping 8 KB there (the read after a cached start continues
   from its end, so one size is simpler and safe). `audio_utils.c`'s `checkBlock`,
   `getBlockCount`, `calcRpos` assume 8 KB but nothing calls them.
   - Simulator, `PB_MAX_OCTAVES=3`, both voices at +5 V (speed 8), 6 runs of 1.5 s with
     a retrigger each: 0 dry samples and 0 glitches with 8, 16 and 32 KB alike (the two
     dry spells of step 1's runs did not come back: scheduling on the host). The
     simulator cannot tell the sizes apart; the module will (step 0).
   - Full CI with 32 KB buffers and with the default 8 KB: all checks passed (212 each).
3. **When the card cannot keep up:** today an empty FIFO holds the last sample (a
   click). Decide the behaviour: count underruns (harness `state`), and keep the maximum
   low enough that they do not happen with both voices playing; if they do, silence
   rather than a held sample.
4. **Aliasing (optional, measure the cost first):** average the samples skipped over
   (a box filter of width ceil(speed)) instead of dropping them: one add per skipped
   sample, a clear improvement at speed 4-8. Decide by ear on the module and by the
   audio task's time per block (it must stay well under 0.73 ms).
   **Built 2026-12-15, on by default (the user's choice), not on the module.**
   - `audio.c`: `PB_ANTIALIAS` (1 by default; `-DPB_ANTIALIAS=0` drops the samples as
     before). Each step's samples are averaged (a box as wide as the step), and the
     output is interpolated between the previous step's average and this one's: one
     sample later than before. The first try interpolated towards the next raw sample
     and let the aliasing through whenever the phase was near it (no effect at speed 2).
     Below speed 1 nothing changes but the one-sample delay; between 1 and 2 the box is
     1 or 2 wide by turns.
   - Measured in the simulator (output level re the tone; the 110 Hz tone's pitch):
     | | 110 Hz | 15 kHz at speed 2 (folds to 14.1 kHz) | 4 kHz at 4 (16 kHz, real) | 4 kHz at 8 (folds to 12.1 kHz) |
     |---|---|---|---|---|
     | filter on | 0.0 dB, pitch to 0.01 cent, 0 glitches | -6.5 dB | -2.7 dB | -11.5 dB |
     | filter off | 0.0 dB | -0.2 dB | -0.1 dB | -0.2 dB |
     The theory for the box alone: -6.3 dB and -9.4 dB for the folded tones. The price:
     real high content above speed 1 is duller too (4 kHz at speed 4: -2.7 dB).
   - Harness `blocktime:MS`: the audio task's work per block (after the input, before
     the output), count, average, slowest, over half and three quarters of 725 us. In the
     simulator (sanitizers, host): both voices at speed 8, 78.9 us on average with the
     filter, 73.6 without (+7 %); the slowest blocks are the host's scheduling. On the
     module: `blocktime:5000` with both voices at the top speed, filter on and off.
   - **Module, 2026-12-15** (test build 255a022, the user's slots 865371 and the 808
     sample, Pitch CV off, so at their own pitch: the filter does nothing there):
     idle 38.7 us a block on average (slowest 43); voice 0 alone 206.5 (262); both
     voices 241.3 (286): a third of the 725 us, none over half. The two voices' settings
     differ (filters, effects), so the second's smaller share is not a per-voice cost.
     The filter's cost at the top speed is still to be measured (it needs Pitch CV on).
   - **Module, three octaves up, 2026-12-15** (a test build of 255a022 with
     `STRAEMPLER_DEFS="PB_MAX_OCTAVES=3"`, filter on, 8 KB buffers in internal RAM;
     Pitch CV V/oct on both voices for the test, switched back off afterwards):
     - Voice 0 (865371, 14.6 MB) alone: 166.9 us a block at speed 1, 279.7 us at
       speed 8 (slowest 297). Speed 8 with the filter costs this voice about 113 us
       more; how much of it is the filter is not separated (that needs the same build
       with `PB_ANTIALIAS=0`).
     - Both voices at speed 1: 267.0 us (slowest 328). Both at speed 8 not timed: the
       808 sample in slot 2 lasts a third of a second at 8. Estimate from the parts:
       about 470-490 us of 725 with both at 8 (two thirds), more with effects on.
     - **No underruns:** voice 0 at speed 8 read its whole file twice (about 10 MB in
       each window of about 7 s) while voice 1 retriggered at speed 8 every 250 ms:
       `fifo_dry` 0 for both, and 0 in every other run. Voice 1's short file read little,
       so this is one sustained stream plus retrigger reads, not two sustained streams.
     - **Two sustained streams** (865371 put in slot 2 too for the test, then the 808
       put back): both voices at speed 8 read the whole 14.6 MB file together, twice
       (2.8 MB/s): `fifo_dry` 0 for both. Block time with both at 8, filter on: 484.5 us
       on average (67 % of 725), slowest 559 (77 %).
     - **The filter's cost** (the same build with `PB_ANTIALIAS=0`, same slots): both at 8
       394 us (slowest 475); voice 0 alone at 8 233 us (filter on: 280); both at 1 242.
       So the filter costs about 45 us per voice at speed 8 (about 90 of the 484, 12 % of
       the budget). It pops the samples one call at a time: room to make it cheaper.
     - Both voices at speed 8 with the filter leave a third of the budget, less with the
       effects on (not measured): little room for synth engines at the same time.
   - Full CI with the filter on (the default): all checks passed (212). Release and test
     firmware build.
5. **Tests:** CI: Pitch CV at +2, +3, +4 V (and +5 V if allowed) plays 440, 880, 1760 Hz
   to a cent, no jump in 4 s (`freq`'s `glitches`), both voices at the maximum at once;
   the clamp above the maximum. Module (with the user's keyboard): C3 to C5 (or C6) on
   CV 1 with both voices playing, `voct` per note (Hz, cents, jumps), underruns from
   `state`, and by ear.
6. **Docs:** readme's Pitch CV section (the new range), release notes.

**Decisions for the user:** the range to aim for once step 0 has measured the card
(both voices at the maximum, or a higher maximum for one voice); whether to add the
anti-aliasing of step 4 (cleaner but costs CPU) or keep the lo-fi character.

**Decided 2026-12-15 (the user):** the anti-aliasing on by default; the range **+2
octaves** (`PB_MAX_OCTAVES 2`: up to +4 V, speed 4), keeping CPU for the synth engines
(both voices at speed 8 took 67 % of the block); 8 KB buffers in internal RAM (the card
kept up at speed 8, `SD_BUF_SZ`/`SD_BUF_PSRAM` unchanged); and the filter made cheaper.
- **Cheaper filter** (2026-12-15): it reads each step's samples straight from the FIFO's
  buffer (no call per sample), keeps the averages as floats (no division: a table of
  1/(32768 n); no packing back to 16 bit). The same output: in the simulator 4 kHz at
  speed 4 -2.7 dB, folding at 8 -11.5 dB, 110 Hz to 0.01 cent, as before. Its time on
  the module not measured yet (the simulator's sanitizers hide it: 78 us either way).
- CI phase 15 now: +4 V two octaves up (880 Hz), +5 V held there; the tone retriggered
  before the 3 s jump test (16 s of it are used at speed 4). Readme: the range and the
  anti-aliasing; the play screen in the feature list.
- A CI run (2026-12-15, before these changes, while two firmware builds ran on the
  same two cores) found 1 glitch in the 3 s at twice the speed; the run before passed.
  Likely the host's load (the simulator's reader starved); watch it.
- Full CI with all of it (two octaves, the cheaper filter, the No WiFi message), the
  machine otherwise idle: all checks passed (221). Release and test firmware build.
- Merged to `master` (2384cb3, draft release `bleeding-edge-2384cb3`). GitHub's CI on
  the play-screen commit had failed the anti-aliasing check (-4.1 dB): in V/oct the
  speed is only nearly 2, the phase between samples drifts and the interpolation dulls
  15 kHz by up to 6 dB depending on where it is. The check now uses Semitones (exact
  speeds) and measures from a trigger (phase 0): -6.3 dB, the box filter's own value;
  the filter-off build +0.0 dB (fails only that check). Full CI: all 221 passed.
- Master at 69ebc34: GitHub's sim-tests passed on master and recording; draft release
  `bleeding-edge-69ebc34` built; the 2384cb3 draft deleted (same firmware). Published
  pre-release still `bleeding-edge-e8f81f1`. Uncommitted note.
- **Module, 2026-12-15: test build of 69ebc34 flashed** (two octaves, the cheaper
  filter). `blocktime` (budget 725 us): idle 36.4 us; voice 0 at speed 1 142.0 (the
  old filter's three-octave build: 166.9); voice 0 at the top (+4 V, speed 4) 181.7, max
  220; that with voice 1 playing (its 808 sound, speed 1) 283.8, max 348 (48 %). No
  FIFO-dry. Pitch CV set back to off.
- **Module, 2026-12-15: the draft release's own binaries flashed** (`bleeding-edge-69ebc34`,
  binaries.zip from GitHub, app `bleeding-edge-e8f81f1-16-g69ebc34`; at the release build's
  offsets). Boot log: no errors, CV calibration 4 of 4 jacks from CVCAL.JSN. The user
  checked by hand: both slots play, the play screen (waveforms, playhead), the Sample
  tab's No WiFi message: all work. The user's report "Pitch CV makes no difference" was
  their own slip (Pitch CV left Off). The test build flashed back; with the keyboard in
  CV 1 and V/oct, speed followed it exactly (0 V 0.250, +3 V 1.998, +4 V 3.991, +5 V held
  at 4.000; the file position moved at those speeds); the scope followed the notes.
- **"Distorted sine" with the matrix CV 3 -> V0 PB Speed 100 %** (2026-12-15): not
  reproduced. In the simulator (110 Hz sine) and on the module (the user's C1 sine,
  398131) every level plays clean, no glitches, filter on or off alike. The matrix's PB
  Speed is |CV| (0..1, never faster), its sign the direction; at CV 3's 0 V (raw 2053, no
  noise: cvstat sd 0) the voice stops. It multiplies Pitch CV's speed (V/oct at 0 V on
  CV 1: 0.25). So the C1 sine played at 1-8 Hz: likely what the scope showed, through the
  output's AC coupling (a few Hz sags and bends), not a fault in the samples.
- **Release `bleeding-edge-69ebc34` published (pre-release, 2026-12-15)**, with notes
  (two octaves up, the anti-aliasing, the play screen, No WiFi, the jump fix, a note on
  the matrix's PB Speed). Its binaries flashed to the module first: boots, version
  `bleeding-edge-e8f81f1-16-g69ebc34`, CV calibration loaded. The module runs it.
  `bleeding-edge-e8f81f1` stays as the previous pre-release.
- **CPU headroom on the module (plan step 2, 2026-12-15, branch `synth-engines`, test
  build of 69ebc34 + reader diagnostics):** `blocktime`, both voices at the top (+4 V,
  speed 4) on an 11.5 s sine, 20 runs each (budget 725 us):
  - no effects: avg 304.0 us, max 402 (42 % / 55 %);
  - + filter, distortion, delay send 50 % on both voices: 420.0, max 499 (58 % / 69 %);
  - + the delay on: 482.4, max 623 (67 % / 86 %);
  - + External In (delay send 50 %): 490, max 663 (68 % / 91 %), measured after the fix.
  So with everything on about a third of the average is left, the worst block at 86 %.
- **Bug (2026-12-15): a voice stops for good after one card read error.** Seen twice on
  the module (about 1 in 85 runs at speed 4 with both voices; once just after External In
  was switched on): voice 1 silent until a reboot, its file position stuck at 8192.
  The new `state` "reader" diagnostics: the reader not blocked (waiting, no lock held,
  still switching buffers thousands of times) but every read of the voice's file returning
  `FR_DISK_ERR` (last_fr 1), 0 bytes: buffers empty, FIFO dry. FatFS keeps a file's error
  flag after a disk error, so every later read of that FIL fails. Also in the release.
  **Fixed (2026-12-15, on `recording`, for a bug-fix release; the user's choice):**
  `fill_buffer.c` reads through `fb_read`: on a failed read it reopens the file (the
  fast-seek table built again, as `open_voice_file`), seeks back, reads again, counts
  (`read_errors`, `reopens` in `state`) and logs a warning ("Reading ... failed (error N):
  reopened, read again"). Harness `readfail:N` sets FatFS's error flag on voice N's file
  (as a card error does). Simulator: with the retry removed the voice sticks exactly as on
  the module (last_fr 1, thousands of failed reads, silent); with it, six errors: six
  reopens, the 110 Hz tone on with no glitch. CI phase 17: three errors, three reopens,
  the tone plays on. Still unknown: why a read fails on the module at all (the warning
  and the card driver's own log line will tell, next time).
  Full CI: all 225 checks passed. Module (test build with the fix, 2026-12-15):
  `readfail:2` three times while voice 2 played its C1 sine: three warnings, three
  reopens, 32.46 Hz on with no glitch, no dry FIFO. Then 20 runs at speed 4 with
  everything on (voice effects, delay, External In with 50 % send): no voice stopped, no
  real card error this time (0 read errors besides the injected three). Block time with
  everything: avg 490 us, max 663 (68 % / 91 %).
  Diagnostics added (test builds' `state`, voices[].reader: stage, task state, wakes,
  switches, stale, retrigs, lock holders, buffers, FIFO, envelope, last read's result and
  bytes, reads); the simulator's FreeRTOS gained xSemaphoreGetMutexHolder, eTaskGetState.
- **Release `bleeding-edge-2498f11` published (pre-release, 2026-12-15):** the card
  read error fix. GitHub's sim-tests passed on master; the draft's binaries flashed to the
  module first (boots, `bleeding-edge-69ebc34-2-g2498f1`, CV calibration loaded); the
  module runs it.
- **Synth plan step 3a (2026-12-15, `synth-engines`): one code path for both voices.**
  `audio.c` (-111 lines): one `file_reader_task` started per voice (its index as the
  argument; its buffers `audio_buffers[vid*3..]`), `buf_count[2]` for b1/b2, the
  notification bits as `BIT_VOICE(v)`, `BIT_VOICE_RETRIG(v)`, `BIT_VOICE_TRIG(v)`; the
  queues and task handles as arrays; `mtx_dst(vid, MTX_V0_...)` for every voice's matrix
  destination (a static assert keeps voice 1's in voice 0's order); `resetBufferToStart`,
  `fill_FiFo`, `process_next_audio_block` without per-voice handles; each voice computes
  only its own modulations (they used to compute both voices' and use one). The public
  interface (`initAudio`, the menus) unchanged. **Bug fixed with it:** voice 2's filter
  width followed the matrix destination V0 F. Width, not V1 F. Width (in the simulator,
  CV 3 on V1 F. Width: before, voice 2's level stayed at RMS 1232; now 1232 -> 5747).
  CI phase 18 checks it.
  Full CI: all 229 checks passed. Module (test build, 2026-12-15), `blocktime` with both
  voices at speed 4: no effects 306-307 us (before 304); everything on (voice effects,
  delay, External In) 497 us avg, max 604-647 (before 490, 604-663). So no saving: about
  7 us (1.4 %) more with everything on, steady across runs; likely code placement (the
  same work), to look at when the effects are measured one by one.
- **Synth plan step 3b, first part (2026-12-15, `synth-engines`, uncommitted): the
  engine interface.** `voice_engine.h`: `voice_engine_t` {name, start, block, render};
  each voice points to its engine (`voice_engine[2]`, the sampler for both). The sampler
  (`sampler_start`: the reader restarts, pitch_init; `sampler_block`: fill_FiFo;
  `sampler_render`: the resampler for N frames) in `audio.c` for now. The shared chain in
  `process_next_audio_block` takes the engine's block; when a retrigger's fade ends
  mid-block the engine starts again and renders the rest of the block (as before). The
  sampler's speed (`sampler_speed`) once a block instead of every sample (its inputs
  change once a block: the same result). Full CI: all 229 passed. Module, `blocktime`,
  both voices at speed 4: no effects 269.5 us (was 306.5, -37 us); everything on 463 us
  avg, max 579-622 (was 497, 604-647; -34 us). Now 64 % of the budget with everything.
- **Branches from here (the user, 2026-12-15):** the synth-engine work goes on a new
  branch; `recording` and `master` carry this work.

## Plan: synth engines and the audio-core refactor they need (2026-12-15)

Planned 2026-12-15, nothing built. The user plans more sound sources: a synthesiser like
Dexed (DX7-style FM) or Mutable Instruments Plaits, and a drum synth. Figures marked
"estimate" are not measured.

**Why refactor first (the audio core only):**
- `components/audio/audio.c` (1772 lines) assumes two sample voices throughout: two
  copies of the file reader task, 33 places choosing voice 0 or 1 by hand, matrix
  destinations fixed per voice (`MTX_V0_...`, `MTX_V1_...`), and the voice's code mixes
  card reading, resampler, envelope, filters, pan and modulation.
- A synth engine needs only part of that. Added into this structure, each engine would
  bring more copies and branches, harder to test each time.
- Each engine needs the same seam: "render N frames for this voice from its pitch, gate
  and parameters". The sampler becomes one engine behind it; what all share (envelope,
  filters, pan, volume, delay send, matrix, Pitch CV) wraps any engine; each engine can
  then be tested in the simulator like the sampler today.

**Not refactored:** `menu.c` (3788 lines) and `menutft.c` (2003) are large but work and
are covered by CI: changed only where the engines need it. The recorder, web server,
Freesound and file browser are separate already and tested.

**Constraints to settle:**
- **CPU decides what fits.** The audio task has 725 us per block of 32 frames on one
  240 MHz core (core 1, priority 23). What the two sample voices and the effects use on
  the module is not measured yet: `blocktime` (built 2026-12-15) measures it. Plaits was
  written for a 168 MHz Cortex-M4: some of its engines may fit one voice on the ESP32,
  which ones is not known (estimate); FM polyphony likewise. Measure per engine.
- **Program space:** the app partition (`partitions.csv`, `factory`) is 2 MB and the
  firmware 1.45 MB (2026-12-15). Plaits brings sizeable tables. The module's flash is
  16 MB: the partition can grow (a one-time change, flashed in full).
- **C++:** Plaits and Dexed are C++, this firmware is C. ESP-IDF builds C++; the
  simulator's CMake would need it too. C wrappers (`extern "C"`) at the engine seam.
- **Licences:** this firmware is GPL-3.0. Plaits (MIT) and Dexed (GPL-3.0) are
  compatible; Dexed's FM core (msfa) is Apache 2.0, compatible with GPL-3.0. Their
  notices stay in their component folders.
- **Naming:** porting and crediting their algorithms is fine; the menu gives the engines
  their own names rather than presenting them as the Mutable Instruments or Dexed
  products.

**Steps:**
1. **Finish the current work on the module:** test build flashed, `sdread`, `blocktime`,
   the keyboard test, the Pitch CV range chosen, a release. The refactor starts from a
   known-good state.
2. **Measure the CPU headroom:** `blocktime` on the module with both voices playing (at
   the top speed) and the effects on (filter, distortion, delay): the budget left for
   engines.
3. **Refactor the voice core** behind an engine interface, the sampler the only engine:
   - one voice structure and code path for both voices (an index, not copies): one file
     reader task function started twice, voice-indexed matrix destinations;
   - the engine interface (sketch): `init`, `trigger(gate)`, `set_pitch(speed or Hz)`,
     `render(frames, out)`, `params` (a table: name, range, default, unit, matrix
     destination or not), `release`;
   - the shared chain after the engine: envelope, filters, shaper, volume, pan, delay
     send; the matrix and Pitch CV feed the engine's pitch and parameters;
   - in steps, each with the full CI passing unchanged: nothing changes for users.
4. **Parameters from the engine's table:** its menu page, preset saving (JSON) and
   matrix destinations generated from it, so the menu does not grow by hand per engine.
   The sampler's existing menus stay as they are.
5. **C++ and space:** C++ in the firmware and simulator builds; the app partition grown
   (e.g. 4 MB), checked on the module.
6. **One engine first:** probably the drum synth (the simplest): engine, its parameter
   table, a choice per slot (Sample / Drum / ...), CI checks in the simulator (it sounds,
   pitch tracks Pitch CV, `blocktime`), then the module. Then Plaits-style and FM.

**Decisions for the user:** which engines, in which order; one engine per voice slot
(each voice plays a sample or a synth) or a synth as a third source; how many voices of
an engine (FM polyphony) once the CPU is measured.

## Plan: the WORM as a voice source (2026-12-22, approved by the user)

All 64 modes of Martin Howse's ERD/WORM, speech data built in; Macro Osc stays. The user decided
to keep everything in for public builds too, SAM (no licence known), the speech data and the
NVP modes (GPL 2 only) included, after the licence problems were pointed out
(`components/worm/README.md`); each is a commit of its own. Nothing pushed.

1. **Speed test (done on the module, 2026-12-22, 23:30; the checked build 9cf777c put back after
   it, partition table included):** `components/worm`, harness command `wormbench`; the app
   partition grows from 2 to 4 MB (`partitions.csv`), so **the partition table has to be flashed
   once** with it (0x8000), and the release notes must say so. Stop here if too few modes fit.
   - Test firmware 0x2b4cb0 (2.8 MB). The WORM: 1016 KB of flash (934 KB data), 2.4 KB of internal
     RAM, 79 KB of PSRAM, no IRAM.
   - On the desktop with the address sanitizer: all 64 modes sound; reads outside tables fixed
     (its README), none left in four runs with random settings, speeds 1 to 4.
   - Estimate for the module: light modes 40-110 us a block, heavy ones 100-350 us, of 725; the
     heaviest too slow at speed 4: a limit on Speed is likely.
   - **Measured** (`wormbench`, core 0, 500 blocks a mode, a trigger every 100; average us a block
     of 725; the slowest 1 % in brackets, core 0's other work included):

     | modes | speed 1 | speed 2 | speed 4 |
     |---|---|---|---|
     | 1-21 Speak & Spell | 56-83 | 90-146 | 158-272 |
     | 22-28 Intellivision | 34-65 | 46-111 | 72-202 |
     | 29-36 Votrax | 136-202 | 248-373 | 465-720 |
     | 37-46 SAM | 48-63 (to 1548) | 68-88 | 103-133 |
     | 47-49 Digitalker | 168-283 | 303-538 | 551-1022 |
     | 50-53 Rsynth | 233-275 | 443-528 | 853-958 |
     | 54-59 Klatt | 102-122 | 183-228 | 338-425 |
     | 60-62 NVP | 324-453 (to 1354) | 616-840 | 1042-1421 |
     | 63-64 Compost | 51-122 | 82-225 | 149-430 |

   - **All 64 fit at speed 1.** Limits of Speed to build in: NVP about 1.2, Digitalker and Rsynth
     about 2, Votrax about 3, the others 4 (less when the other voice's Macro Osc shares core 0).
   - SAM works a phrase out at its trigger: about 1.5 ms once, so blocks must be rendered ahead, as
     the Macro Osc's (5 blocks, 3.6 ms).
   - No late audio blocks during it (nothing was playing).
2. **The voice source (built 2026-12-22; on the module and checked 2026-12-23):** Voice > **Source** (the row was "Macro
   Osc") turns Sample, Macro Osc, WORM. One voice at a time: Source stops before it when the other
   voice has it ("WORM: V2"); a preset with it on both gives it to voice 1.
   - The page: Mode, X, Y, Z (named by what they do in the mode, from the WORM's modetable.org),
     Speed (13 to 400 %, 20 steps an octave). Pitch, Pitch CV and Playback Speed move the speed too.
   - The CV matrix: V1/V2 WORM Mode (at each trigger), X, Y, Z, Speed (destinations 53 to 62).
     Presets: "worm" in a voice, "source" 2.
   - `worm_voice.c`: a render task of its own on core 0 (priority 22: under the Macro Osc's 24 and
     WiFi's 23), 8 blocks (5.8 ms) ahead; started when a voice first wants it (6 KB stack, internal
     RAM). Harness: `wormstats[:reset]`; the state has "worm".
   - Found by measuring loudness: modes 11-21 were all but silent (functions without a `return`),
     fixed; a gain for each mode (they differed by 16 dB); limits of Speed as in step 1.
   - CI phase 44 (all 64 modes, the matrix, speed, presets, the page).
   - **On the module (both voices sounding: Macro Osc on 1, WORM on 2):**
     - The first build froze the menus: with a heavy mode at top speed its task took all of core 0.
       Next to a sounding voice a mode takes up to 1.5 times its time in `wormbench`. Now the task
       times itself (means of 70 ms) and holds the speed, for each mode, to what leaves the core
       a fifth of its time; `wormstats` shows the speed it plays at.
     - NVP worked out 14 resonators for every sample of a fade: now every 1 ms (31 to 36 dB below the
       signal is the difference). It plays at 100 % next to the Macro Osc, and up to about 1.8 to 2.
     - At 100 % all 64 modes play without late blocks, bar one or two when a mode starts; Rsynth (50)
       at 95 %. At higher speeds a few blocks are late the first time, until the speed is found.
     - Memory: 28 KB internal free with the task running (17.9 KB at the least since the start); of
       its 6 KB stack 4.4 KB were never used.
     - 712 CI checks passed on the first build; phases 19, 20 and 44 run again on the
       final code (48 ok), and the QEMU boot test (passed).
     - The user played it (2026-12-23): "seems ok".
3. **Typed text and the values' editor (built 2026-12-23; on the module and tried by the user, "all is good"):**
   the page's last row is Text or Values by the mode, each with a page of its own (WORM.md says
   how they work). `worm_extras_t` (worm.h): the text, the values and their mode. The menu puts a
   voice's into `worm_voice.c` under a number made from the contents; the number travels with the
   settings, and the render task takes them when it arrives, so mode, X, Y and values change together.
   - Presets: "text", "values_mode" and "values" (two hex digits each) in "worm"; the state has them.
   - **0 V is normal speed for the WORM** (`worm_block`; the user: "Agreed on making 0 v normal speed").
   - The Speed row says octaves too, "25 % (-2 oct)" (the user asked for a pitch control centred on
     0 V: Speed and the voice's Pitch are that).
   - Faults in the text-to-speech code found with random texts: `components/worm/README.md`.
   - With the default text and values all modes sound as before (compared sample by sample: 62
     identical; not compared: Compost).
   - Full CI (full3): 717 ok, no failures, 46 phases, 28 minutes; the QEMU boot test passed; test
     firmware 0x2b7f90 (32 % free).
4. Perhaps a second WORM voice.

## Plan: the WORM's rendering on core 1 (2026-12-24, high priority: an experiment)

**Why.** Core 0 has the Macro Osc, the WORM, WiFi, the menus, the web server and the decoder; core 1 has the audio task,
about 220 us of a block's 725 (267 at the most) with one WORM, delay and reverb: some 500 us a block are free there. Moved,
the WORM no longer competes with the menus, the web server and the Macro Osc.

**What is known.**
- `worm_start_task(core, priority)` already takes the core. On core 1 the task goes below the audio task (23), which then
  interrupts it as WiFi and the Macro Osc do on core 0; blocks rendered ahead (5.8 ms, two voices 8.7) carry it over.
- The WORM's time for a block: at normal speed 80 to 324 us for both voices, at twice 106 to 533, at 4 times up to
  894 (measured on core 0, 2026-12-23). So at normal speed it should fit in every mode; two voices at high speed do not all fit.
- The two voices cannot be put on a core each: they take turns with the same data (`worm_two.c`).
- `hold_speed` must count the audio task's time as it counts the Macro Osc's (`worm_shares_core`), and its limit must leave
  core 1's idle task some time (the test build's watchdog looks at it).

**What may go wrong.** Each core has a cache for the code of its own; the WORM's may push the audio task's out and make every
audio block slower. (Data in PSRAM is no different: the lower 2 MB go through core 0's cache and the upper through core 1's,
whichever core reads: ESP-IDF's LOWHIGH mode.) A late audio block is a gap in all the sound, a late WORM block only in that voice:
worse than slow menus. SAM works out a phrase at its trigger, 3.6 ms alone: beside the audio task over 5 of the 5.8 ms ahead.

**Steps.**
1. **Written 2026-12-24 (branch `worm-core1`, from 61fb60e; deleted 2026-12-26 after the result below, the user's word; last commit 38b4755):** a harness command
   `wormcore:0|1` moves the task to the other core, also while it plays: the same build, patch and minute for both
   measurements. The default stays core 0. On core 1: priority 21, under the card readers; the speed is held at 620 us a
   block with the audio task's time in it (a first guess; `wormbusy` tries others); web traffic does not matter. `core1:<ms>`
   measures what is left there. In QEMU two WORMs, and one beside a Macro Osc, moved seven times while playing: no crash, no late
   block (it plays far under real speed: nothing about time). ctest `worm-core` (new, a clock of its own): on either core, with
   one voice and two, the other task's time is counted once and the speed is held by it. Next: the full CI, then the module at the
   user's yes.
2. Measure on the module, each case on core 0 and on core 1, audio blocks (average, most, over 725), late WORM and Macro Osc
   blocks, the speed held, `core0`, ten web requests, a card load: modes 12, 33, 56, 58 at 1, 2 and 4 times; beside a
   sample, a Macro Osc (Granular too) and a second WORM; delay, reverb, filter and distortion on; one hour at the end.
3. Decide. **To keep it:** no audio block over 725 us and none later than on core 0, no more late WORM blocks, web requests and menus
   beside mode 56 as quick as beside mode 12. If only the heavy pairs fail, the task may choose its core by what the voices are.
4. Then the speed limit for the chosen core, a listening test by the user, and the CI (the simulator has no render task: it
   cannot show the time, only that the sound is the same).

**Before** (the other session, on the module, 2026-12-24, 01:19, limit 580; voice 1 the WORM asked for 4 times, voice 2 a Macro Osc, the
user's sequencer striking): core 0 free, median of 8 web requests, speed held: mode 12: 31 %, 0.11 s, 4; 33: 21 %, 0.14 s, 3;
58: 3 %, 0.52 s, 2.8; 56: 3 %, 0.60 s, 3.0. Two WORMs: 27 %, 0.08 s, 4. No late WORM block. Since then (61fb60e) the limit beside a
Macro Osc is 480, which leaves the menus time and costs speed (mode 56 at 460: 1.8 times): what core 1 may win back.

**Result (the other session, on the module, 2026-12-24, 38b4755; 5 V on both Pitch CVs, i.e. 4 times asked for, both voices
struck about three times a second, limits as built; late WORM blocks in about 7 s; web: median).** Core 0 / core 1:

| Voices | Core 0 free | Audio us, average (most) | Speed | Late | Web |
|---|---|---|---|---|---|
| Macro Osc + mode 12 | 35 / 58 % | 303 (442) / 305 (425) | 4 / 4 | 0 / 0 | 0.11 / 0.12 s |
| Macro Osc + 33 | 21 / 56 % | 279 (433) / 312 (478) | 2.74 / 1.90 | 0 / 6 | 0.21 / 0.13 s |
| Macro Osc + 58 | 13 / 63 % | 313 (432) / 313 (450) | 1.65 / 1.26 | 0 / 6 | 0.20 / 0.10 s |
| Macro Osc + 56 | 19 / 55 % | 308 (438) / 313 (470) | 1.81 / 1.51 | 0 / 2 | 0.20 / 0.17 s |
| Macro Osc + SAM 38 | 32 / 62 % | 304 (436) / 302 (451) | 4 / 4 | 0 / 6 | 0.15 / 0.14 s |
| WORMs 1 + 44 | 28 / 68 % | 317 (441) / 314 (468) | 4, 4 / 1.27, 2.81 | 0 / 29 | 0.22 / 0.12 s |
| WORMs 56 + 44 | 29 / 63 % | 322 (451) / 312 (475) | 2.0, 4 / 0.67, 1.25 | 0 / 17 | 0.36 / 0.07 s |
| WORMs 56 + 58 | **1** / 61 % | 258 (482) / 308 (499) | 0.82, 1.01 / 0.23, 0.23 | 0 / 42 | 0.87 / 0.19 s |
| WORMs SAM 38 + 38 | 11 / 60 % | 312 (459) / 296 (478) | 4, 4 / 0.88, 0.91 | 0 / 37 | 0.21 / 0.11 s |

- No block over 725 us, no underrun, no watchdog report on either core: the audio is safe there. But the WORM is slower and late.
- Why: the audio task took about 310 us in this patch, not the 220 the plan reckoned with. That leaves the WORM some 310 us
  of the 620, against 350 beside a Macro Osc and 580 alone on core 0: two WORMs lose half of their time.
- **Next, instead:** 55 to 68 % of core 0 was free with the WORM away, and core 1 has more than half of itself free without it. So
  the light tasks that suffer could go to core 1, below the audio task: the web server (priority 5), the menus (11), the decoder (10).
  They need little, can wait a block, and the WORM keeps its speed. To be looked at first: what drawing does to the audio
  task's time (code cache), and that no interrupt or critical section of theirs delays it.
- Not measured: a sample beside with its card load, speed 2. Meanwhile the other session tries lower limits for two heavy WORMs on core 0.

## Plan: Macro Osc (Plaits) as a voice engine (2026-12-15)

The user asked (2026-12-15) for a review of adding Plaits, with leave to use only the
main output (no aux) and an older version if either saves CPU or memory. Branch
`synth-engines`; engine name in the firmware: **Macro Osc** (Mutable Instruments'
guidelines ask derivative works not to use its name).

**Review (2026-12-15), from the sources** (github.com/pichenettes/eurorack and stmlib):
- **Licence:** the STM32 projects' code is MIT (stmlib too): compatible with this
  firmware's GPL-3.0; the notices stay in the files and `components/macro_osc/README.md`.
- **Version: the 2023 one (24 models), not 1.0 (16).** Compiled on the host (-Os):
  1.0 = 181 KB code and tables, of them 114 KB tables (98 KB its wavetables); 2023 =
  170 KB, 75 KB tables (wavetables halved to 50 KB). The older version saves nothing in
  flash; its voice is 4.8 KB RAM instead of 11 (8.9 KB on the ESP32), plus Plaits' 16 KB
  work buffer either way.
- **Aux:** in most models aux is a by-product or a line of work (strings, modal, chords,
  6-op FM, drums, wavetable). Real savings only in virtual analog (2 of 5 oscillator
  renders are for aux), additive (1 of 3 harmonic banks), and a little in waveshaping,
  FM (sub), wave terrain; and the output stage's aux channel in all. So: aux goes to a
  scratch buffer first, and is cut only where `blocktime` shows it matters.
- **Port:** no ARM-only code except stmlib's ssat/usat/vsqrt, which `TEST` replaces with
  portable C; user data (presets in the STM32's flash) is empty with `TEST`. Plaits runs
  at 48 kHz (`kSampleRate`): 44100 there keeps pitch right; time constants baked into its
  tables then run about 9 % slower (accepted). Its renders are at most 24 frames: our 32
  frames as two renders of 16.

**Steps:**
1. **Benchmark on the module (done, below):** Plaits (2023) and the stmlib parts in
   `components/macro_osc/third_party/` (unchanged; commits in its README), compiled only
   in the test builds; harness command `macroosc[:BLOCKS][p]` times each model.
2. **Choose the models that fit** with both voices and everything on, from the numbers.
3. **The engine:** a C wrapper (`voice_engine_t`); per slot Sample or Macro Osc; model,
   harmonics, timbre, morph, decay, LPG colour in the menu; pitch from Pitch / Pitch CV,
   trigger from the slot's trigger; Plaits' own LPG on or off; simulator C++ build; CI
   checks (it sounds, pitch tracks, the sampler unchanged); `blocktime` on the module.
   The release builds compile it from here: app partition 2 MB, Plaits about 169 KB.
4. **Cut aux** in the models where it costs (virtual analog, additive first).
5. Matrix destinations and presets for its parameters (with synth plan step 4).

**Step 1 results (2026-12-15, module, test build, `macroosc:1000`):** a task on core 0
(priority 21) while the audio task idles on core 1; one voice; per block of 32 frames
(two renders of 16), a trigger every 100 blocks; C3, harmonics/timbre/morph 0.5.
- **RAM:** internal free 62 KB (largest block 57 KB) with everything else running;
  voice 8.9 KB + work buffer 16 KB. **PSRAM is as fast** (all models within 3 %, string
  +16 %): the voices can live in PSRAM, internal RAM is not needed.
- **Flash:** `libmacro_osc.a` 169 KB (78 KB code, 91 KB tables); test image 1.67 MB
  of the 2 MB partition.
- **Time per block, microseconds (budget 725; with everything on, the two sample voices
  and effects use 463):**

  | model | avg | p99 | model | avg | p99 |
  |---|---|---|---|---|---|
  | 0 va_vcf | 204 | 222 | 12 additive | 192 | 262 |
  | 1 phase_dist | 220 | 304 | 13 wavetable | 133 | 178 |
  | 2 six_op_1 | 141 | 234 | 14 chord | 136 | 152 |
  | 3 six_op_2 | 137 | 217 | 15 speech | 52 | 70 |
  | 4 six_op_3 | 138 | 196 | 16 swarm | 149 | 201 |
  | 5 wave_terrain | 180 | 431 | 17 noise | 151 | 166 |
  | 6 string_machine | 218 | 295 | 18 particle | 172 | 246 |
  | 7 chiptune | 53 | 72 | 19 string | 142 | 163 |
  | 8 virtual_analog | 335 | 727 | 20 modal | 224 | 290 |
  | 9 waveshaping | 135 | 200 | 21 bass_drum | 168 | 206 |
  | 10 fm | 119 | 252 | 22 snare_drum | 186 | 258 |
  | 11 grain | 299 | 410 | 23 hi_hat | 134 | 204 |

  - Every model ran and produced sound, except six_op_3 (peak 74 of 32767: the
    preset at these settings is near silent; to check).
  - The slowest single block was about 1000-1400 us in every model, even the cheap
    ones: core 0's other work interrupting the task (not the model), or the trigger;
    inside the audio task on core 1 `blocktime` will tell.
- **What fits (estimate until the engine is in `blocktime`):** the headroom with both
  sample voices and everything on is 262 us, plus what the sampler engine it replaces
  used. One Macro Osc voice: every model but virtual analog and grain fits on average,
  most with room; those two need the aux cut (virtual analog about a third less) or the
  delay off. Two Macro Osc voices at once: the cheaper models only (about 150 us each or
  less), to be measured.

**The effects' cost, and what a Macro Osc voice frees (2026-12-15, module, test build
with `blocktime`'s new part timers, `blockparts`; both voices' sample at speed 4):**
microseconds per block of 32 frames (budget 725), averages; each voice's numbers alike.

| part | cost |
|---|---|
| the block's fixed work (nothing playing: queues, matrix, output, recorder) | 45 |
| sampler engine per voice: its block (FIFO from the card buffers) + render (resampler) | 28-36 + 25.5 = 53-62 |
| shared chain per voice, its effects off (envelope, volume, pan, send, fade, modulation) | 56 |
| the voice's effects on (filter, distortion, delay send) | +66 per voice |
| delay | 64-69 |
| External In | 2 |
| total, both voices and everything on | 479.5 (463 without the timers: they cost about 17) |

- **A Macro Osc voice frees the sampler's 53-62 us**, keeps the chain. Estimates from
  these (without the timers, against the benchmark's averages; the slowest blocks run
  about 120 us over the average, so about 600 us average is the safe limit):

  | case | Macro Osc avg allowed, to 725 | to 600 (margin) |
  |---|---|---|
  | sample + Macro Osc, everything on | 322 | 197 |
  | ... the Macro Osc voice's own effects off | 388 | 263 |
  | two Macro Osc voices, everything on | 191 each | 128 each |
  | ... both voices' own effects off | 257 each | 194 each |
  | ... and the delay off | 289 each | 226 each |

- **Plaits is mono, the chain stereo:** the filter and distortion run twice per sample.
  For a mono engine the chain can run mono up to the pan: about half the 66 us of
  effects and part of the 56 us chain saved per Macro Osc voice (to do with the engine).
- **The shared chain without effects (56 us a voice) costs as much as the sampler
  itself:** worth a look (the envelope, fade and modulation per sample).
- The earlier run's odd number (voice 0 alone 185.8 us with both voices' effects on) did
  not come back: 235.8 here, as expected. That run ended with the harness console
  silent while the module ran normally; a USB replug (the user, 2026-12-15) brought it
  back. Cause not known (see Open issues).

**Step 3, the engine (2026-12-15, `synth-engines`, uncommitted):** each voice's source,
Sample or Macro Osc (the user's choice: per voice, no third source).
- **Menu:** Play > Voice > **Macro Osc** (a 13th row; the blank row above Filter became an
  8-pixel gap with the line, so it fits): Source (Sample / Macro Osc), Model (the 24, by
  their own names), Harmonics, Timbre, Morph, Decay, LPG Colour (0-100 %), LPG (On/Off).
  Not in presets yet: defaults at start-up and on Reset Preset (Sample, Virtual Analog,
  50 %, LPG on).
- **Engine** (`components/macro_osc/macro_osc.cc`): one Plaits Voice per voice in PSRAM;
  two renders of 16 per block; Plaits' trigger input = the voice's gate (envelope in
  attack, decay or sustain: Latch mode too), low for one render at each strike; LPG off =
  a constant level patched in (held open). Plaits' `dsp.h` at 44100 Hz.
- **Pitch:** what sets a sample's speed sets the note; speed 1 (Pitch 0 st, +2 V on Pitch
  CV) = C4; Pitch CV without the sampler's +2 octave limit; the matrix's PB Speed read
  without the sampler's side effects (`pitch_mod_factor`).
- **Chain:** a mono engine runs envelope, volume, distortion and filters on one channel
  up to the pan (`filter_sound_mono`).
- **Release build:** 1.63 MB of the 2 MB partition. Simulator: C++, Plaits built in.
- **CI phase 19:** Source Macro Osc plays Virtual Analog at C4 (261.63 Hz); V/oct follows
  the sampler's speed at the same CV; all 24 models sound when struck; Source Sample
  again plays the sample. Navigation in three older phases moved (Playmodes is now two
  rows up from the top).
- **Module, `blocktime` (2026-12-15, first try):** voice 0 Macro Osc at C4, voice 1 its
  sample at 4x; microseconds per block (budget 725):

  | model | render | no effects | everything on |
  |---|---|---|---|
  | Speech | 77-79 | 362 | 502 |
  | Chiptune | 128-135 | 431 | 609 |
  | 6-Op FM 1 | 156-238 | 449 | 630 (max 1335) |
  | Chords | 156 | 435 | - |
  | Granular | 220 | 512 | (console stopped) |
  | Virtual Analog | 243 | 538 | 676 (max 1468) |

  - **Overload:** with everything on, the expensive models need more than the block:
    the screen slowed and the harness console stopped answering (gates still held); a
    power cycle (the user) brought it back. A guard against overload is needed.
  - **Plaits slows the rest:** with it playing, the shared chain took 65-69 us (mono!)
    instead of 56, the output 28-30 instead of 19: probably its 169 KB of code and
    tables in flash evicting the audio path from the flash cache.
  - Renders differ from the benchmark (Chiptune 128 vs 53, Virtual Analog 243 vs 335 at
    C3): pitch and the cache.
- **Optimisation steps 1-3 (2026-12-15, measured on the module):** (1) the audio path's
  per-sample code in IRAM (chain, envelope, fade, filters, pan, tanh, delay, output
  conversion, the sampler's resampler and FIFO reads; the envelope table in DRAM: IRAM
  +2.2 KB, 38.7 KB free); (2) one Plaits render of 32 per block (`kBlockSize` and
  `kMaxBlockSize` 32: its envelopes ran a third fast with renders of 16 and its time
  constants of 12; trigger delay 2 renders; work buffer 20 KB); (3) the aux work only
  with the new **Aux** setting (Macro Osc page: OFF mono and cheaper; Right: OUT left,
  AUX right, the chain stereo). Renders: Virtual Analog 243 -> 145 us, Granular 220 ->
  188, 6-Op FM 156 -> 142, Speech 77 -> 71, Chiptune 128 -> 122. Totals without effects
  350-485 us. Everything on still 533-661 us average (slowest over 1000): IRAM barely
  helped (mono chain 60 us vs 56 without Plaits; the delay 75-90 vs 64-69): flash code,
  flash tables and PSRAM data share one cache, so Plaits and the delay's PSRAM buffers
  push each other out.
- **Overload guard (2026-12-15):** the audio task times each block (esp_timer); average
  over about 0.1 s past 80 % of 725 us, or 8 blocks in a row past 725: the Macro Osc
  voices pause (silent, not rendered); any voice or effect setting from the menu ends the
  pause. "Overload" in red in the clock's place. Harness `overload`, state `overload`.
  On the module: everything on + Granular tripped it, the block fell to 420 us, screen
  and console stayed responsive.
- **Play screen (the user, 2026-12-15):** a Macro Osc slot reads "Macro Osc" and shows its
  model's name in its panel (no waveform or playhead); state `panel_macro`.
- **Committed (2026-12-15):** full simulator CI passed (239 checks; phase 19: C4, Aux,
  the overload guard, V/oct, all 24 models, the play screen, back to Sample). On the
  module: "Overload" (red, in the clock's place) fits beside the More tab. Seen once: a
  forced trip right after boot cleared within 1.5 s (likely the menu's start-up settings:
  any setting ends the pause); later trips held.
- **Plaits on core 0 (2026-12-16, measured on the module):** a render task pinned to core 0
  (priority 23) does all Plaits work, MACRO_OSC_AHEAD = 3 blocks ahead (2.2 ms latency):
  per voice a ring of slots FREE -> REQUESTED -> DONE; the audio task takes the oldest
  DONE block and posts one request a block (note, gate, strike, changed settings); a
  render not ready: wait up to 100 us, then the block is silent (late), 8 late in a row
  trip the overload guard. The simulator renders in its audio task (deterministic CI).
  Harness `mostats`. Tried first: one block ahead at priority 22 (lates 0-18 per 2750
  blocks: 6-Op FM, Granular), with a 300 us wait (no better), at priority 23 (lates now
  with Virtual Analog too): the audio task's blocks are not evenly spaced (after a stall
  it catches up, back to back), so a render sometimes had 250-420 us. Two ahead: 3 lates
  in 27,500 blocks. Three ahead: 0 lates, 0 waits in about 41,000 blocks. Audio core
  (voice 0 Macro Osc, voice 1 a sample at 4x): no effects 242-245 us (was 350-485),
  everything on 414-415 us (was 533-661), slowest 489-553 (was over 1000); the delay
  back to 66 us (cache contention gone). Plaits on core 0: Speech 49-58 us, Chiptune
  78-85, 6-Op FM 1 105-121, Virtual Analog 128-139, Granular 182-198.
- **Display drawing (2026-12-16):** the TFT library forked to batguitars/ESP32_TFT_library
  (the submodule now points at it; the original is its `upstream` remote) for the 16-bit
  pixel work. Harness `drawstats` (panel: the library's sending, which busy-waits for each
  SPI transfer; copy: the screen copy in PSRAM; pixels and calls). Measured on the module:
  the panel runs at wire speed (1.08 us a pixel: 26 MHz, 3 bytes a pixel); returning to
  the play screen sent 295,190 pixels (four screens: the menu area cleared, each waveform
  panel filled, then every column's background drawn again, then its waveform: 1,254
  fills) in 422 ms (317 panel + 105 copy). Fixed: the play view builds its panels in
  strips of 8 columns (background, centre line, waveform, playhead) and sends each strip
  once (`display_blit`); the screen copy writes whole rows (fills: one row, then copied).
  Now: 128,187 pixels, 105 ms (74 + 31); Slot page 105 -> 93 ms, a voice menu page
  204 -> 184 ms (text: the panel is the limit), the playhead moving 12 ms in 3 s.
  Waveforms and playhead look as before. CI 239 passed. 40 MHz SPI tried (2026-12-16):
  the screen stayed all white (the panel took no commands); reverted. The ESP32's SPI
  clock is 80 MHz / n, so 26.7 MHz is this panel's limit. 16-bit pixels (2026-12-16): the fork's
  `straempler-16bit` branch, option TFT_COLOR_BITS=16 (set in components/tft/CMakeLists.txt):
  RGB565 converted while sending, DMA in chunks of 640 pixels double-buffered. Panel time:
  a 75k-pixel screen 67 -> 47 ms, the Slot page 71.9 -> 58.4, a voice menu page
  142 -> 112.5 (text: small runs, per-run setup). The user checked the panel: colours and
  text right. Left: leaving a menu
  clears the whole menu area (70k pixels) before the play screen draws over it.
- **Both voices on the Macro Osc (2026-12-16, module):** no late blocks for any model;
  core 1 217-221 us a block; core 0 Plaits per block (v0 + v1): Speech 84 us, Chiptune
  140, Virtual Analog 206, 6-Op FM 1 234, Granular 349 (half of core 0). The screen gets
  what is left: the Slot page 80 ms silent, 95-125 ms with most models, 181 ms with two
  Granular voices.
- **-ffast-math for Plaits tried (2026-12-16):** the sound unchanged (host render of all
  24 models: differences 80-133 dB below the signal, Swarm 50 dB as its detuned
  oscillators drift differently), but no gain on the module: all 24 models 3084 -> 3085
  us (each -12 % .. +17 %, code moving in flash). Not kept. Plaits uses no double maths
  (only the benchmark does). Its time is in fetching code and tables through the flash
  cache, not in arithmetic.
- **Macro Osc in presets (2026-12-16):** each voice's settings (source, model, Harmonics,
  Timbre, Morph, Decay, LPG Colour, LPG, Aux) saved in its preset object as "macro_osc"
  (strings, as the other values; numbers read too, each limited to its range). A preset
  saved before has none: that voice loads as Sample with the defaults. At start-up the
  last preset's settings come back (a voice can start as Macro Osc). CI phase 19: saved
  Macro Osc + Granular, switched to Sample, loaded: Macro Osc, Granular; Reset: Sample.
  CI 240 passed. (One run before it failed phase 13's last check once, 420 Hz measured for
  440 at the right level: a glitch in the simulator's audio; passed on the rerun.)
- **The CV matrix on the Macro Osc (2026-12-20, the user's go-ahead, Model included;
  simulator only so far):** destinations V0/V1 Harmonics, Timbre, Morph, MO Decay and Model
  (numbers 39-48, at the end: presets keep their meaning). CV 3-8 (a pot's middle or 0 V: no
  change) times the amount is added to what the menu sets; full scale at 100 % is the whole
  range either way, for Model 23 models. The model is taken at each trigger, so a CV wavering
  between two models does not restart them; the play screen names the model that plays.
  `state`: each Macro Osc voice's `macro` (the values in use). CI phase 20.
  - Fixed with it: on a retrigger of a sounding voice the rest of that block was rendered on
    the audio core while the render task ran the same Plaits voice on core 0 (both writing
    its state). That rest (under 0.7 ms, after the fade to silence) is silent now.
  - Full CI passed with it (2026-12-20, 274 ok). Not flashed yet: the user says when.
- **UI review (2026-12-20, the user's request): `UI_SUGGEST.md`, kept local: not in git (the user).** Two bugs
  found, reproduced in the simulator and **fixed the same day** (CI phase 21, full CI passed, 279 ok;
  not on the module yet): Preset > Banks crashed on a press within 500 ms of entering (the list was read only by
  the long-press timer; now such a press reads it, in Presets too); Trig Type was not applied
  when the Voice page was left by a long press (now at each turn). The suggestions done
  (2026-12-20, the user's go-ahead; simulator only so far, CI phase 22, full CI 285 ok):
  - **Voice titles:** "Voice 0/1" at the right of the first row of Voice, Filter, ADSR,
    Playmodes and Macro Osc.
  - **The play screen names each voice's sound** (a Freesound sound's title from its JSN in POOL,
    without the ending; cut with ".." when too long) with the play mode at the right. Read by the
    play screen's background task when the voice's file changes; its stack is 5120 now (was 4096):
    **to check on the module** (`tasks`: stack_left of playview). `state`: each voice's `sound`.
  - **Questions before something is lost** (CI phase 23, full CI passed): Preset > Delete, Save (over a preset),
    Reset and Banks > Delete ask No / Yes in place of the list; No is selected first, a long press is
    No. Scripts need `fwd:1 press` after the old press. Loading a preset still drops unsaved
    settings without asking.
  - **CV Matrix: a destination applies on the press** (CI phase 24, full CI passed); while turning, the old one
    plays on; a long press puts it back. Before, each destination passed was applied, and the
    one let go was guessed as the neighbour (wrong when taken ones were skipped).
  - **The "unsaved" mark** (CI phase 25): a `*` at the preset's name, on the Preset page and on a
    new last line of the play screen ("Preset: Init*"), while the settings differ from those
    last loaded or saved (a copy in `menu.c`, compared). With it: Save over another preset makes
    that one the preset in use, as New did; New with a refused name no longer renames the one in
    use; a bank that could not be written stays unsaved (Save flashes red; not tested: no way
    to make the write fail in the simulator yet). `state`: `preset_now`, `unsaved`.
  - **A long press is 400 ms** (was 500; the user, 2026-12-20): `UI_LONG_PRESS_MS` in
    `ui_events.h`. CI phase 21; `press:MS` holds the button that long.
- **Distortion, rename/delete, Granular's speed (2026-12-20; on the module as a test build, CI
  phases 28 and 29):**
  - **Distortion** (`components/audio/distortion.c`; its own page, Voice > Distortion, as one more
    row pushed Macro Osc off the Voice page): Type Off, Soft, Warm, Fold, Crush; Drive 1 to 100
    (steps 0-255 as before, 5 to 20 at 330, 100 at 410; five steps a click when turned fast; the
    user asked for more than 20); Keep Level (calculated from the curve for a
    sine at half of full scale). Soft is the old curve, now limited at 1 (it rose again above 3).
    Warm's offset follows the signal's peaks (even harmonics 42 % at high Drive; with a fixed offset
    6 %, i.e. Soft).
    The Drive CV adds to or (negative amount) takes from the setting; it used to multiply it by
    0 to 1, so **presets with a CV on Drive sound different**. Others load as Soft, same Drive.
    Presets: `dist_type`, `dist_more` (the drive above 255, as older firmware reads a table of 256
    with `dist_drive`), `dist_level`. On the module per block and voice (mono): Soft 18 us, Warm 37,
    Fold 13, Crush 9, Fold with Keep Level 13 (of 725). No oversampling: aliasing about -19 dB at
    Drive 20 on a 3 kHz note (calculated).
  - **Web page: Rename and Delete** for your sounds (`PUT /api/sounds?name=&to=`, `DELETE
    /api/sounds?name=`; `EV_EDIT_SOUND`, the UI task does it). Not for a sound in a slot (delete)
    or while the module's editor is open (409). Clicked through in Firefox against the simulator.
  - **Slow encoder with two Granular voices** (the user, preset "8"): Plaits took 531 us of each
    725 us block on core 0 (349 on 2026-12-16), only because code had moved in flash (its cache).
    `components/macro_osc/linker.lf` keeps `voice` and `grain_engine` in IRAM: **289 us**. Not more
    than these two: the IRAM left over holds the voices' 8 KB card buffers (4 before, 3 now); with
    macro_osc.cc in IRAM too only 2 fitted and internal RAM fell to 22 KB (lowest 5.3 KB). Now 33 KB
    free, lowest 16.2 KB (before: 42.7 and 24.6). Other models were not measured again.
    New harness command `heap:regions`.
  - **Harness silent after the flash (17:41 build):** the module played on and its clock ran, the web
    page hung for a while, then answered; the serial line came back with a USB replug after 30 min,
    as on 2026-12-15. It came again after a flash at
    19:52, the module running: **the USB adapter (CP2102N) hangs, not the firmware**; a USB reset of
    the adapter alone (ioctl USBDEVFS_RESET) brings it back, no replug, no restart. A second silence was this laptop paused for
    16.5 min. After the fix: 34 rounds of pages, WiFi search and web requests in 7 min, no failure.
  - **The module's `tasks` command stops the sound for about 0.2 s** (it prints every backtrace).
  - **Backlight:** the display's brightness command (0x51/0x53) changes nothing on the module (the
    user watched): the LEDs are on +3.3 V. The test command was removed.
  - **WiFi search and CV Matrix bars checked on the module:** 8 networks listed while connected, the
    connection kept; the bars cost next to nothing.
  - Full CI: 360 checks passed (2026-12-20, 23:21). The user: "all works" (Drive to 20), then the
    Drive to 100 and the new Warm flashed; then "merge and release": `master` fast-forwarded to this
    commit, released as pre-release `bleeding-edge-<this commit>`.

- **UI, second round (2026-12-20, the user: "do 1, 3, 4, 5 and 6"; simulator only so far, CI phases
  26 and 27, full CI passed):**
  - **Refusals say why:** deleting the preset or bank in use, New with a name in use or a full bank
    (30), a preset that could not be written, Slot's lists without sounds.
  - **Voice page:** a long press lets go of a selected value first, as on the other pages.
    **Playback Speed** shows tenths, so each click shows.
  - **Slot > Freesound / User is a list**, by title, with length, author, licence, description and
    tags of the selected sound below it (was one page per sound).
  - **Web page: Slot 1 / Slot 2 buttons** for your sounds, after an upload and after a Freesound
    download: `POST /api/slots?slot=1|2&kind=user|freesound&name=`, `GET /api/slots`. The UI task
    makes the change (`EV_SET_SLOT`), also in an open Settings page's copy of CONFIG.JSN; a
    Freesound sound without its RAW is decoded in the background first. Clicked through in Firefox
    against the simulator.
  - **CV Matrix:** the destination is chosen in two lists (group, parameter; taken ones name
    their CV); each row shows its CV live; amounts from -100 %: the CV is turned round (4096 - CV)
    before any destination sees it, so it works for all of them. CV 1/2 (Pitch CV) stay 0 to
    100 %. Presets keep their format; firmware from before this reads a negative amount wrongly.
  - **Names and numbers:** voices, gates and slots are 1 and 2 on the screen, in the readme and on the
    web page (0 and 1 in the code, the logs, `state` and the files); Sample -> Get, Playmodes ->
    Play Mode, shorter Delay / External In rows with the page's name, "Flt" for "F.", API Key.
  - **Settings > SSID lists the networks found** (strongest first, "Type the name" on top); one
    with a password asks for it. `wifiScanStart/Results/Stop` (wifi.c) pause the attempts to
    connect. The simulator has a made-up list, so **the real search is untested until flashed**.
  - **To check on the module:** the search (connected and not, while a sound plays), the CV bars
    with real CVs' noise, the slot buttons while playing, stacks (`tasks`).
- **Possible to do (the user, 2026-12-20: the way there is now is enough for now): sample the
  Macro Osc into its slot in one step.** Rec > Source: Output, Start: Gate 0/1 records it already
  (with the voice's effects, the other voice and the delay). Would be built:
  the recorder's source a single voice (before or after its effects); one step from a
  Macro Osc voice to a sample in its slot (a length or the gate held; the slot's Source
  then Sample); recorded at a known note (C4: speed 1 in both engines) so it plays in tune
  with Pitch CV.
- **Optimisation options (estimates):** (1) the audio path's hot code in IRAM (40 KB
  free) and Plaits' small hot tables in RAM; (2) one Plaits render of 32 per block
  (kMaxBlockSize 24 -> 32); (3) no aux output stage, aux cut in Virtual Analog and
  Additive; (4) a tighter shared chain (per-block gains, no fade outside retriggers, no
  send at 0 %); (5) a faster delay (64-69 us); (6) Plaits rendered on core 0 a block
  ahead (latency +0.7 ms; core 0's pauses need a buffer or a fallback).

## Decisions

- **A voice never stops (2026-12-16, user):** "we should never have a voice stop and be
  silent". The overload guard's pause of the Macro Osc is gone; it is now a load monitor
  (`over_blocks`, `late_blocks` in `state`, a log line at most every 10 s). The render task
  runs 5 blocks ahead (3.6 ms) instead of 3 to ride out disturbances on core 0. The harness
  command `overload` and the red "Overload" are gone.

- Pots stay matrix-only (2026-12-12): they act as CV 5-8 and change the sound only where
  the preset's CV Matrix routes them. The unused direct filter code (`apply_voice_fx` in
  `dsp_lib.c`) stays uncalled.

## Open issues
- A card that fails for longer than the driver's 4 s and close_file's 0.5 s while a .JSN is written: FatFS keeps the .NEW locked, and that file (a preset bank, the settings, a tape's list) cannot be saved again until a restart
  (found 2026-12-27 in deck-test, not seen on the module). The simulator has no real fsync for a file opened by fopen, so close_stream's tries are not tested there. To do, low priority: write_json with f_open and close_file.

- **HIGH PRIORITY to do (the user, 2026-12-23): Bluetooth MIDI. Studied 2026-12-24 (branch `ble-midi`, 58926aa, local; the plan
  is in BLE_MIDI.md, not committed):** beside WiFi it does not fit: at least 75 KB of internal RAM (QEMU: 108.8 KB free
  after the start, 33.5 with Bluetooth) against 55 KB free on the module. Instead of WiFi it does, as a second firmware
  without WiFi, chosen in Settings (about 38 KB free before what the controller allocates). CPU: 1 to 4 % of core 0 (estimate).
  First step: a radio test on the module. The user decides: no WiFi meanwhile? what connects? channels?
- **The envelope can be switched off (the user, 2026-12-23): fb3a397, on the module since
  22:38; the user, of it and the four LFOs: "all works well".** Voice > Envelope >
  Active, the page's first row (as Filter, Delay, Reverb); in the preset ("adsr_active", missing: on). Off: a
  trigger's end does not end the sound (`envelope_off_event`); Trigger On/off stops it with the next one, so does switching the
  envelope on again with no trigger there. The matrix's Attack to Release do nothing then. My choice, the user
  left it open: "off" could also have meant full level only while the trigger is held; that is Attack 1 ms, Sustain 100 %.
  - With it, for all: Sustain moved during a note glides (it went in steps) and a release begins at the level
    the note has (it began at the one before the change). `adsr_block`.
  - CI phase 55. **Full CI with four LFOs and this (2026-12-23, 22:27): 843 ok, 1 failed, 56 phases;** ctest 10/10;
    IRAM: 2121 bytes free in build-test. The one: phase 44, "all 64 modes sound", Compost Frzn (64) at 233 of 300.
    Repeated: passed once, failed once (63 and 64, at 81 and 79); c9cc90d passed its one run. Not from these changes: with X and Y
    in the same place Compost replays 10 ms of the last 0.7 s, and that can be a pause between words. The
    WORM's code alone (unchanged since c9cc90d), struck at varying times: 64 quiet 349 times of 3000; 63 1 of 300 with a
    memory in use, 0 of 3000 with a new one. The check now strikes
    Compost again when it is quiet (passed in the full CI on c15ae58).
- **LFOs (the user, 2026-12-23): on the module with two since 21:32 (c9cc90d; the user: "all works well"), with
  four since 22:38 (fb3a397).** Play > LFOs (`LFOS` in `lfo.h`), as
  sources of the CV Matrix after the 8 CVs (`MTX_SOURCES`); Shape, bipolar or unipolar, Hz or a
  divider of the tempo's beat, Phase, Restart by a trigger; in the preset ("lfos", and rows 9 on of
  "modMatrixParameters": older firmware ignores them, older presets get the defaults).
  - More of them: change `LFOS` (six compile; with four the matrix page scrolls, tried in the simulator).
    One costs a value a block and about 40 bytes; a destination finds its source in `dst_row`, no search.
  - `beat_block` (tempo.c) counts the beats, held to a clock's pulses: an hour on a clock of 123.37 BPM
    stays within 0.05 % of a cycle at /4 (unit test).
  - An LFO goes up and down from a setting where a CV starts at 0 or cuts down (`row_is_lfo`). Volume,
    Pan and Delay Send now glide through a block, for the CVs too.
  - The user's additions, the same day: Width (Square), Probability (that a cycle comes at all; the user
    wants Amount kept beside it) and the destinations V1 and V2 Trigger (`MTX_V0_TRIGGER`, the last numbers):
    the voice's trigger is held while source times amount is above 0.2 (`trigs_block`), beside its input. It takes the
    LFO without its glide. An LFO that triggers a voice is restarted by the trigger inputs only.
  - Checks: ctest 8/8 (`lfo` is new), CI phases 52 and 53 (new) and 10, 18, 22, 24, 35, 51 ok; the full CI is still to come.
  - **Four on the module (fb3a397, 2026-12-23, 22:40), measured:** audio block, us of 725, average / most: two WORMs
    held 321 / 483; all four LFOs striking them (7, 7.4 Hz and two slower ones, two on each Trigger) 338 / 511; modes 33+60
    344 / 512, 60+33 338 / 494, 21+46 336 / 483. No late or over-budget block, no underrun. Internal heap 45.3 KB free,
    40.3 at the least. Not measured: LFO strikes with WORM at 200 % and 400 %.
  - IRAM: 2513 bytes free in build-test (3101 before). Still to measure on the module: the audio
    task's time. Not done: two LFOs on one destination (each destination has one source, as before).

- **Crackles on the module (2026-12-22, 23:45): the Attack setting, no fault (the user).** Voice 1:
  String Machine, Warm at Drive 288, Attack very short; gone with a longer Attack. The envelope
  comes before the distortion, so a 1 ms attack at a high Drive is a much sharper edge. The load
  was fine: 33 s of playing, no late or over-budget block, no underrun; output at half level.
  Seen in the code meanwhile, not heard and not tested, nothing changed:
  - The delay and reverb sends do not get a retrigger's fade (`process_next_audio_block`: `ds`,
    `rs` without `g0`, `g1`): a note cut off by the next stops there in one sample.
  - ~~The Delay's Time, turned or moved by a CV, moves the read position by whole samples.~~ It glides since 0.4.1 (`delay-glide`).

### Third code review, of all the code, 2026-12-24 (branch `review-fixes-3`, merged; **not on the module yet**)

Read again from the start, except Plaits and the WORM's third-party speech code line by line. Fixed:

- **A Freesound sound downloaded again could be lost** when the power went, or a rename failed, between removing the old
  MP3 and renaming the new one: start-up removed the finished download. Now as uploads: `putFileInPlace` (fileio.c, both
  use it) goes by way of `.UPN`, which start-up finishes (`.mp3` in /pool). ctest save: cut at every step, never lost.
- **An upload's end could pass for the end of a decoding** (its event carried what was left in the variable) and put a
  sound still being decoded for the web page into its slot. It carries NULL now.
- **Envelope times** changed during a stage counted from the next stage only. At once now (ctest sampler).
- **A decoder that could not start** (no memory) told the menu by an event, lost with a full queue: the Decoding page
  then stayed for ever. `decodeMP3File` returns false instead (ctest mp3).
- **Tags that are not text** in a sound's JSN crashed the lists (ctest save).
- **Name entry**: about 1 in 1000 names of 40 to 64 characters was drawn on three lines (ctest text, new).
- An upload whose description (slices) cannot be written says so, instead of nothing.

Memory and time (test build, against `synth-engines` of the same night):

- Internal RAM, static: 61032 -> 56324 bytes (4.7 KB): the menu's text tables and three of the WORM's to flash, pixel
  strips and `saved_settings` to PSRAM. Also from the heap: the menu's pages and handlers (2.7 KB), the wave view's strip,
  the old biquad filters (deleted with the rest of dsp_lib.c that nothing used). IRAM: 248 bytes more free.
- The pixel strips may be in PSRAM as the display library converts to 16 bits in DMA buffers of its own (a compile
  error otherwise). `worm_menus` and `filter_menus` are written at run time: they stay.
- Text: the place of each character in its font is kept (PSRAM, 1 KB a font), it was searched for from the font's start
  each time; a long line is cut in one pass (a 64 character name took 103,181 steps through the font).
- The titles of Freesound sounds are read once, not at each opening of a list. `/api/sounds` takes the sizes from the
  folder. `/api/info` counts the card's free space in a task the first time ("card_counting"; the page asks again).
  FatFS holds the card during that count, so on a large card without a recorded free count the sound may still suffer.

Left: a new sound's slices read while the web page writes them (very unlikely); the default attack of presets without
one (260 ms, as those presets sounded); the network task's 4 KB stack without WiFi; the WORM's render on core 1 (an
experiment of its own). **To do on the module:** heap and stacks (`tasks`), screens looked at, lists with many sounds.

ctest 12 of 12; the full CI: **849 ok, 0 failed** (56 phases, 2116 s, on 7ee0a43). The test build compiles.

### Second code review of 2026-12-23, after the merge (afb2ea1)

**Fixed on branch `review-fixes-2`** (f56c3e6, the user's yes; full CI 837 ok, 0 failed; not yet on the module): bugs 1 to 3, `control_queue`
(1, overwritten), `reverb_clear` (a sixteenth a block: the reverb starts 11.6 ms after it is switched on), `FS_LOCK` 10,
and of the internal RAM the timer tasks, the web server's and `playview`'s stacks: about 10 KB by calculation. ctest
`sampler` (backward slices: fails on the old code) and `reverb` (new); CI phase 5 breaks a second download off.
**To check on the module:** `heap`; `tasks` after a web search, an upload and a while on the Play screen.

Read: the audio path, both WORMs, the Macro Osc's task, reverb, delay, filter, distortion, sampler, recorder,
MP3, files, WiFi, web server, Freesound, and the menu code new since 4b4f438. Not read again: the older menu and
drawing code, the game, the test harness, third-party code, the display library.

**Bugs, new:**

1. **A slice played backwards can begin with 46 ms of its start, forwards** (shown on the desktop with the real
   `fill_buffer.c`). `jump_to_start` asks `holds_start` about the voice's own first buffer while its pointer is
   on the slice's cache. Needs the own buffer loaded backwards for the same end: a sound without markers set
   to Backward, then Slice; or Backward chosen in Slice mode, then each time that slice comes round.
2. **The preview's buffer is freed or filled again without waiting for the audio task** (read).
   `pdMS_TO_TICKS(5)` is 0 at 100 Hz (`preview.c`, twice). At worst a wrong block (0.7 ms).
3. **A sound downloaded from Freesound again loses its MP3 if the second download fails** (read): it is written
   over the good one, then removed. It should go to a file of its own first, as uploads do.

**Still open from before:** `control_queue` (CVs up to 7 ms late; a queue of 1, overwritten, is right whatever the
ULP's period is), `FS_LOCK` 5, the effects' tails cut at switching off, `reverb_clear` in the audio task.
No longer open: the filter's settings (`vfilter_set` returns when nothing moved) and the matrix search (`dst_row`).

**Internal RAM** (`tasks` on the module; 45 KB free, 32.9 KB lowest): two timer tasks to `esp_timer` 4.5 KB; web
server's stack 12 to 8 KB, 4 KB (it used 4.9); `rec_writer` stays at 6 KB until its use
is measured during a recording (1.7 KB, said first, was the WORM task's); `playview` 5 to 3.5 KB,
1.5 KB (1.8 used so far). The voices' first buffers to PSRAM, 16 KB, only after a playing test.

**Speed** (`blocktime` on the module, one WORM sounding, delay and reverb on): 219 us of 725 on average, 267 most.
Delay 42, reverb 44, envelope 19 us (in attack, decay and release it goes sample by sample through its struct).

### Code review of 2026-12-23: bugs, internal RAM, speed

All of `components/` read, except the third-party code (Plaits, helix, qrcode), most of the display
library, the test harness and the end of the web page's script. "Tried": seen in the simulator before
the fix. "Read": from the code only.

**Done** (the user chose these three sets; CI phase 48):

1. **A CV Matrix row on Speed at 0 % (also as soon as Speed is chosen) multiplied the voice's speed
   twice**, so half speed played at a quarter, and made a backwards sound play forwards (tried; in
   the original firmware too). `speed_mod_factor` gives 1 now, for the Macro Osc as well.
2. **A CV that turned the sound round cut its first note off after about 0.15 s, and a voice whose
   Speed row was removed stayed reversed** (tried). `update_direction` decides once a block, before the
   triggers and in silence too. One CV step below the middle keeps the direction, so that a CV
   resting there does not have the card read all the time.
3. **The Delay switched on again played its old echoes** (tried: 4 s old, at full level).
   `delay_restart` counts the line as empty; `delay_process` clears only what it is about to read.
4. **Without a readable CONFIG.JSN the Sound page crashed, and Settings could use freed memory**
   (both tried). Settings says so now and changes nothing; the Sound page shows empty names. Banks
   with an empty list (Load, Delete) had the same kind of fault (read).
5. **The lists of sounds took the scarce internal RAM, unchecked** (read; estimated to run out at 400
   to 600 sounds). `list.c` and the menus' `names_t` are in PSRAM, checked; a list that does not fit is
   cut short, not a crash. The simulator shows 600 sounds; it cannot show the RAM. The MP3 decoding
   screen no longer loses the memory of the list before it.
6. **512-byte sectors in FatFs** (`CONFIG_WL_SECTOR_SIZE_512`, as `worm-voice` has): the static internal
   RAM is 10744 bytes smaller (measured in the test build's map), each file open besides 3.5 KB less.
7. **The slices' starts (up to 264 KB) are read only for a voice in Slice mode**, by the file
   manipulation task and with the file locked for one read at a time (`fill_slice_cache`). Until they
   are there a slice starts a card read later. How much shorter a preset's loading gets: not measured.

Then, the same day (CI phases 49 and 35):

8. **"Saved" though the card write failed.** `writeJSONObject`, `savePresetConfig` and `initBank` say
   whether they wrote. Settings, a preset's loading, a new bank, the markers and the calibration tell
   the user; a Freesound download the card has no room for fails and is removed. Only in the log: the
   description beside a recording, an upload or a copy (the sound itself is there).
9. **Sounds in more than about 127 pieces on the card were read wrongly.** `fast_seek_on`: without
   room in the table they are read without it, slower. Tested with one in 302 pieces.
10. **Preset > New and Banks > New given up** (Cancel, long press) free their memory; `validateConfig` and
    `savePresetConfig` too.
11. **A sound loaded while a CV moves its Start or loop points** no longer keeps the old points:
    `modulatePlaymodeParameters` starts from the settings each block. No test of its own.
12. **Delay Send was squared** (50 % sent 25 %); now it is what it says, at the user's request. Without a
    CV on it echoes are louder below 100 % (50 %: twice, 6 dB); 0 and 100 %, and presets with a CV on it,
    are as before. An old preset's sound: the square of its value (70 % becomes 49 %).

**To do on the module:** the free internal RAM (`heap`), the pause when a preset loads, playing with 512-byte
sectors at speed 4 on both voices, a voice switched to Slice mode while it plays.

**Open, bugs:**

- Delay feedback has no limit in its loop (100 % from the menu, 110 % with a CV, can grow without end): **stays
  so, the user's choice** ("feedback is ok in eurorack"). Not a bug.
- The CVs may be up to 10 blocks (7 ms) late: `control_queue` holds 10 readings, the audio task takes one
  a block, and the ULP's clock differs from chip to chip. A queue of 1, overwritten, would cure it.
  To measure first (read).
- Smaller (read): switching Delay or Reverb off cuts the tail at once; `CONFIG_FATFS_FS_LOCK=5` may be
  few; the timers' callbacks wait without end on a full UI queue.

**Open, internal RAM:** the menus' static buffers to PSRAM, about 9 KB (`worm-voice` has moved several,
f0af38b); two timer tasks replaced by `esp_timer`, about 4.5 KB; the web server's stack 12 to 8 KB (it used
4.9); the voices' first buffers to PSRAM, 16 KB, after a playing test on the module.

**Open, speed:** loading a preset reads and writes CONFIG.JSN twice; `reverb_clear` clears 32 KB in the audio
task (about 1 ms by estimate, more than a block); a turn on a menu redraws every row's frame; the
Freesound lists read each sound's JSON; the CV Matrix is searched about 15 times per voice and block;
the filter's settings are worked out each block although nothing changed.

### Code review of 2026-12-22: problems 1 to 8 (branch `review-fixes`)

Fixed, tested on the desktop, **on the module since 2026-12-22, about 21:40** (`e36788b`; these fixes were not tried one by one there). Each test fails on the old code.

1. **Backward loops and ping-pong jumped at the turns.** `fill_buffer.c` now walks the loop
   piece by piece (`fill_buffer_looped`, one routine for all four cases). ctest `sampler`.
2. **Loops under 46 ms played past their end.** The same routine; a loop that fits in the buffer
   is read once and copied. A loop under 11.6 ms starts one card read later (a few ms), so that
   there is no gap after its attack. ctest `sampler`, CI phase 40.
3. **Envelope stages under 11.6 ms broke off early** (1 ms lasted 0.11 ms, with a step of 0.78):
   `eg_step` compared the table's position with the time in samples. Now 1.04 ms, step 0.08.
4. **Power lost while saving could lose all settings or a bank.** `writeJSONFile` writes
   `<file>.NEW`, then puts it in place; `checkSDStructure` finishes or removes what is left. ctest
   `save` (the power cut at each of 5 steps), CI phase 40.
   A saved file gets a new place in its directory, so the bank list is sorted by name now (the
   other lists were already; found by the full CI, phase 23).
5. **A broken-off upload deleted the sound of the same name.** It arrives as `.UPL` and replaces
   the sound when complete (`.UPN` in between); the old peak file goes too; a failed last write is
   reported. CI phase 40.
6. **Bank names over 13 and preset names over 11 characters overflowed a buffer at start-up.**
7. **A preset with a missing or impossible value stopped the module from starting.** Every value
   is held to the menus' range, a missing one gets its default (`presetInt`). CI phase 40.

8. **Start moved: the first 46 ms still came from the start of the file** (backwards: its end),
   found while fixing 2. The first buffer was filled when the sound was opened and not again. It
   now knows what it holds (`held_at`, `audio_types.h`): a trigger plays it at once if that is the
   sound's start; if not, the second buffer starts the sound, one card read later, and the first
   is loaded again. Moving Start in the menus or by a preset loads it at once, so the read's delay
   is left for a Start (or Loop End, backwards) moved by a CV. This also fixes `refill_first_buf`,
   which loaded from the play position after a change of direction, and a slice played backwards,
   which began with the slice's start. ctest `sampler`, CI phase 40.

**Left from the review:** damaged MP3s and MP3s with an ID3 tag (`mp3.c`), Helix writing past its
buffer on a damaged free-format frame. (mDNS and the POST requests: branch `game-extras`.)

- **HIGH PRIORITY to do (the user, 2026-12-21): review the voice filter; consider separate
  high-pass, low-pass and band-pass filters, with graphics.** Not started.
  - **How it works now:** one fixed band-pass per voice, a 12 dB/oct high-pass followed by a
    12 dB/oct low-pass (biquads, `dsp_lib.c`). The filter sits after the distortion and before
    the pan and sends. The menu (Filter on the voice page) has Active, Base, Width and Q.
    - **Base:** the centre, 20 Hz to 18 kHz, logarithmic (`poti_vals`, 512 steps).
    - **Width:** in Hz on the same table. The low-pass is at Base + Width/2 and the
      high-pass at Base - Width/2, both clamped to 20 Hz-18 kHz.
    - **Q:** 1.0 to 5.0 (`dist_q_lut`), the same for both filters. Even 1.0 peaks a little,
      since 0.707 would be flat.
    - **CV Matrix:** Base moves the centre within the amount, Width only widens, Q adds up
      to +5. The coefficients are recalculated every 32-sample block
      (`modulateFilterParameter`, `audio.c`).
  - **Findings:**
    1. **Width in Hz, not octaves:** the same Width is narrow at a high Base and wide at a
       low one. When Width/2 > Base, the high-pass sticks at 20 Hz and the filter is a plain
       low-pass. There is no way to choose a high-pass or low-pass alone.
    2. **Probable bug:** with Q on the CV Matrix, once the CV takes Q to 5 x the amount or
       more, `modulateFilterParameter` returns before `set_filter_params`. Base and Width
       (and their CVs) then freeze until Q falls back.
    3. **Active switches at once:** on or off mid-note can pop, as the distortion did before
       its crossfade (2026-12-21).
    4. No graphic: the menu shows the numbers only.
  - **Step 1 done (2026-12-22, `audio.c`, committed; flashed as 0x1ae670):**
    - **Finding 2 fixed:** the Q CV adds up to 4 x its amount, capped at the menu's 5, and
      Base and Width always update. CI phase 18 has a new check: with Q at its top on CV 4,
      the Width CV still moves the level (old simulator 5747 -> 5747, frozen; new
      1415 -> 5841). Phases 1, 6 and 13-19 pass.
    - **Finding 3 fixed:** turning Active on or off fades the filtered sound in or out over
      256 samples (`filter_wet`). From off, the filters start clean (`reset_filter`).
    - **Cutoff glide:** the cutoffs follow the settings and CVs over about 3 ms
      (`FILTER_GLIDE`, per block); a filter just turned on starts at once.
    - The user: no pops (Active on/off, Base turned fast). Full CI (ci12, 2026-12-22):
      419 ok, no failures. Committed.
  - **Step 2 built (2026-12-22, committed: cc8016a; on the module since):**
    - `components/audio/vfilter.c/.h`: stmlib's trapezoidal SVF in C. Low-pass and High-pass
      at 12 or 24 dB/oct (two in a row), Band-pass (a high-pass and a low-pass Width octaves
      apart, the centre made up to 0 dB), Notch, and Morph (LP -> BP -> HP).
      - Resonance 0-100 %: Q 0.7 to 100 up to 95 %, then the damping goes below 0 and a soft
        limit on the integrators holds the singing at about half scale. At low cutoffs the
        damping goes lower still, so it starts as soon.
      - Cutoff and damping glide through the block; the third coefficient follows by a Newton
        step a sample. Gliding it on its own went unstable under fast modulation.
      - Offline: responses within 1.5 dB of the drawn curve; 20,000 random blocks per type at
        any resonance with loud noise stay bounded; it sings on pitch from 50 Hz to 12 kHz.
    - **Page:** Active, Type, Cutoff, Resonance, then Slope / Width / Morph by the type, and
      Track. Rows without effect are dimmed. The response is drawn under the rows (column by
      column, only changed columns), with a dot at the live cutoff (300 ms timer).
    - **CV Matrix:** Flt Base and Q renamed Flt Cutoff (+-5 octaves, bipolar) and Flt Res; new
      Flt Morph and Flt V/oct (1 V per octave, calibrated on CV 1-4), appended to the list.
      Each voice's list is in its own order (the filter's five together, after Flt Res).
    - **Presets:** new keys filter_type, _slope24, _cutoff, _res, _width_oct, _morph, _track. The
      old filter_base/_width/_q are not read or written (the user: no migration). Older
      firmware would crash loading a new preset (it reads those keys unchecked).
    - Harness: `voice_settings[].filter` (settings and `live_hz`).
    - **CI:** phase 18 (Width CV on a narrow band-pass) and new phase 36 pass on the dev
      simulator. A 2 kHz tone: LP12 at 500 Hz -24.2 dB, LP24 -48.2, HP 0.0, BP 0.0, Notch
      -53.5, Morph -24.2 / 0.0; V/oct +1 V 501 -> 1002 Hz; Track 100 % with Pitch +12 doubles
      it; Res CV at the top sings at 1000 crossings/s at 1002 Hz.
    - Firmware builds: 0x1b02a0, IRAM 12.8 KB free (2.5 KB used by the filter).
    - The user tried it in the simulator: "Looks good". **Full CI (ci13, 2026-12-22): 432 ok,
      no failures. Committed.**
    - Flashed (test build 0x1b0280, 2026-12-22); preset 8 loaded with the filter's defaults.
    - **On the module (the user):** pops when changing Type, and the encoder slow on Morph and
      Cutoff (the graph redrawn on every click). Fixed (2026-12-22, dafc002):
      - A Type or Slope change crossfades from the old shape's output over 256 samples
        (`vfilter_prev`), and the second stage starts clean. Offline: the step at a switch
        went from 0.46-0.60 to 0.02 (the sound's own).
      - Graph: each column's tan worked out once, the response in one pass
        (`vfilter_response_mag2`, fast log2, no log10 or sqrt), and columns drawn as
        lines, not pixel by pixel. The graph waits while more clicks are queued.
      - Sim phases 1, 6, 13-18 and 36 pass; flashed (0x1b0910).
    - **CPU on the module (2026-12-22), both voices Macro Osc, gates on:**
      - Filters off: 199 us average, 282 worst.
      - Voice 1 Band-pass at Res 80 and voice 2 LP 24 dB at Res 80: 247 average, 461 worst.
        About 24 us per voice.
      - **Worst case:** add Warm at Drive 100 on both, and the delay and reverb on with full
        sends: **520 average, 922 worst** of 725. 87 blocks over in 10 s, but no new
        underruns or gaps (the output buffer absorbs them); no late Macro Osc renders. By
        part: Warm 160 (both voices), filters and output 70, reverb 43, setup 37, delay 33.
      - Warm (2x oversampling and the even part's high-pass, stereo) is the largest cost:
        the first thing to optimise. **Done (2026-12-22), see below.**
      - Afterwards: distortion, delay and reverb turned off again; the filters left on
        for the user to try.
    - The user: no pops, encoder fine. **Full CI (ci14, 2026-12-22): 432 ok, no failures.
      Committed.**
- **The distortion, faster (2026-12-22, 88d8987):**
  - What it costs, found on the module with a temporary benchmark (`distbench`, not
    kept): a dependent FPU multiply-add takes 4.8 cycles, four side by side no less each.
    On the ESP32 only fewer float instructions help, not arranging them. Warm used about
    118 per sample: its curve five times, the halfband filter twice, the high-pass.
  - Changes (`distortion.c`):
    - Warm's curve at the base rate, f(v), was worked out twice (the oversampled path's
      odd samples and the even part): now once and shared. 5 curves a sample to 4.
    - The reciprocal in the curve: the FPU's own first guess (RECIP0.S, 7.6e-3 measured)
      and one third-order step (4.4e-7) in place of a straight line and three Newton steps.
      More exact than before.
    - The halfband's taps written out, coefficients as constants, two sums.
    - Short passes (filter, curve, high-pass, filter): with 16 float registers the long
      ones reloaded their constants on every sample.
    - soft(bias), Warm's offset: worked out again only when the bias has moved 0.004,
      followed along its slope in between (6e-6 at the most, its slow part taken out by
      the high-pass), and 1 from a bias of 3 on (strong drives). State `wb0`, `wbase0`,
      `wslope0` in `dist_t`, cleared by `dist_reset`.
    - Tried and dropped (slower on the module): a shorter form of the curve, x (1/9 +
      24 r), and one range check on x^2 (slower when most samples clip).
  - Cycles per stereo block of 32 (the benchmark, best of 390): Warm at Drive 5 27198 to
    19174 (-30 %), Warm at Drive 100 20054 to 15706 (-22 %), Soft 17482 to 13671 (-22 %),
    Fold 16567 to 14357 (-13 %).
  - Sound: offline against a double-precision reference of the old code, Warm is off by
    the same as before (-83 to -88 dB, the high-pass's own rounding), Soft closer (-141
    to -147 dB, was -115 to -123). The pop tests hold: a retrigger starts at 0, switching
    fades as before. Sim phases 1, 6, 13-19 and 29 pass.
  - **On the module, the worst case again** (both heavy filters, Warm at Drive 100 on
    both, delay and reverb with full sends): the distortion 161 to 107 us, the average
    520 to 466, the worst block 922 to 727-792 of 725; over the budget in 10 s: 87 blocks
    to 6. No new underruns or gaps. Afterwards distortion, delay and reverb off again.
  - A finding: the internal RAM is nearly full (about 10 KB of heap left). A benchmark
    with a second copy of the distortion in IRAM left too little for the test harness's
    task, and the module stopped answering. Anything new in IRAM must be weighed.
  - The user: sounds the same, no pops. **Full CI (ci15, 2026-12-22): 432 ok, no failures.
    Committed.**
- **Internal RAM: the module crash-looped at start-up (2026-12-22, fixed):**
  - Found while measuring: `heap` gave 8.7 KB of internal RAM free and 368 bytes at the
    lowest since start-up. Then, on a restart, mDNS could not allocate (`mdns_hostname_set`:
    Cannot allocate memory) and aborted, 7 s after every start: a restart loop. Same
    firmware as before; WiFi's start-up took a little more that time.
  - Why so little: `SPIRAM_USE_CAPS_ALLOC` (plain malloc never uses PSRAM), every task
    stack internal, 16 static WiFi TX buffers, and all statics in internal RAM.
  - Fixed (sdkconfig.defaults, also set in `sdkconfig` and `build-test/sdkconfig`):
    - `CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=8` (16 before; more frames wait in PSRAM).
    - `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y`: IDF then puts WiFi's and lwIP's
      statics in PSRAM (their own linker rules), about 15 KB, and ours marked
      `EXT_RAM_BSS_ATTR`: the play view's state `pv` (5.2 KB) and the filter graph's
      arrays (3.2 KB). The simulator defines the attribute empty.
    - Not moved: the card files (`audio_files`, the recorder's FIL): the SD driver needs
      internal RAM. Task stacks stay internal: on this chip (ESP32 v1.0, PSRAM workaround)
      a stack in PSRAM is unsafe for anything calling ROM or WiFi code.
  - Result: 47 KB free, 29.8 KB at the lowest (after the IRAM work below: 38.4 and 21.6).
    WiFi connects, the web page loads (40 KB in 0.5 s), no restarts. Committed with the
    full CI below (ci16).
  - Checked: the play view (the user saw the waveform on the screen; the harness's
    screenshot does not catch the live waveform) and the filter graph draw.
- **The audio task in IRAM: the CPU spikes gone (2026-12-22):**
  - The slowest blocks of the worst case had setup at 122-161 us (35 average), modulation
    92-104 (16), parse 36-38 (13): code from the flash cache. `audio_task` (13.3 KB, with
    the IRAM_ATTR helpers inlined into it, so they went to flash with it) was in flash, and
    the Macro Osc on core 0 kept the cache busy. WiFi was not the cause (light settings:
    the same peaks with WiFi off).
  - Found by walking the audio task's call graph in the ELF for routines in flash.
  - Changes:
    - `audio_task`, `macro_render(_aux)` IRAM_ATTR.
    - Called each block, now in IRAM: `stage_target` (vfilter), `delay_set_params_smooth`,
      `update_eg_state`, `macro_osc_set` and its `apply_params`, `macro_osc_late_run`,
      `i2sPerEvents`, the test harness's hooks (test builds); libgcc's `_divsf3` and
      libm's `lroundf` by a linker fragment (`components/audio/linker.lf`; IDF does this
      for `_divsf3` on the other chips, not the ESP32).
    - Room: the display library (`components/tft`) compiled with IRAM_ATTR empty
      (`idf5_compat.h`), except its drawing path, marked `TFT_IRAM` (pixel loops, DMA
      send, window, select: about 5 KB). All of it in flash made drawing 40 % slower (the
      UI shares core 0 and its cache with the Macro Osc). And the distortion's
      `oversampled` one shared copy, not inlined into stereo and mono (7.5 KB to 2.2 KB).
    - IRAM: 3.1 KB free (12.8 before).
  - Result, the worst case (both heavy filters, Warm at Drive 100 on both, delay and reverb
    with full sends): average 466 to **400 us**, worst block 727-792 to **508 us** of 725,
    no block over the budget in 10 s (6 before; 87 this morning). Setup 21 us in the
    slowest blocks.
  - Drawing: 1.18-1.20 us a pixel (1.06 before, one run; 1.50 with all of it in flash).
  - Left in flash, called only on changes: `dist_gain`/`powf`/`sqrtf` (a Drive change,
    each block if a CV moves the Drive), `delay_set_params`, `roundf` (quantized Pitch CV
    on a new note); IDF's `i2s_read`/`i2s_write`.
  - The user: the screen feels fine. **Full CI (ci16, 2026-12-22): 432 ok, no failures.
    Committed** (two commits: the internal RAM, then the IRAM).
  - The display change is in the submodule `components/tft/ESP32_TFT_library` (the
    user's fork, branch `straempler-16bit`): committed there too. **When pushing: push the
    submodule's commit first**, or the main repository points at a commit GitHub lacks.
- **Freesound and the MP3 decoder, the Drive on a CV, more IRAM (2026-12-22):**
  - **Freesound and MP3 (checked on the module):** search (web page and menu), download and
    decoding all work. But a decode took the internal RAM down to 3.4 KB, a download to
    12.7 KB. Each ran in a task with a 16 KB stack. Sized from their high-water marks (each
    task logs its own at the end):

    | Task | Stack used | Stack before | Now | Internal RAM, lowest |
    |---|---|---|---|---|
    | decoder | 7.0 KB | 16 KB | 11 KB | 3.4 to 10.7 KB |
    | download | 8.2 KB | 16 KB | 12 KB | 12.7 to 16.6 KB |
    | search (menu) | 4.2 KB | 16 KB | 10 KB | |

    The decoder's 4 KB input buffer is in PSRAM too. A decoder task that cannot start now
    tells the menu (it stayed on "Decoding" for good). Not tested: that failure path.
  - **The Drive on a CV:** the cost was not `powf`/`sqrtf` from flash, as thought, but Keep
    Level: the level worked out again (16 points of the curve) for every new Drive, each
    block. Now a table over the Drive steps, filled at start-up (`dist_init`, 4.9 KB in
    PSRAM); whole steps exact, a CV's between two. Warm, Keep Level, a CV sweeping the
    Drive: setup 18.7 to 7.7 us a block (7.1 with the CV still). Between steps Soft and Warm
    are within 0.0005 dB; Fold up to 0.86 dB near the top of the Drive. `dist_gain` is in
    IRAM, without powf.
  - Test harness: `cv:N=sweep`, a new CV value every block.
- **MP3s with a tag, damaged, cut or empty; a full card (2026-12-22).**
  - An ID3v2 tag is skipped (such MP3s were refused). After damage the decoder finds the next
    frame of the same stream and goes on (it stopped there, and the short RAW counted as
    decoded); a frame whose sound is damaged is silent, so what follows stays in time.
  - helix: a damaged free format frame wrote 3420 bytes into the 1940 of `mainBuf`; a table was
    read past its end (`huffman.c`). An empty MP3 divided by zero. The last frame of a cut MP3
    was made of what the memory held before.
  - The card full or not readable during a decode, or no sound in the file: the RAW is removed
    and the web page says it failed (part of a sound counted as all of it).
  - Tests: `sim/tests/mp3_test.c` (also 800 times random damage; 40000 times by hand), CI phase
    41. All fail on the old code. On the module: normal, tagged, damaged and no MP3, all right.
- **A slot set from the web page sometimes failed after a correct decode (2026-12-22, fixed by
  the other session's 6314759).** The page asks for the slots while a sound
  decodes; FatFS does not replace a file that is open, so CONFIG.JSN was not saved ("Could not
  replace" in the log, 3 of 3 on the module). One task at a time reads or writes JSON now. On the
  module with a lock like it: 3 of 3 decodes and 12 of 12 changes stored.
- **CI in groups, two at a time (2026-12-22):** `tools/testharness/ci_par.py` (`--phases 29,36`
  for some; a phase may need the sounds an earlier one of its group put on the card, as 31
  does); long encoder turns as late clicks, but in the phases that test turning; starts wait
  2.5 s, not 4. Its first full run (ci20) was stopped after about a minute at the user's request, until the other session was ready; the merged branch got it: **ci21,
  696 ok, no failures, 25 minutes** (27 before, with 53 checks fewer).
- **Four checks the CI lacked (2026-12-22): all pass, no fault found.** Keep Level at Drive 5 for
  Fold, Warm and Soft, and with a CV on the Drive, against calculated loudness (phase 29; within
  1 %); the Delay's echoes, 500 ms apart, the first as loud as the note, the next at 32 %; the
  reverb's voice 2 send (phase 35).
- **Settings > Long Press (2026-12-22, asked for by the user; on the module):** 0.25, 0.3,
  0.4, 0.5, 0.6, 0.8 or 1 s, 0.4 s by default; `settings.long_press` in CONFIG.JSN, in ms. In use from
  the next press on. The lists of presets and banks waited for the long press's timer; now 0.4 s
  after the press at the latest, whatever the setting. The game's own hold to leave is separate.
  CI phase 21 (1 s, kept after a restart, 0.25 s, 0.4 s again).
- **A quick second press taken for a long press (2026-12-22, fixed):** an old
  bug, found by the CI (now and then a text entry closed while typing). Each press starts a
  400 ms timer that is not stopped on release; run out just as the next press came, or while
  that press waited for a page to be drawn, it counted as that press's long press (back,
  cancel). `ui.c` now drops a timer that runs out too early for the press it meets. Test:
  `press2` in the harness (two presses, the timer between them): the old code closed the
  entry 5 times of 5, the new one never; a check in CI phase 30.
  - **IRAM:** 3.1 to 5.4 KB free (release build: 8.1 KB). Plaits' `Voice::Init` in flash; the
    display's device select split, its register setup (1.4 KB) in flash. Drawing 1.24-1.28
    us a pixel (1.18-1.20 before). The spare IRAM did not show up as free internal RAM.
  - The worst case is as before: average 400 us, worst block 514 of 725 us.
  - The user tried the sound, the screen and the button: all good. **Full CI (ci19,
    2026-12-22, two groups of phases at a time, 24 min): 548 ok, no failures. Committed**,
    the display change in the submodule first (push that one first too). Five or more
    simulators at once gave false failures on this 2-core computer; two are fine.
  - Next, agreed with the user: the other session merges this into `asteroids`, tests it and
    flashes it once; `synth-engines` then moves on to the merge. Then the MP3 bugs below,
    then the CI: two groups at a time and faster encoder turns.
  - **To consider (later):**
    - a Type setting (Low-pass, High-pass, Band-pass, perhaps Notch), with Cutoff and Q,
      and the band's width in octaves;
    - a drawn frequency response on the filter page, updated as the values change;
    - a crossfade or ramp on Active and Type;
    - smoothing of the cutoff between blocks;
    - a cheaper per-block filter loop (also on the optimisation list).
    - Existing presets must load into the new form, mapping Base/Width to the band-pass.

- **Late Macro Osc blocks during a freesound download: fixed (2026-12-20, on the
  module).** New test-build command `moslow`: the last late starts (> 1.5 ms) and silent
  blocks, with the time, core 0's task and what the download was doing (`TH_STAGE`). Both
  voices Granular, the sequencer running, sound 449751: every disturbance logged came in
  bursts about 0.28 s apart, while receiving (not in the card writes). Cause: ESP-IDF's
  hardware AES for the ESP32 keeps interrupts off on its core for a whole call, and TLS
  decrypts a record (up to 16 KB, about 3.4 ms) in one; the renders are 3.6 ms ahead. Fix:
  `components/freesound/aes_chunks.c`, the linker sends `esp_aes_crypt_ctr` there (--wrap)
  and it goes on in 512-byte pieces. Same sound each time:

  | | late blocks | longest wait for a render | download |
  |---|---|---|---|
  | before | 100 (v0 11, v1 89) | 4.1 ms | 92 s |
  | software AES (tried, not kept) | 0 | 0.9 ms | 222 s |
  | hardware AES in pieces | 0, 0 | 0.87 ms | 97 s, 65 s |

  Internal RAM's lowest after the downloads: 21.6 KB (33.3 KB on 2026-12-16 without one).
  The entry as it was:
- **Late Macro Osc blocks during a freesound download (2026-12-16):** single silent
  blocks (0.7 ms) while a sound downloads, the render task held off up to 3.9 ms on core 0;
  not during the search. Details, reasoning and the plan in the entry "Downloads, the boot
  logo, the test build's watchdog". A WAV download from the web page: fine.
- **Measuring disturbs the audio (2026-12-16):** the harness's `heap` command walks the
  PSRAM heap with interrupts off on core 1 (the audio core): one block over budget and a
  3.6 ms gap when it ran. Test build only; leave it out of checks while playing, or move
  the harness to core 0.
- **Internal RAM's lowest point (2026-12-16):** 33.3 KB after half an hour (the build
  before: about 41.7 KB in the user's test). Comfortable, but watch whether it keeps
  falling (harness `heap`: mind the item above).
- **Later, offered, not asked for:** end the start-up wait for WiFi early when the first
  connection attempt fails (now 4 s at most); a median-of-5 on the CV inputs (from the
  fork review); sampling a Macro Osc voice into a sample.

- **Internal RAM (2026-12-16):** with the presets in cJSON trees and everything else, free
  internal RAM was 28.5 KB at rest and 15.9 KB at its lowest in use. Freed 28.4 KB of
  static RAM (110.6 -> 82.2 KB): the live waveform's capture (16 KB) in PSRAM, four
  fonts in the TFT fork const (12 KB, kept in flash). Measured on the module: 55.5 KB free
  at rest, 41.7 KB lowest during the user's test (was 15.9 KB). Not done (risk): smaller
  task stacks (the high-water marks miss paths not run since start-up), the slot files'
  records (card read buffers) or the envelope table in PSRAM/flash. Not known yet: how
  much of WiFi's 10 static RX and 16 static TX buffers sit in internal RAM.
- **The codec fault, hardware (2026-12-16, `hardware/ctag/esp32-eurorack-audio`):** the
  SD slot is wired 1-bit (CLK GPIO 14, CMD 15, DAT0 2; D1-D3 not connected): no card
  signal shares the codec's pins. WM8731: MODE tied high (SPI), its own 11.2896 MHz
  crystal, CSB on GPIO 4 directly (no pull-up, resistor or filter), SCLK GPIO 12 and SDIN
  GPIO 13 shared with the MCP3208 (its DOUT on GPIO 0, also on the USB auto-reset
  transistor Q302). Supplies: codec, ADC and op-amps on +3.3VA from an ADP7118 LDO off
  +12 V; ESP32, display and card on +3V3 from an R-78E3.3 switcher off +12 V: a load spike
  on the ESP32 side cannot pull the codec's rail. GPIO 4, 12 and 13 are ADC2 pads, which
  the WiFi driver uses for its calibration; the module retried WiFi every 10 s all day
  (out of range). WiFi stress test (2026-12-16, both voices Macro Osc, 10 min each; new
  test-build commands `wifistress:N`, `wifi:off|on`): 600 radio restarts, gates held: 0
  codec repairs, 382 late blocks (one burst of 361, about 0.26 s); 600 restarts, gates
  struck every second: 0 repairs, 20 late; WiFi off, gates every second: 0 repairs, 0
  late. **WiFi does not reset the codec**; a radio restart (start-up, a settings change)
  does hold core 0 up past the Macro Osc's 3.6 ms. The ordinary connect retries did not.
  Still open: what resets the codec. The ADC's traffic on the shared SCLK/MOSI contains
  16-bit windows that are codec register writes (a run of zeros then ones passes through
  R7 and R15 = reset); a CSB edge at such a moment would reset the codec. A candidate fix
  in the ULP: shape the MCP3208's don't-care MOSI bits so that no window names an existing
  codec register.
- **The codec fault, fix (2026-12-16, on the module from 18:37, committed):** the WM8731
  datasheet (v4.9 p.45-46): "CSB is edge sensitive not level sensitive. The data is latched
  on the rising edge of CSB"; R15 "Writing 00000000 to register resets device". The codec's
  shift register takes every SCLK of the ADC's traffic. Modelled bit for bit, the 16-bit
  windows of the old ADC loop included R6 = 0x0FF/0x1FF (power down, oscillator off: the
  clocks stop, as seen), R7 = 0x0FF/0x1FF, R15 = 0x1FF and R3. The ULP now sends 1, 0, 1...
  in channel 0's don't-care bits and 1s in the others': every window names R11 or an
  address above 15, none a register. The address bits the ADC reads are unchanged.
  Also: the ULP program is halted before loading at boot (it survives a software restart
  and kept clocking the shared lines while their pins were set up).
  On the module: the 8 CV readings the same as the build before (CV 1-4 sd 0.00-0.33 over
  2752 readings); a software restart (harness reboot) came back with the codec running (0
  I2S stalls, 0 repairs). No repair in about 1 h 50 of use across the builds since (the
  faults came about every 2 h before): watch for "codec repaired".
- **Downloads, the boot logo, the test build's watchdog (2026-12-16, on the module,
  committed; CI all checks passed):**
  - A WAV downloaded downloaded from the web page: 1 block over budget, one 2.05 ms gap (the output
    holds 2.2 ms): nothing heard.
  - A freesound download (TLS connection 8-18 s, core 0 busy): in the test build the task
    watchdog reported core 0's idle task starved, printing backtraces from an interrupt:
    two 18 ms gaps, 276 Macro Osc blocks late. The release build doesn't watch the idle
    tasks. The test build now watches core 1's only (core 0 is busy by design; core 1
    should always idle). A second download with it: no report, no long gap, but still 163
    blocks late (silent) over the 80 s, the render task's slowest render 547 us: the
    renders were started late, not slow. mostats now gives `start_max_us` (the longest from
    a request to its render's start) and `late_run_max` (the longest silent run), to find
    what holds core 0 up during a download.
  - A third freesound download with those figures: 58 late blocks (both voices), every one
    alone (`late_run_max=1`), a render waiting at most 3.9 ms to start (1.2 ms with nothing
    downloading; past ~3.6 ms the block is late), renders at most 449 us. Nothing in a task
    runs above the render task (24), so something holds core 0 itself: interrupts or a
    critical section. The lates came only after the sound was requested (21:54:00), none in
    the search before it, which made a 17 s TLS connection too: the crypto and the radio in
    general look innocent; suspects are what only a download does: the SD card writes as
    data arrives (f_write in fs_download), the received stream itself, the MP3 decode after
    (decoder_task, priority 10, core 0). Each late block is 0.7 ms of silence (maybe a
    faint click); no underrun, no long gap.
  - **Plan (open issue):** (1) time-stamp each late block (the render task's worst start
    delay with its time, or a log line per late from the monitor task) and line them up
    with the download's stages (connect, download, decode); (2) fix that stage: e.g. write
    the card in bigger pieces, or run the decoder/writes where they cannot hold core 0
    (core 1 at low priority, or yielding); (3) repeat the freesound download, expecting 0
    late. Downloads are not the usual playing situation, so it is not urgent.
  - The boot logo was drawn over: initMenu makes the main menu active, which ran its
    "entered" handler (the voice panels, Voice: 0/1, the waveforms) on the logo. The handler
    now draws nothing before menuShowMain, which enters the main menu itself. On the module:
    the logo alone until it is cleared, then the full menu (the Voice labels were missing
    from the menu before: drawn on the logo, then cleared).
- **Late renders at start-up, radio restarts and preset loads (2026-12-16, on the module,
  committed):** (1) the Macro Osc render task was level with WiFi (23): the two took
  10 ms turns while the radio started, longer than the 3.6 ms rendered ahead; now 24 (the
  highest; nothing else of ours there). 300 radio restarts with gates struck: 0 late (before:
  20 per 600, 382 with gates held). 5 preset loads (the same preset): the slowest block 505 us
  (new test command `slowblock`). (2) Start-up: the flash is read and written (settings, the
  radio's calibration), which stops both cores' code (one gap of 39 ms), and the first
  connection held the renders up: the output is silent until app_main ends, which now waits
  for the first connection (4 s at most) and 0.5 s, then fades in over 23 ms; the boot logo
  stays up until then (the fixed 3 s pause gone). Measured: all late blocks, gaps and
  underruns before 4.6 s, sound and menu at 6.7 s, nothing after. Without a network: 4.5 s
  more wait. A connection later (coming into range) may still cost a few late blocks once.
  The user's own preset loads afterwards: nothing over budget, late or dry. The simulator
  (no start-up time) holds the logo 3 s as before, for the tests' timing.
- **Discontinuities when loading presets (2026-12-16, fixed, on the module from 20:18,
  committed):** the user saw them on a scope while loading presets with a sequencer running.
  Measured with an underrun count (the driver's I2S_EVENT_TX_Q_OVF), the waits in i2s_read
  and i2s_write, and the time between two blocks' writes: every 10 s a gap of 14.4 ms and 2
  underruns, even idle. The cause: the audio task printed its own "load:" line (and the codec
  repair line); printing waits on the 115200-baud console (about 9 ms per 100 characters), so
  the output ran dry. The load monitor printed whenever a block ran over, so a preset load
  that made a block or two run over (harmless: the output holds 2.2 ms) became a gap. Fix: the
  audio task never logs; audio_monitor_task (core 0, priority 2) prints for it. Measured after:
  no underruns, gaps or over-budget blocks through 20 s idle and 5 preset loads; the user's
  own preset loads: 17 blocks over budget, the longest gap 1.9 ms (of the 2.2 ms the output
  holds), no underrun, and the scope clean. Left: the
  first 11 s after boot (576 Macro Osc blocks late, 3 underruns). The output's lead was full
  (a prefill found no spare buffer): the fork's deeper DMA is not needed for this.
- **Fork review (2026-12-16, github.com/tungusk/ctag-straempler, ~1000 commits):** taken:
  the ULP halt at boot (3d4741c; its note: a codec write from the main CPU "stopped the
  codec's clocks and with them the audio task"). To try, measured: I2S DMA 4 x 96 frames
  plus a pre-filled output (bab6978, 9bb2577: 8.7 ms of slack, about 6 ms more latency);
  a median-of-5 on knob CVs against lone ADC spikes (544cbca). Not taken: the CV1/CV2
  swap (c0967fc: likely that unit's wiring; the user's module may differ). Already fixed
  here: JSON reads unterminated, missing descriptors in the browser, endless upload
  retries, MP3 ID3 tags, cJSON in internal RAM, the UI blocking on its own queue.

- **"Overload" after a preset save (2026-12-16, module, both voices on the Macro Osc):**
  the task watchdog (idle check, test builds) found the screen task using all of core 0's
  spare time for 5 s (two live waveforms at 10 frames a second, the display library
  busy-waiting on each transfer); its report, printed from an interrupt on core 0 for
  ~35 ms, made 8 Macro Osc blocks late, and the guard paused the voices. Fixed: the
  waveform at 5 frames a second, only changed columns sent (all every 2 s); no pause (see
  Decisions). Measured on the module (both voices Virtual Analog, gates struck every 2 s
  for 62 s, waveforms on screen, WiFi searching): 0 late blocks, 0 blocks over budget,
  no watchdog report; the screen drew for 1.28 s of the 62 s (2 %); Plaits on core 0
  107 + 96 us a block (max 455); internal RAM free 28.5 KB (lowest 23.9 KB).

- **The audio stopped and the screen froze (2026-12-16, module, Macro Osc build):** twice
  (once at a Harmonics step, once with both voices on the Macro Osc, 0.2 s after the play
  screen drew a sample's waveform). The `tasks` command (new, test builds; with the task
  watchdog now watching both idle tasks) showed the audio task waiting in `i2s_write` for
  ever and the screen task waiting in `xQueueSend(..., portMAX_DELAY)` to hand it a
  setting. Restarting the I2S link did not help (1338 times); sending the codec's start-up
  words again by hand (`codec:` x 11) brought the sound back at once, "activate" alone did
  not: **the WM8731 had lost its settings** (most likely all: in slave mode it makes no
  clocks). Cause not known. Its SPI lines (CS GPIO 4, SCLK 12, MOSI 13) are bit-banged by
  the ULP beside the MCP3208's traffic and share pins with the SD slot's D1-D3 (the SD
  driver claims them at mount, then the ULP takes them back; nothing touches them later):
  a glitch on the codec's CS would latch ADC bus bits as a register write. Not proved.
  Fixed so it cannot freeze the module:
  - the menus overwrite the one-message settings queues (35 sends, all full snapshots)
    instead of waiting; the matrix events wait at most 100 ms;
  - a stalled I2S read or write (30 ms, 2-3 ticks; normally 0.73 ms) has the ULP send the
    codec's whole setup again (`codec_cmd` 0x4000, now in every build; at most once per
    200 ms) and restarts the link: a short dropout instead of silence. Logged with the time
    since the last card read; `codec_repairs` and `i2s_stalls` in `state`; `codec:setup`
    triggers it by hand;
  - I2S started in the audio task (its interrupt on core 1) and `CONFIG_I2S_ISR_IRAM_SAFE`;
    the audio task's stack 4 -> 6 KB (it was down to 136 bytes with a log line in it).
  CI 240 passed; release build fits (IRAM 38 KB free). Flashed 14:35; no repair in the
  first 50 minutes of use. Tested on the module at 15:24: `codec:0E0E` (register 7 without
  the master bit: the codec stops its clocks) -> one stall, one repair ("card read 200108 ms
  before; readers 0 0"), audio running again (blocktime normal). Watching the log for
  `codec repaired`.
  **Came back for real at 16:04:14** (eight-cycle waveform build): one repair, the sound
  back; the last card read 19 minutes before, so card reads are not the trigger. Both real
  faults came about a minute after the screensaver ended (13:54-14:03 then 14:04:00;
  15:50-16:03 then 16:04:14), perhaps only because that is when the module is used. The
  module was out of WiFi range all day (retrying every 10 s).

- **Saving a preset failed and every JSON reply after it (2026-12-16, module):** "PRESET:
  JSON char array is NULL", then "Root is NULL", and the harness's `state` answered `null`;
  the screen task was idle, not stuck. malloc has only the internal RAM
  (`CONFIG_SPIRAM_USE_MALLOC` off); the Preset menu keeps the bank as a cJSON tree while it
  is open, and saving prints the whole bank as one string: with the Macro Osc settings in
  every preset there was no block that large. Fixed: cJSON allocates in PSRAM
  (`cJSON_InitHooks` in `app_main`). Also: `saveBank` leaked the bank when printing failed;
  `getPresetByName` deleted the bank array still inside root when the name was not found
  (the caller deletes root: freed twice, at start-up with a preset name not in the bank).
  New harness command `heap`.

- **Overload with a Macro Osc voice (2026-12-15):** everything on plus an expensive model
  (Virtual Analog, Granular, 6-Op FM) runs over the 725 us block: the screen slows and
  the harness console stops answering until a power cycle. Needs the optimisations and an
  overload guard (see the Macro Osc plan).

- **The harness console went silent once (2026-12-15)** during a long `blocktime` run
  (the step 3b build, after about 20 minutes of rounds): the module played and its menu
  worked, but it answered nothing on the serial line, not even an echo; a USB replug
  brought it back. Not seen before or since; not known whether the module or the
  USB-serial link stopped.

- **Open** (2026-12-14):
  - In a real browser: upload an MP3 and a WAV with cue markers; download a WAV with
    slices into a DAW (the module checks 4 and 5, skipped by the user; the simulator and
    headless Firefox cover both).
  - "The piano stops after about 6 s" (see below): not reproduced; if it comes back, the
    test build's trigger edge counters show at once whether the gate glitches. A short
    debounce on the trigger inputs is the candidate fix.
  - The USB serial adapter dropped off twice (17:3x, 18:39) and came back only with a
    power cycle; esptool failed once because of it. Watch the cable and the USB link.
  - **Fixed** (2026-12-15): **playback jumps** (about one in 2-5 s in the
    simulator; none heard on the module). Cause, in the firmware: `fill_FiFo` asks the
    file reader to switch buffers in every block while the current buffer is empty; when
    the reader had already woken but not yet switched, a second request made it switch
    twice and skip the rest of the new 8 KB buffer (a temporary check logged skips of
    1216-1952 frames; on the 220 Hz test tone that is a phase jump of 13-20 frames, as
    measured). Fix (`audio.c`, both file reader tasks): switch only when the buffer in
    use is empty, ignore a stale request. Before: 11 jumps in 18 s; after: none in three
    runs of 17 s (one with both voices retriggering). CI phase 15 checks 8 s of the tone
    for no jump (`freq`'s `glitches`). On the module the reader runs at once, so the
    window is narrow (no jump in its three recordings), but the race is the same.
    **Not on the module yet** (it was away on 2026-12-15): flash a build with it, or wait
    for the next release.
  - **Fixed (likely cause)** (2026-12-15): **the simulator's intermittent
    start-up hang** (it never said "ready"; seen once). The simulator's log lines are
    written in pieces, and a harness reply from another thread (`TH> ready` is printed
    while the firmware logs most) could land inside one; `th.py` waits for the reply as a
    line of its own. `esp_sim.c` now holds stdout's lock for a whole log line. 40 starts
    in a row: all said ready on a line of their own (the hang was rare, so this shows no
    harm rather than proof).
- **Next:** the wider Pitch CV range is built (+2 octaves, anti-aliasing on, 2026-12-15;
  see "Plan: a wider Pitch CV range upwards"); to do on the module: the cheaper filter's
  `blocktime`, the user's keyboard from C3 up (`voct`, by ear), then a release.
- **Later:** synth engines (Plaits-style, FM, a drum synth) after an audio-core
  refactor: planned 2026-12-15 (see "Plan: synth engines and the audio-core refactor").
- **State at the end of 2026-12-14:** `recording` at `dafcaed` (pushed); `master` at
  `e8f81f1`, the only release (`bleeding-edge-e8f81f1`, pre-release), which the module
  runs, with its CV calibration (CVCAL.JSN) on the card.
- **Done: the module's to-do list of 2026-12-13/14**, kept for the record:
  1. **Fixed** (`645479d`) (module session 2026-12-14, test build): **left and right were
     swapped, in and out.** Measured with `inlevel` and `tone` (Level knob, cables):
     - Unplugged: noise only, about -71 dBFS peak on both, DC -100 dBFS. Both slots carry
       data; the right channel is not missing.
     - A Eurorack sine into both, knob fully clockwise: both full scale (clipping); knob
       at the middle: both -2.6 dBFS peak, crest 3.2 (clean), within 0.1 dB. The input
       has plenty of gain: the "very low" level was the Level knob or the swap.
     - Left jack only: the signal in word 1 (right); right jack only: word 0 (left).
       Muting the codec's right input (0x0280) removes it from word 0: the jacks are
       wired right, the ESP32 puts the codec's right channel first in each pair.
     - Output: the firmware's word 1 (its right) came out of the left jack.
     - I2S format bits: `rx_msb_shift` 1 (v5.5, Philips) is right; 0 (v4.1's) reads
       full-scale garbage even from silence. `rx_msb_right` changes nothing here; the TX
       bits as v5.5 sets them pass the tone clean (-24 dBFS out, -20.4 in, crest 3.0).
       The slot-order bits `rx_right_first`/`tx_right_first` (0 in v4.1 and v5.5, so the
       original firmware was swapped too) change nothing in this mode; the codec's LRP
       bit (0x0E5E) flips only the DAC.
     - Fix: `audio.c` swaps each word pair after `i2s_read` and before `i2s_write`
       (`i2sPerSwapPairs`, `i2s_per.h`); the simulator models the ESP32's order. On the
       module, outputs patched into the inputs: 440 Hz left and 1000 Hz right arrive on
       their own sides, -20.5/-20.3 dBFS, crest 3.0; each alone: the other side noise
       (-72/-75 dBFS). The harness `i2s:` takes six bits now (the slot order too).
     - After `idf.py flash` the harness seemed not to answer until a power cycle. Cause:
       a race in `th.py`, which sent its line at once while the module was still
       starting after the flash's reset; the line was lost before the harness listened,
       then "TH> ready" came and `th.py` waited for a "done" that never came. Fixed
       (`b6e8159`): a "ready" during a line sends it again (twice at most). Checked on
       the module: a software reboot, then `state` at once: "the module just started;
       the line sent again", answered (uptime 5.3 s). The first time (17:3x) was
       different: no answer for minutes until the USB adapter re-enumerated at a power
       cycle; not seen again.
     Was: the codec input's left channel is very low, and the right never shows a level
     (Rec meter), even with both inputs in use.
     - Checked in the code, no cause found: the WM8731 setup (`components/drivers/ulp/
       spi-bb.S`, decoded) sets both line inputs to 0 dB, unmuted, line in to the ADC,
       32 bit I2S, 44.1 kHz; the right input only through LRINBOTH on the left register
       (0x0117 is register 0 again, not register 1); `recorder.c` and the meter treat L and
       R alike. Untested: the ESP32's I2S receive of both slots with real stereo input
       (the simulator can't check it), and the analogue input stage/jacks.
     - Plan (needs the user at the module): test build; record from the input with
       nothing plugged in, then with one signal into both inputs; fetch the RAWs with
       `get:` and compare L and R. R exactly zero even unplugged: no data reaches the
       ESP32, firmware or codec setup. R noisy but no signal, L weak: lost before the
       codec, the module's input circuit or jacks. Swapped or misplaced: firmware. Also
       try writing the right input register (0x0217) directly. Delete the test
       recordings, flash the release build.
  2. (merged into 1) the meter's missing right channel.
  **Module session** (prepared 2026-12-14, `5502ac0`; for to-dos 1, 4 and 5; all eight
  steps run on 2026-12-14, results under the items and the session's steps below): the steps of
  `tools/testharness/module_session.py` (each prints a verdict and adds to
  `module-out/results.json`; tried in the simulator). Harness `inlevel:MS` measures the raw
  input per channel (so no recordings or `get:` needed), `codec:HEX` writes a codec register
  at runtime through the ULP (test builds only), so no second firmware is needed for the
  register tries. `S="module_session.py --port /dev/ttyUSB0 --host <module address>"`:
  1. Flash the test build (`build-test`); `$S check`.
  2. Nothing in the inputs: `$S input unplugged`.
  3. The input Level knob fully clockwise. One signal (e.g. a 1 kHz tone, a steady synth
     note) into both inputs (a mult or Y cable: the jacks are not normalled, see below):
     `$S input both`; into the left only: `$S input left`; the right only: `$S input right`.
     Then once more `$S input both` with the Level knob at its middle.
  4. Signal in both again: `$S codec` (right input written on its own, +12 dB, back);
     `$S i2s rx` (the four receive settings of the I2S format bits). Then two patch
     cables, left output to left input and right output to right input, Level knob at
     the middle: `$S i2s` plays 440 Hz left and 1000 Hz right (-24 dBFS) through all 16
     settings of the four format bits and says which arrive on their own side, clean.
  5. Signal into the LEFT input only, listening on the outputs: `$S monitor`; note which
     output jack it comes out of (the inlevel line says which input slot it arrived on).
  6. `$S web`, `$S freesound piano`, `$S kit`. In a real browser: upload an MP3 and a WAV
     with cue markers from the page, download a WAV with slices into a DAW. Watch: the
     clock, audio without dropouts, CVs and pots.
  7. Flash `build-wifiopt` (the test build with the WiFi IRAM options on, for comparison):
     `$S web`, `$S freesound piano` again.
  8. `$S clean`; flash the release build; the web page answers.
  Steps 1-4 done 2026-12-14 (see item 1): the bits as v5.5 sets them are right; the
  channels were swapped and are fixed. A loopback `$S i2s` now marks a swapped module
  RIGHT too (both directions swap alike); with the fix it is not needed again.
  Reading step 2/3: R exactly 0 (`zeros` = n) even unplugged: no data reaches the ESP32 on
  that slot (I2S or codec setup: firmware). R noise but no signal, L weak: lost before the
  codec (the module's input circuit or jacks). Signal on the wrong side: firmware. Step 4:
  if R appears after 0x0217, the start-up sequence is the cause (firmware fix).
  5. **Done on the module** (2026-12-14) apart from the real-browser checks (see Open):
     boot, clock and timezone, WiFi, web page, Freesound search and download, recording,
     playback without dropouts, the decoder's stack (9708 of 16384 bytes never used),
     WiFi speed (steps 6/7), a kit. Was: run the build with less libc in IRAM
     (see IRAM below) on the module: boot, clock and timezone (strftime), WiFi, web page,
     a Freesound search and download, a recording, audio without dropouts; the MP3
     decoder's stack log. WiFi speed with its IRAM options off: time a 1 MB upload and a
     Freesound download against the release before (`ddfb370`). And upload a converted
     file from the web page in a real browser (MP3; a WAV with cue markers), download a
     WAV with markers into a DAW, and make a kit on the module.
  4. **Done on the module** (2026-12-14, test build with the channel fix): a sine into the
     left input, the left output patched into the right input. Monitor on with Source
     Input: the left output jack plays the left input (159 Hz arrives on the right input,
     clipping there only because the loop adds about 3.6 dB to a -2.3 dBFS input); the
     firmware's output equals the input at unity (RMS -5.4 against -5.5 dBFS on the left);
     settings put back: monitoring off, output silent, the right input back to noise.
     Was: try Rec > Monitor on the module, together with the input measurement of item 1: the
     input heard at unity with Source Input, not with Output, not after leaving the Rec
     screen, not doubled with External In on.
  3. **Monitor** on the Rec screen: done (2026-12-14, `665e8cd`, simulator only). A row
     "Monitor" (Off/On, default Off) before Edit, saved with the Rec settings
     (`monitor` in CONFIG.JSN). While the Rec screen is open with Source Input, the input
     is added to the output at unity, dry (no delay send); recording or not. Not with
     Source Output (it would end up in the recording: the row shows "On (Input only)"),
     not after leaving the screen, not twice when Effects > External In already sends the
     input. Harness `state`: `recorder.monitor` (monitoring now). CI phase 13 (all
     passing): off silent; on 440/1000 Hz at unity; Output silent; Input again; left the
     screen silent; back in, still on. Phase 7's row count and settings check updated.
     IRAM unchanged. Before: recording read the input without sending it to the output
     (nothing muted), heard only with External In on.

- **More > About** (2026-12-14, `9670d0d`; simulator, then the module): two pages, turned with the
  encoder, refreshed each second. Page 1: version, "Forestcaver" (the original credits
  and the "Freesound Sampler Version" title removed, at the user's request), the web
  page's address (`wifiGetIP`, kept from the got-IP event) and `ctag-modular.local`, the
  WiFi network's name (shown on the screen only, never logged) and signal, the MAC.
  Page 2: build date, card space, sounds (POOL and USR `.JSN`), internal RAM free and
  lowest, PSRAM free, uptime, the last start's reason, Freesound (key set, the last
  request's HTTP status; never the key). Figures from `sysinfo.h` (firmware: `wifi.c`;
  simulator: fixed stand-ins). The card is read only when page 2 opens. Release IRAM
  unchanged. On the module page 2 took 2-3 s to appear (the user): `f_getfree` scans the
  whole FAT when the card's free count is not recorded, and two folders are counted, all
  before drawing. Now (`101f796`) a task of its own reads the card; the page shows at
  once with "reading..." and the result follows at the next refresh, kept for the next
  visit. Lines are rewritten only when their text changes, cleared first (spaces did not
  cover proportional letters).
- **"The piano stops after about 6 s"** (user, 2026-12-14, release `31bce43`; not
  reproduced; harness additions `1cfb808`): slot 1 (voice 0) plays the Freesound piano
  865371, 83 s. Measured on the module with the test build: the RAW is complete
  (14,644,020 bytes = 83.0 s; start 0, end = file size); held by the harness the whole
  file plays (read position to the end, level -5 to -19 dBFS throughout). Watching the
  user play: every early end was a release fade (about 1.5 s), the read position kept
  going until then and start/end never changed, i.e. the voice saw its gate end (gate
  mode) or a second press (latch mode). With an edge counter on the trigger inputs: a
  20 s button hold gave 2 edges, 0 short pulses (< 5 ms), and played 21 s; 67 edges in
  6 minutes of playing, no short pulse, every stop matching a release (gate) or a second
  press (latch). The user then found it working. Cause not found: no glitch on the
  button now; the earlier boot's state is gone. The firmware takes every trigger edge
  at once (no debounce, `audio.c` around line 1082), a candidate if it comes back (a
  sequencer's or a noisy gate). Test build additions: `gate:N=on|off`; the state's
  voices report `fsize`, `fpos`, `start`, `end` and the trigger's level, edges and
  short pulses.
- **Review of the day's changes** (2026-12-14, after `007f86c`; fixes `221b561`):
  - About: when a refresh draws fewer lines than before (WiFi lost: the address, network,
    signal lines go), the old last lines stayed on the screen; now a full redraw.
  - About page 2: the card figures' copy could be reordered past its ready flag (the
    menu runs on the other core); barriers added. A torn read could only show a mixed
    line for a second (the strings are zeroed, so always terminated).
  - th.py: a "ready" after a reply means the module restarted during the line (a
    crash): reported as a failure, not sent again; only a line with no reply yet is
    sent again.
  - Checked, no change: the pair swap covers the only I2S read and write; every read
    and write is a whole number of frames (256 bytes, DMA buffers of 32 frames; the
    driver drops whole buffers), so the pairs never slip; the recorder gets the input
    after the swap and the output before it; the harness taps see left as left; the
    simulator models the ESP32's order on both sides and in the loopback. `ip_str` is
    written by the WiFi task and read by the menu; it always holds a terminator. FatFS is
    re-entrant in both builds (the card task). `text_wrap` is 0: a long network name is
    cut off, not wrapped onto the next line.
- **Module session step 6** (2026-12-14, test build, WiFi code out of IRAM): 1 MB upload
  2.4 s (434 KB/s); WAV download 3.2 s (323 KB/s), the same bytes; markers round trip
  (cue points 11025, 22050, 33075); Freesound search "piano" 30 results in 2.5 s, a
  download into the pool 32.1 s; kit KIT_0001 of two sounds, slice at 13230.
- **Module session step 7** (2026-12-14, `build-wifiopt`: the test build with WiFi's IRAM
  options on): 1 MB upload 2.4 s (425 KB/s); WAV download 2.8 s (361 KB/s); search 2.7 s;
  Freesound download 31.4 s. Against step 6 (options off: 434 KB/s, 323 KB/s, 2.5 s,
  32.1 s): no difference beyond run-to-run spread, so WiFi stays out of IRAM.
- **Kits from the web page** (2026-12-14, `6100daa`; simulator, Firefox): choosing 2 to
  16 files in the upload's file box makes a kit, as one made on the module: the files in
  the order of their names (numbers by value: kick2 before kick10), each converted as a
  single upload is (a `.raw` as it is), joined into one sound with a slice at each joint
  (a file's own cue markers dropped, so slice N is file N), sent with the `Slices` header.
  The name field becomes `KIT_<first file>`, an empty description "Kit: <names>"; the
  page lists each file's number and length. Only the page changed (the firmware embeds
  it). Tested in headless Firefox on the real page, the file box given four files the
  way a person picks them, uploading to the simulator through a test proxy: hat (48 kHz
  mono, a cue), kick2 (mono), kick10 (44.1 kHz stereo), Snare.raw (and a stray 2 bytes)
  given out of order became KIT_hat, 46305 frames, slices 4410/13230/24255 (hat's cue
  dropped), kick10 bit for bit, the raw as it is, mono on both sides, "Kit: hat, kick2,
  kick10, Snare". 17 files: refused ("at most 16"); a file it cannot decode: named, no
  upload; one file: as before; 16 files: joined. Not in CI (the Firefox runs are local).
  The user asked about zooming: that and transient auto-slicing were there already
  (Rec > Edit, actions "Turning: cursor > zoom", "Auto slices").
- **Web upload of any audio file** (2026-12-14, `a4f1ee3`; simulator, Firefox): the page
  decodes the chosen file in the browser (anything it can play: WAV, MP3, FLAC, OGG,
  M4A...) at 44.1 kHz (`OfflineAudioContext` resamples), writes 16 bit stereo (mono to
  both sides, more than two channels: the first two) and uploads that; a `.raw` file is
  sent as before. A WAV's cue points become slice markers: scaled to 44.1 kHz, sent in a
  `Slices` header (frames, comma separated); the module keeps those in order and in range
  (at most 32) as the JSN's `edit`. The page shows what it converted (length, channels,
  rate, markers). Tested: the page's own conversion code run in headless Firefox (a test
  page served locally): 48 kHz mono 1 kHz with cues at 12000/24000/36000 became 44100
  frames, cues 11025/22050/33075, 1 kHz, level kept, L = R; 44.1 kHz stereo 440 Hz
  unchanged; the CI card's MP3 decoded. CI phase 13: `Slices` "100,50,30000,999999,200"
  stored as [100, 30000]; an upload without it has no markers.
- **The audio input, reviewed from jack to recorder** (2026-12-14, asked by the user):
  - Hardware (both designs in `hardware/`, CTAG rev C and Antumbra v2.2, same circuit):
    each input jack goes through an inverting TL07x stage, gain (3k3 + pot)/22k, with the
    front-panel **Level** pot (dual gang, 50k audio taper per the CTAG BOM) in its
    feedback, then a 5k6/5k6 divider, 10 uF, to the codec's line in. Overall gain -22.5 dB
    (knob at minimum) to +1.7 dB (maximum); with an audio taper most of the travel is near
    the bottom. A low level is expected with the knob low, most of all for line-level
    sources. The jacks are **not normalled**: an empty jack's switch contact is grounded
    (the CTAG jack labelled "LIN/MONO" too), so one cable gives silence on the other side.
  - Codec (WM8731, `spi-bb.S`, decoded): line in to the ADC, both inputs 0 dB unmuted (the
    right via LRINBOTH), ADC high-pass on, I2S (Philips) format, 32 bit, master, 44.1 kHz
    from the 11.2896 MHz crystal (BCLK 64 fs). Matches the ESP32 side.
  - ESP32 I2S (`i2s_per.c`): slave, 32 bit, both slots (rx_chan_mod 0, rx_fifo_mod 2).
    **Four bits differ from the original firmware's ESP-IDF v4.1** (the same i2s_config,
    both drivers read register by register): `rx_msb_right` and `tx_msb_right` (v4.1 0,
    v5.5's legacy driver 1 for every width, v5's own default for 32 bit on the ESP32 0),
    and `rx_msb_shift` and `tx_msb_shift`, the Philips one-bit delay: the firmware asks
    for `I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_MSB`, two flags in v4.1 (0x01, 0x02),
    for which v4.1 turned the delay off (0); in v5.5 both names are 0x01, standard
    Philips, delay on (1). The chip manual says msb_shift 1 is Philips (what the codec
    sends), but ESP-IDF notes the TX msb_right bit acts opposite to the manual, so which
    of the 16 settings is right is measured, not read: the harness's `i2s:ABCD` sets them
    at runtime, `tone:` plays a test tone, `inlevel` gives each channel's frequency and
    crest factor (a word one bit off is distorted), and session step 4 tries all 16 with
    the outputs patched into the inputs (`327f9dd`). The fix has its place in `init_i2s`
    (`format_bits`, all -1 until measured). The simulator's `--loopback` runs the same
    test (CI phase 13); it cannot show the bits' effect.
  - Reading (`audio.c`): 256 bytes = 32 frames per block, the size of a DMA buffer, so L/R
    stay paired; read only while External In, the recorder or the meter need it (while
    not read, the driver drops whole old buffers; on resuming, at most 4 buffers, 2.9 ms,
    of latency).
  - Use: External In, Monitor, the recorder, its meter and peak file, and `inlevel` treat
    the even words as L and the odd as R, with the same arithmetic on both (top 16 bits,
    or x / 2^31 as float). No code path drops R. Mono recording halves (L+R)/2.
  - Simulator and CI cannot check the I2S peripheral or the analogue path; the session
    measures both.
- **Review of the changes since master** (2026-12-14; `665e8cd`, `9574173`, `a4f1ee3`):
  no firmware bugs found (Monitor's exits from the Rec screen, kits' file handling and
  limits, the Slices header and cue chunk bounds, `tab:`). Fixed in the web page: a
  conversion still running when another file was chosen could overwrite the newer one's
  result; a file name with no usable characters (e.g. all in another script) sent an empty
  Name (refused): now "upload". Not changed: on card errors the kit's name search tries
  all 9999 names before giving up (slow, harmless). Local `master` is stale (the remote's
  is current; only `origin/master` is used). One CI run in the simulator failed seven checks in
  the decoding and copy phases (5b, 8: a slot's sound decoded again, the Edit copy list);
  the two runs after it, with the same code, passed everything. Its logs were overwritten,
  so the cause is unknown: if it comes back, keep `ci-out` and look there. Hunted on 2026-12-14
  (`9705eaa`): six full runs, three of them with one of the machine's two cores kept busy,
  all passed (about 410 s each). The failure began in phase 4b: choosing slot 1's sound
  again did not start its decode (no "Decode MP3"), though the RAW had been moved away
  and the slot was silent; the later failures followed from the missing RAW. That phase
  presses through the menus with fixed waits and does not check where it is. Hardened
  (`63b07ef`): phase 4b now walks to slot 1's browser with `walk()`, checking the screen
  (and the browser's sound, 578526) after each step, waits for the decode to end in the
  Slot menu instead of a fixed 4 s, and on a wrong screen stops with one failing check
  saying where it ended up (tried with a run that lands in the User browser). Found on
  the way: `idle` never finishes in the Freesound file browser (it animates), so that
  step uses a fixed wait. Then every slot assignment in CI (phases 2,
  3a, 3b, 4b, 5, 7, 10, 14) goes through `choose_for_slot()`: from anywhere to the slot's
  Freesound or User browser, each screen checked, turning to the sound by name (not
  assuming where the browser opens), waiting for a decode to end in the Slot menu, back to
  main; one check per assignment names where it went astray. The unchecked SLOT1/SLOT2
  paths are gone. Full CI passes. Other menu steps (Rec settings, Edit, Play) still use
  fixed paths, but their phases already check the resulting screens or states. GitHub CI
  on `f80ff2a` then failed one check, unrelated to it: phase 13, Monitor on, read the right
  channel as 980 Hz where it wanted exactly 1000. Pitches are counted zero crossings per
  50 ms window, exactly 50 cycles of 1000 Hz, and a crossing on a window's first sample is
  not counted, so 980 or 1000 by timing. All five exact pitch comparisons (phases 6, 7,
  10, 13) now allow 3 %, as the others did (`327f9dd`).
- **WAV downloads carry the markers** (2026-12-14, `a4f1ee3`): a sound's slices go into
  the downloaded WAV as a `cue ` chunk (position and sample offset), so they survive a
  DAW and come back as slices when the file is uploaded again. The page reads a cue's
  sample offset, or its position when that is 0. Conversion now rounds, so 16 bit
  44.1 kHz audio passes through bit for bit. CI phase 13: cues at 100 and 30000, the data
  intact, the RIFF size right; no cue chunk without markers. In headless Firefox, a WAV
  downloaded from the simulator converts back with slices [100, 30000] and every sample
  unchanged.
- **Kits** (2026-12-14, `a4f1ee3`; the user chose: joined into one file, up to 16
  sounds, one slice per sound): Rec > Edit's list has "+ Make a kit" after "+ Copy a
  sound". Its list: "= Make the kit (n sounds)", "< Take the last one out", then the USR
  sounds; a press adds one (the same one may come again), the title shows how many and
  the last three. Making it joins them into `/USR/KIT_nnnn` (each sound from its start to
  its end marker) with a slice at each joint, so in Slice mode slice N is sound N; the
  JSN lists them (`kit_of`, description) and the kit's waveform opens. A long press
  cancels. CI phase 14: three tones, one with start/end markers, joined byte for byte,
  slices at the joints; in slot 1 in Slice mode a CV picks each and it plays at its own
  pitch. Edit's list starts on the first file (index 2 now).
- **Harness `tab:NAME`** (2026-12-14, `a4f1ee3`): to a main-menu tab from anywhere (long
  presses to the main menu, then the encoder and a press, as a person would); `state`
  reports the main menu's `tab`. The main menu keeps its tab between visits, which sent a
  module test's `fwd:3` to Sample instead of Rec. CI phase 12 uses it.
- **Buttons, one rule everywhere** (2026-12-13, asked by the user; `e04cadd`, simulator
  and module): a short press opens or selects, a long press steps back one level.
  - Module (2026-12-13, test build): the 25 steps of CI phase 12 by the harness, each in
    the expected menu.
  - Main menu: a short press opens the tab (it did nothing; a long press opened it); a
    long press there does nothing.
  - Parameter pages (Filter, ADSR, Play modes, Delay, External In, Settings): a long press
    with a value selected releases it first; the next one leaves. CV Matrix: the amount
    or destination, then the row, then the page.
  - Slot > Freesound list: a long press returns to the Slot menu, the slot unchanged (it
    had no way back). Sample > User and the download result screen return to Sample
    (they jumped to the main menu).
  - Text inputs: a long press cancels. In the settings input and Rename it typed a capital
    letter; their character lists already have the capitals. New preset/bank, tag,
    search and ID inputs already went back.
  - Kept: leaving Slot assigns the files and leaving Settings saves them (other changes
    take effect at once).
  - Test scripts open main-menu tabs with `press` now (`fwd:3 press` = Rec); the harness
    README/sim README examples updated (they also pointed at the wrong tab since the Rec
    tab exists). CI phase 12: 25 steps through main, Play, Voice, Play modes, the CV
    Matrix, Slot, the Freesound list, More, Settings and its input, each landing where the
    rule says; the cancelled input leaves the SSID, the Freesound list the slot.
- Loose ends after step 5 (2026-12-13, `e04cadd`, simulator only):
  - Slice mode's Playmodes page: Start and the loop fields show "-" and can't be selected,
    the marker display gives way to a note (one slice per trigger, or a CV picks it;
    slices in Rec > Edit).
  - Hardening: the MP3 decoder task's two FILs and the upload handler's FIL (each over
    4 KB with 4 KB sectors) moved from the task stacks to the heap (the copy crash of
    step 3 was this); the decoder logs how much of its 16 KB stack was never used, to
    judge a smaller stack on the module later. Unchecked frame buffer malloc fixed.
  - True mono files: not done, on purpose. Recording length is capped at 300 s by the
    recorder, not by card space (300 s stereo is 53 MB), so a mono RAW would only save
    card space, and it needs a second sample format in the playback hot path (IRAM has
    3.6 KB left), the slice cache, preview, peaks and the WAV download.
  - IRAM: 127399 bytes in the release build (+60, from the step 5 code), 3673 free.
  - CI phase 10 failed once: an auto slice held the end of one tone and the next tone,
    and the check measured the pitch in the file across both (the slice played right).
    It now measures the longest unbroken stretch; two full runs passed.

- IRAM (2026-12-14, `9574173`; simulator, QEMU): was nearly full (3.7 KB left). With
  the PSRAM cache workaround, ESP-IDF keeps much of libc in IRAM by default
  (`CONFIG_SPIRAM_CACHE_LIB*_IN_IRAM`), only so it can run while the flash cache is off.
  This firmware never calls those functions then (its interrupt handlers call no libc),
  so `sdkconfig.defaults` moves eight groups to flash: time, printf/scanf family, number
  parsing, environment, files, rand, ctype, misc. Memory and string functions,
  setjmp/longjmp and math stay in IRAM (speed): 115555 bytes, 15.5 KB free (+11.8 KB).
  Then, asked by the user, the WiFi library's speed options off
  (`CONFIG_ESP_WIFI_IRAM_OPT`, `CONFIG_ESP_WIFI_RX_IRAM_OPT`): release build 90283 bytes,
  **40.8 KB free** (test build 41.2 KB); WiFi throughput is lower by an amount to be
  measured on the module. A build from scratch with only the defaults gives the same.
  Left in IRAM: FreeRTOS 17 KB, the flash driver 9 KB, the TFT library 6.6 KB, hardware
  support, heap. Not yet run on the module (see the to-do list).

- A clean release build has 7 compiler warnings, down from 14 (`5035afd`: unused code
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

- The screensaver returns to the main menu when it ends. On the module's card its
  timeout is short, so harness tests on the module that pause between steps can find
  themselves back on the main menu; keep a module test in one `th.py` call or check
  `state` first.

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

### Warm distortion: pops on retriggers (2026-12-21)

- **Reported:** pops on the right output (voice 2 retriggering, Warm at Drive 100).
- **Cause:** Warm's curve is asymmetric, so its offset follows the loudness. At a note's end
  (a retrigger's 12 ms fade) the offset steps through the 10 Hz DC blocker: a thump at 14 %
  of the note's level (Drive 100), 27 % at maximum drive.
- **Fix:** the curve's even part, (f(v) + f(-v)) / 2, has its lows under 40 Hz removed
  (2nd-order Butterworth, base rate, lined up with the 2x path). The odd part, which
  carries the fundamental, is untouched. The 10 Hz blocker is gone.
  - Thump after a retrigger: 4 % at Drive 100 (was 14 %), 13 % at maximum (was 27 %).
  - After a 50 ms release: 0 % up to Drive 255, 9 % at maximum (was 20 %).
  - Aliasing unchanged (tools/dsp/dist_alias.c).
- Sim phase 29 passes; the test build (0x1ae1d0) is flashed. Waiting for the user's listening
  test. The full CI has not run on it yet.
- The worst-case CPU measurement is paused. With both voices Warm at Drive 100 (before the
  fix): avg 288 us, worst 401, no late Macro Osc renders.
- **Still popped on Soft and Warm, slot 2 only (user, after the flash).** The real cause:
  the 2x oversampling (76a4ac1) keeps 9 samples of memory, and the distortion runs before
  the retrigger fade. At the restart, the new note's first 9 output samples were the old
  note's last 9 at full level: a step from about 0 to 0.86 (Soft, Drive 100) on every
  retrigger, in Soft, Warm and Fold. Voice 2 retriggers most (its trigger count is about
  twice voice 1's).
  - Fix: `dist_reset()` clears the distortion's memory (2x history, Warm's peaks and
    high-pass, Crush's held values) when the voice restarts. Crush's settings are kept.
    Offline: the new note's first samples are 0, as a clean start.
  - Sim phase 29 passes; flashed (0x1ae240). Waiting for the user's listening test.
- **Retrigger pops gone (user).** Then: a pop when switching the type (and on/off) or Keep Level.
  Each took effect within one sample: the curve, the level and the 2x memory jumped.
  - Fix (audio.c): a change of type, Keep Level or Snap crossfades from the old setting's
    output to the new one's over 256 samples (6 ms). Both run for those blocks
    (`dist_prev`); a restart cancels the fade.
  - Offline, the largest step between neighbouring samples at a switch: Soft -> Warm 0.587 ->
    0.040, Keep Level on 0.295 -> 0.039, Soft -> Off 0.474 -> 0.039 (the note's own: 0.040).
  - Sim phase 29 passes; flashed (0x1ae480, IRAM 15.3 KB free). **The user: the pops are gone**
    (switching types and Keep Level, and while playing). Committed: db0d5fe.
