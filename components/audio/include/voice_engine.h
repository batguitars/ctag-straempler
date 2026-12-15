#pragma once
#include <stdbool.h>
#include <stdint.h>

// A voice's sound source (synth plan step 3b): the sampler today, synth engines later.
// The audio task asks the voice's engine for its sound a block at a time; what follows it
// is the same for every engine: envelope, volume, distortion, filter, pan, delay send and
// the retrigger fade. The functions run on the audio task (core 1): no waiting, no card.
typedef struct {
    const char *name;
    // mono: render fills only left; the chain runs on one channel up to the pan
    bool mono;
    // play from the beginning: a trigger on an idle voice, or the end of a retrigger's fade
    void (*start)(int vid);
    // once a block, before render (e.g. the sampler fills its FIFO from the card buffers)
    void (*block)(int vid, const uint16_t *ctrl);
    // the next frames of the voice's sound, -1..1 per channel (mono: left only); ctrl: the CV inputs, read
    // once a block. May be called again for the rest of a block after start()
    void (*render)(int vid, float *left, float *right, int frames, const uint16_t *ctrl);
} voice_engine_t;
