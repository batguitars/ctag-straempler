# WORM

The speech cores of the **ERD/WORM** by Martin Howse (https://github.com/microresearch/WORM,
from the fork batguitars/WORM at 1e899db) as a voice engine: 64 modes, for both voices.

- `third_party/`: its `src/`, only the files the 64 modes need. The speech data that was
  deleted upstream in 2017 comes from the history: `LPC/roms/` before 4e87afd, `sp0romstest.h`
  before 190be95, `digitalker_roms.h` before 76e33b1.
- `worm.c` (`include/worm.h`): what its `audio.c` and `samplerate.c` do around the cores, for
  blocks of floats at 44.1 kHz. X, Y, Z and Speed are 0..1 and a factor; the WORM's inputs were
  reversed, which is undone here.
- `worm_two.c`: the cores keep their state in statics. The linker puts each file's together
  (`linker.lf`; the simulator: `sim/worm_state.ld`), and a voice that wants a family of cores the
  other one used last exchanges the state with its own. A new core file with a state of its own
  has to be added to `worm_two.c`, `linker.lf` and `worm_state.ld`.
  The larger tables (`third_party/worm_each.h`: the bend values, SAM's phrase, the text modes' phonemes, two lists) are
  there for each voice instead: they are not exchanged.
- `worm_voice.c`: the voices: rendered by a task of its own on core 0, 8 blocks ahead; with two of
  them 12, in turns of at least 4 blocks, as each exchange takes time.
  The simulator renders in the audio task.
- `worm_bench.c`: the harness command `wormbench[:BLOCKS[,SPEED%[,MODE[,OTHER[,TURN]]]]]` (test
  builds); with OTHER (0: the same mode) two voices, in turns of TURN blocks.
- `linker.lf`: the cores' state (twice) and Compost's 64 KB a voice in PSRAM.

## Licences

The WORM is GPL 2 or later, with these exceptions in it:

| Files | Modes | Licence |
|---|---|---|
| sp0256.c, newvotrax.c, tms5200x.c, digitalker.c (from MAME) | 1-36, 47-49 | BSD 3-clause |
| parwave.c, simpleklatt.c | 54-59 | GPL 3 or later |
| rsynth_2005/ | 50-53 | GNU Library GPL 2 or later |
| rsynth-2.0-port/ | 54-58 | see its files |
| nvp.c, nvp_vocab.h | 60-62 | **GPL version 2 only**: does not go with this firmware's GPL 3 |
| sam.c, render.c, SamTabs.h, RenderTabs.h, samvocab.h | 37-46 | **none known** ("questionable copyright" in the file) |
| LPC/roms/, sp0romstest.h, digitalker_roms.h | 1-28, 47-49 | **none known**: speech data of commercial chips |

The user decided (2026-12-22) to keep all of it in. The copyright notices are kept as they are.

## Changes

Marked "straempler" in the files:
- `stm32f4xx.h`, `arm_math.h`, `arm_const_structs.h`: small stand-ins.
- The section attributes are gone, and the element and word tables are const, so they stay in flash.
- Reads outside tables, found with the address sanitizer (all 64 modes, random settings):
  `logspeed[1024]` (resources.c), the phoneme before the first (sam.c), past the end of the
  phoneme lists (both holmes.c) and of the ROM (digitalker.c), `singmode` read as an int (render.c).
- `rsynth-2.0-port/holmes.c` takes X, Y and Z from `worm.c`.
- `rsynth-2.0-port/nsynth.c` renders up to 32 samples at once (`parwaveblock`), a filter at a time; the filters of the hiss
  rest while they are silent; what no mode used is gone. The sound is the same to 2 of 32768.
- `rsynth_2005/`: `holmes_2005.c` and `elements_2005.c`, renamed: the linker tells the files' state apart by their names.
- `byte_rev` (tms5200x.c) and SAM's tables are const, in flash.
- The eleven `tms_get_sample_...w/a/x` functions (modes 11-21) had no `return`: their sound got
  through on the WORM's ARM only by luck, and was lost here. `zpar` (modes 11-13), a sample
  (digitalker.c) and SAM's end marker read before they were set.
- Each mode has a gain (they differed by 16 dB) and a highest speed (measured on the module,
  PROGRESS.md); the bend values go back to the middle when the mode changes.
- Speech data: 26 words had no stop frame and were read past their end; eight 0xFF bytes added.
  `parse_frame_bend_5200` (modes 11-13) takes "unvoiced" from the recorded pitch: a pitch bent to
  0 made it lose its place in the data.
- Faster, 2026-12-23 (instructions, QEMU): Digitalker 109 to 20 us a block (32 ticks a sample as
  run lengths), Votrax 101 to 32 (biquads; its sound differs by -30 dB at worst, Filter), NVP 75 to
  31 (no packed struct, own noise), TMS 5200 bends 62 to 18 and Speak & Spell 32 to 21 (the noise
  register's 20 steps from tables), Rsynth halved (filters worked out when they change).
  `filter_math.h`: exp and cos for filter coefficients. Compared with the version before on all
  modes: 40 bit-identical, the rest -49 dB or better, but for Votrax Filter and NVP's new noise.
- The text (`TTSinarray`) is as long as what was typed, up to 32 characters, and is no longer
  written to. Found with random texts and the sanitizers: the phoneme list was not bounded and
  ran over, "point" had no end mark, numbers of ten digits and more overflowed, and a long word
  with no pause in it hung SAM (`InsertBreath`). Intelli Text lost the phoneme after each AH and
  said an old one. SAM Text ended at its first breath (2.3 s) or full stop; it goes on now
  (`sam_retriggerTTS`: from the start).
- `worm_said()` (worm.c) is called where a core has come to the end of its phrase and starts it again: Play:
  Once stops there. In the Text modes and the word lists that is the last phoneme, not each one.
- digitalker.c: the second word list was read as 8 KB, not 12 (a line outside its `if`): its last ten
  words were silent for ever, one was garbled.
- nvp.c: a fade's filters are worked out every 16 samples, not each one (`FADE_STEP`): it took more
  time than there is.
