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
const char *worm_knob(int mode, int k);  // what X, Y, Z (k 0..2) do in it, "": nothing
float worm_max_speed(int mode);          // the fastest it plays: any faster is held to this

// ---- the voice: rendered on the other core, WORM_AHEAD blocks (5.8 ms) ahead, as the Macro
// Osc is. More blocks than it has: SAM works out a whole phrase at its trigger (up to 3.6 ms).
#define WORM_AHEAD 8
// Starts the render task (core, priority), which sets the cores up; until then, and without it,
// the voice is silent. False: no memory. The simulator starts none: worm_voice_render renders.
bool worm_start_task(int core, int priority);
bool worm_started(void);
// (the audio task's:)
void worm_voice_set(const worm_params_t *p);
void worm_voice_trigger(void);
bool worm_voice_render(float *out, int frames);     // false: late, the block silent
int worm_late_run(void);                            // late blocks in a row

typedef struct {
    unsigned renders, lates, late_run_max, max_us;
    float avg_us;
    float speed;                // what it plays at now: held to what the core has time for
    unsigned stack_free;        // the render task's, at the least (bytes)
} worm_stats_t;
void worm_stats(worm_stats_t *s, bool reset);

// Test builds (`wormbench` harness command): the time of each mode on the module, on core 0,
// `blocks` blocks of 32 frames at `speed`; only mode `only` if >= 0
void worm_bench(int blocks, float speed, int only);

#ifdef __cplusplus
}
#endif
