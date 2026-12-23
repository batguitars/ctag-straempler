// The voices' filter: a state-variable filter (stmlib's trapezoidal Svf, in C) as Low-pass,
// High-pass (12 or 24 dB/oct), Band-pass (width in octaves), Notch or Morph (Low-pass to
// Band-pass to High-pass), with resonance up to self-oscillation.
#pragma once

#include <stdbool.h>

enum { VF_LP = 0, VF_HP, VF_BP, VF_NOTCH, VF_MORPH, VF_TYPES };    // presets store these

#define VF_HZ_MIN 20.0f
#define VF_HZ_MAX 18000.0f
#define VF_WIDTH_MIN 0.1f           // octaves
#define VF_WIDTH_MAX 8.0f

typedef struct {
    int type;               // VF_LP ...
    bool slope24;           // Low-pass, High-pass: 24 dB/oct (two in a row)
    float hz;               // the cutoff (Band-pass, Notch: the centre)
    float res;              // 0..1: 0 no peak, about 0.95 up rings on, 1 sings by itself
    float width;            // Band-pass, Notch: octaves
    float morph;            // Morph: 0 Low-pass, 0.5 Band-pass, 1 High-pass
} vfilter_params_t;

typedef struct {
    float g[2], k[2], h[2];         // per stage: tan, damping, 1 / (1 + k g + g g), as now
    float tg[2], tk[2], th[2];      // the targets, reached at the end of the next block
    float s1[2][2], s2[2][2];       // [stage][channel]: the integrators
    float lim[2], lim_inv_c[2];     // per stage: the integrators' limit (it follows the damping)
    float gain, tgain;              // Band-pass: its centre at 0 dB (without resonance)
    float mix[3], tmix[3];          // Morph: shares of LP, BP, HP
    int type;
    bool slope24;
    bool primed;                    // coefficients set once: the next set may glide
    vfilter_params_t set;           // what the targets were worked out from
} vfilter_t;

void vfilter_reset(vfilter_t *f);       // silence: the integrators cleared (settings kept)
// the settings for the next block; jump: at once (a filter just turned on), else over the block
void vfilter_set(vfilter_t *f, const vfilter_params_t *p, bool jump);
// n samples in place; R NULL: one channel
void vfilter_process(vfilter_t *f, float *L, float *R, int n);
// the response at hz, in dB (the graph), from the settings alone (the limiter left out)
float vfilter_response_db(const vfilter_params_t *p, float hz);
// the same for many frequencies at once, fast (the graph): t[i] = vfilter_tan(hz[i]) worked out
// once; out: |H|^2 per point
float vfilter_tan(float hz);
void vfilter_response_mag2(const vfilter_params_t *p, const float *t, float *mag2, int n);
// Resonance 0..1 to the SVF's damping (1/Q); below 0 at the top: it sings
float vfilter_damping(float res);
