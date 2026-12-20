#pragma once
#include <stdbool.h>
#include <stdint.h>

// A voice's distortion (Play > Voice > Distortion), after its volume and before its filter.
enum { DIST_OFF = 0, DIST_SOFT, DIST_WARM, DIST_FOLD, DIST_CRUSH, DIST_TYPES };  // presets store these

// Drive in the menu's steps: 0 to 255 as ever (1.00 to 5.00, linear), on to 20.0 at 330
// and 100.0 at 410 (each step the same ratio)
#define DIST_DRIVE_MAX 410
float dist_gain(float step);

typedef struct {
    int type;
    float step;
    bool keep_level;
    float gain, level;          // before and after the curve
    float env[2];               // Warm: the signal's peaks, its curve shifts with them
    float dc_in[2], dc_out[2];  // Warm: its curve is not symmetrical, the offset is taken out
    float held[2];              // Crush: the sample held, until phase reaches 1
    float phase, phase_inc, steps, step_size;
} dist_t;

// the settings for the next block (cheap when nothing changed)
void dist_set(dist_t *d, int type, float step, bool keep_level);
// one sample of both channels, or of a mono voice
void dist_run(dist_t *d, float *l, float *r);
float dist_run_mono(dist_t *d, float x);
