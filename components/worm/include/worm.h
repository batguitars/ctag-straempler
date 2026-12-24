#pragma once
// The WORM's speech cores as a voice engine (README.md), for two voices: vid 0, 1.
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WORM_MODES 64

typedef struct {
    int mode;           // 0 .. WORM_MODES-1
    float x, y, z;      // 0..1: what they do depends on the mode
    float speed;        // 1: as recorded; 0.125 to 4 on the WORM (pitch and time together)
    bool once;          // the phrase one time, then silence until a trigger; false: again and again
    uint32_t extras;    // worm_extras_set's: which text and values go with them
} worm_params_t;

// What some modes have beside X, Y and Z: the text the five Text modes speak, and the values
// (up to 240) of the raw and bend modes, which X and Y set one at a time
#define WORM_TEXT 32
#define WORM_TEXT_DEFAULT "worm speech worm"
#define WORM_VALUES 240
#define WORM_NO_VALUES 255
#define WORM_VALUE_DEFAULT 60       // percent
typedef struct {
    char text[WORM_TEXT + 1];       // ASCII; zeros after its end
    uint8_t load;                   // another number: loaded afresh, all values are set
    uint8_t mode;                   // the values' mode, WORM_NO_VALUES: none edited
    uint8_t value[WORM_VALUES];     // percent, as Y; zeros where there is none
} worm_extras_t;
bool worm_speaks_text(int mode);
int worm_values(int mode);          // how many values it has, 0: none
int worm_value_at(int mode, float x);   // the one that X (0..1) chooses
void worm_value_name(int mode, int i, char *s, int size);
void worm_take(int vid, const worm_extras_t *e);     // (the renderer's, between two worm_render)

void worm_init(void);
// frames of sound at 44.1 kHz, -1..1; trigger: from the start of the phrase or phoneme
void worm_render(int vid, const worm_params_t *p, bool trigger, float *out, int frames);
bool worm_silent(int vid);               // it has said it (once): costs next to nothing
bool worm_plays_once(int mode);          // false: it has no end, `once` changes nothing
const char *worm_mode_name(int mode);
const char *worm_knob(int mode, int k);  // what X, Y, Z (k 0..2) do in it, "": nothing
float worm_max_speed(int mode, bool two);    // the fastest it plays, and with both voices WORMs

// ---- the voice: rendered on the other core, WORM_AHEAD blocks (5.8 ms) ahead, as the Macro
// Osc is. More blocks than it has: SAM works out a whole phrase at its trigger (up to 3.6 ms).
#define WORM_AHEAD 8
#define WORM_AHEAD_TWO 12       // with two voices (8.7 ms): they are rendered in turns
// Starts the render task (core, priority), which sets the cores up; until then, and without it,
// the voice is silent. False: no memory. The simulator starts none: worm_voice_render renders.
bool worm_start_task(int core, int priority);
bool worm_started(void);
void worm_shares_core(const volatile uint32_t *us);     // with this task: the time it takes, summed (the Macro Osc)
// (the audio task's:)
void worm_voice_both(bool two);         // both voices are WORMs
void worm_voice_set(int vid, const worm_params_t *p);
// The menu's: a voice's text and values, taken when the params with this number arrive. Its
// contents make the number, never 0.
uint32_t worm_extras_set(int vid, const worm_extras_t *e);
void worm_voice_trigger(int vid);
bool worm_voice_render(int vid, float *out, int frames);    // false: late, the block silent
// The web server's and the downloads', at each piece they move: WiFi goes before the render task on its
// core, and that time says nothing of what a mode costs. True: a WORM sounds, leave it some time
bool worm_net_busy(void);
int worm_late_run(int vid);                            // late blocks in a row

typedef struct {
    unsigned renders, lates, late_run_max, max_us;
    float avg_us;
    unsigned busy_us;           // the core's time a block, the other task's in it; 0: not known
    float speed;                // what it plays at now: held to what the core has time for
    unsigned stack_free;        // the render task's, at the least (bytes)
} worm_stats_t;
void worm_stats(int vid, worm_stats_t *s, bool reset);

// Test builds (`wormbench` harness command): the time of each mode on the module, on core 0,
// `blocks` blocks of 32 frames at `speed`; only mode `only` if >= 0
void worm_bench(int blocks, float speed, int only);
void worm_busy_max(int us);              // `wormbusy`: the core's time a block that holds the speed; 0: as built
void worm_bench_pair(int blocks, float speed, int only, int other, int turn);  // two voices

#ifdef __cplusplus
}
#endif
