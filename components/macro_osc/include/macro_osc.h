#pragma once
// Macro Osc: a macro-oscillator voice engine built on Emilie Gillet's open-source Plaits
// DSP code (MIT licence, see README.md). For now: its benchmark (test builds).

#ifdef __cplusplus
extern "C" {
#endif

#define MACRO_OSC_MODELS 24

// Times every model on the module, one after another, on a task of its own pinned to
// core 0 (the audio task has core 1): `blocks` blocks of 32 frames each (two renders of
// 16, as an engine would render our block), a trigger every 100 blocks; the work buffers
// in internal RAM, or PSRAM with psram. Replies with th_reply: the free internal RAM, then
// one line per model (average and slowest microseconds per 32 frames, peak output).
void macro_osc_bench(int blocks, int psram);

#ifdef __cplusplus
}
#endif
