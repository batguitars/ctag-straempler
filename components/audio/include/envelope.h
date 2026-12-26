#pragma once
#include <stdint.h>

// The envelopes (Play > Envelopes): sources of the CV Matrix after the LFOs, not tied to a voice. On a
// voice's Volume one is worked out sample by sample and the setting is its loudest point; elsewhere it
// goes from the setting up (amount negative: down), once a block.
// For more of them change ENVS: what follows LFOS in lfo.h follows this too, but for their destinations
#define ENVS 4

// what starts one, beside the matrix's Env n Trigger. A voice's: its notes, as its trigger input, On/off,
// the matrix's trigger and Rec's Play make them
enum { ENV_BY_V1 = 0, ENV_BY_V2, ENV_BY_BOTH, ENV_BY_MATRIX, ENV_TRIGGERS };    // saved in presets

typedef struct {            // the menu's settings; no gaps: compared as bytes
    uint16_t attack, decay, release;    // ms
    uint8_t sustain;        // 0 to 100 %
    uint8_t trigger;        // ENV_BY_...
} env_data_t;

void env_defaults(env_data_t *d, int k);
const char *env_trigger_name(int trigger);
int env_ms_step(int ms, int steps);     // the next times up or down in the table (1 ms to 10 s)
