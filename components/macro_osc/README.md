# Macro Osc

A macro-oscillator voice engine for the straempler, built on the DSP code of **Plaits**
by Emilie Gillet (Mutable Instruments), as published in
https://github.com/pichenettes/eurorack (MIT licence for the STM32 projects' code).

"Mutable Instruments" is a registered trademark; following the authors' guidelines for
derivative works, this engine has its own name. The copyright notices in the source
files are kept as they are.

## What is here

- `third_party/plaits/`: Plaits' `dsp/` (the 24 models of the 2023 firmware, v1.2),
  `resources.cc/.h` and `user_data.h`, from eurorack commit
  08460a69a7e1f7a81c5a2abcc7189c9a6b7208d4 (2023-08-16). Changes, marked
  "straempler" (see `macro_osc.cc` below for the rest): `dsp/dsp.h` runs at 44100 Hz (`kSampleRate`, `kCorrectedSampleRate`),
  the codec's rate, so it plays in tune; time constants baked into the resource tables
  run about 9 % slower.
  Reads past the end of tables put right (`sim/tests/macro_osc_fuzz.cc` found them, 2026-12-25): Wavetable at
  the end of its three axes (a wild pointer), Waveshaping and others with Morph moving at a very low pitch
  (`oscillator.h`), Wave Terrain's path beyond 1, Speech from a word bank back to vowels, 6-op FM at velocity 1.
- `third_party/stmlib/`: the parts of stmlib that Plaits uses, from
  https://github.com/pichenettes/stmlib commit d18def816c51d1da0c108236928b2bbd25c17481
  (2023-09-03), unchanged; its `LICENSE` is beside them.
- Built with `TEST` defined: stmlib's portable C instead of its ARM assembly, and no
  Plaits user data (presets kept in the STM32's flash).
- `macro_osc.cc` (`include/macro_osc.h`): the engine, one Plaits `Voice` per voice in
  PSRAM (about 29 KB each, as fast as internal RAM); one render per block of 32 frames
  (`kBlockSize`, `kMaxBlockSize` 32 in `dsp/dsp.h`, so its per-render time constants
  stay right; trigger delay 2 renders in `dsp/voice.h`); its aux output worked out only with the
  Aux setting on (`Patch::aux`, `EngineParameters::aux`: the output stage, Virtual
  Analog's sync pair, Additive's third bank, the second drum of Bass, Snare and Hi-hat,
  Granular's Z oscillator, half of Phase Distortion, Noise, FM and Waveshaping skip it otherwise);
  coefficients worked out only when they move, the modal resonator one mode at a time; Plaits' trigger input driven by the voice's gate (its envelope until release),
  held low for a render at each strike; its low-pass gate off = a constant level patched
  in. `components/audio/audio_engines.c` wires it in as a voice engine (mono).
- `macro_osc_bench.cc`: the harness command `macroosc` (test builds), timing each model
  on the module.

Status (2026-12-15): a voice's source, Sample or Macro Osc (Play > Voice > Macro Osc).
See PROGRESS.md, "Plan: Macro Osc (Plaits) as a voice engine".
