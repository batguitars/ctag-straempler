#pragma once
// Effects > Reverb: Mutable Instruments Clouds' reverb (reverb.cc), a send effect.
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float level;        // the wet signal into the mix, 0 to 1
    float time;         // the loop's gain (Clouds: 0.35 to 0.98)
    float lp;           // the loop's low-pass coefficient (Clouds: 0.6 dark to 0.97 bright)
    float diffusion;    // the allpasses' coefficient (Clouds: 0.625)
    float input_gain;   // Clouds: 0.2
} reverb_params_t;

bool reverb_init(void);     // its 32 KB buffer in PSRAM; false: no memory
void reverb_clear(void);    // silence (before it is turned on again); done by the next 16 reverb_process
// frames of the stereo send (interleaved) in, the wet signal added to out (interleaved)
void reverb_process(const float *send, float *out, int frames, const reverb_params_t *p);

#ifdef __cplusplus
}
#endif
