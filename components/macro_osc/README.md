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
  08460a69a7e1f7a81c5a2abcc7189c9a6b7208d4 (2023-08-16), unchanged.
- `third_party/stmlib/`: the parts of stmlib that Plaits uses, from
  https://github.com/pichenettes/stmlib commit d18def816c51d1da0c108236928b2bbd25c17481
  (2023-09-03), unchanged; its `LICENSE` is beside them.
- Built with `TEST` defined: stmlib's portable C instead of its ARM assembly, and no
  Plaits user data (presets kept in the STM32's flash).
- `macro_osc_bench.cc`: the harness command `macroosc` (test builds), timing each model
  on the module.

Status (2026-12-15): benchmark only; only the test builds compile it. See PROGRESS.md,
"Plan: Macro Osc (Plaits) as a voice engine".
