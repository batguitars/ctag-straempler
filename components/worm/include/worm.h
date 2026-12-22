#pragma once
// The WORM's speech cores as a voice engine (README.md). One voice: the cores keep their
// state in statics.
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WORM_MODES 64

typedef struct {
    int mode;           // 0 .. WORM_MODES-1
    float x, y, z;      // 0..1: what they do depends on the mode
    float speed;        // 1: as recorded; 0.125 to 4 on the WORM (pitch and time together)
} worm_params_t;

void worm_init(void);
// frames of sound at 44.1 kHz, -1..1; trigger: from the start of the phrase or phoneme
void worm_render(const worm_params_t *p, bool trigger, float *out, int frames);
const char *worm_mode_name(int mode);

// Test builds (`wormbench` harness command): the time of each mode on the module, on core 0,
// `blocks` blocks of 32 frames at `speed`; only mode `only` if >= 0
void worm_bench(int blocks, float speed, int only);

#ifdef __cplusplus
}
#endif
