#pragma once
// Macro Osc: a macro-oscillator voice engine built on Emilie Gillet's open-source Plaits
// DSP code (MIT licence, see README.md). One instance per voice; everything but
// macro_osc_init runs on the audio task.

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MACRO_OSC_MODELS 24
#define MACRO_OSC_DEFAULT_MODEL 8   // Virtual Analog

typedef struct {
    int model;          // 0 .. MACRO_OSC_MODELS-1
    float harmonics;    // 0..1
    float timbre;       // 0..1
    float morph;        // 0..1
    float decay;        // 0..1: its low-pass gate's decay
    float lpg_colour;   // 0..1: its low-pass gate's response (VCA .. VCF)
    bool lpg;           // its low-pass gate struck by each trigger (off: open, our envelope only)
    bool aux;           // its aux output worked out (costs time; off: skipped)
} macro_osc_params_t;

// The voice's instance (about 25 KB, PSRAM): false without memory. Before the audio task
// renders.
bool macro_osc_init(int vid);
void macro_osc_set(int vid, const macro_osc_params_t *p);
// strike: a trigger on an idle voice, or the end of a retrigger's fade (the gate is held
// low for a moment, so a gate that stays high strikes again)
void macro_osc_trigger(int vid);
// frames of sound, -1..1, at the MIDI note (60 = C4, may be fractional): its OUT, and its
// AUX into aux unless NULL (only with the aux setting on); gate: the voice's gate (its
// envelope in attack, decay or sustain)
void macro_osc_render(int vid, float note, bool gate, float *out, float *aux, int frames);
// the model's name in the menu
const char *macro_osc_model_name(int model);

// Test builds: times every model on the module (`macroosc` harness command), one after
// another, on a task of its own pinned to core 0 (the audio task has core 1): `blocks`
// blocks of 32 frames each (one render each), a trigger every 100 blocks; the work
// buffers in internal RAM, or PSRAM with psram. Replies with th_reply: the free internal
// RAM, then one line per model (average and slowest microseconds per 32 frames, peak).
void macro_osc_bench(int blocks, int psram);

#ifdef __cplusplus
}
#endif
