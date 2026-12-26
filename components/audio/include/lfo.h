#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "tempo.h"

// The LFOs (Play > LFOs): sources of the CV Matrix after the 8 CVs, worked out once a block.
// For more of them change LFOS: the audio, the menus, the matrix and the presets follow it. One costs
// a value a block (a destination finds its source without a search) and about 40 bytes.
#ifndef LFOS
#define LFOS 8
#endif

enum { LFO_SINE = 0, LFO_TRIANGLE, LFO_SAW_UP, LFO_SAW_DOWN, LFO_SQUARE, LFO_RANDOM, LFO_SHAPES };    // saved in presets
#define LFO_HZ_MIN 1                    // in 1/100 Hz
#define LFO_HZ_MAX 3000
#define LFO_DIVS 12                     // saved in presets: x8 to /64
#define LFO_DIV_BEAT 4                  // one cycle a beat
#define LFO_PHASE_DEG 5
#define LFO_PHASES (360 / LFO_PHASE_DEG)

typedef struct {                        // the menu's settings; no gaps: compared as bytes
    uint8_t shape;
    uint8_t clocked;                    // 1: div, of the tempo's beat; 0: hz100
    uint8_t unipolar;                   // 1: 0 to +1; 0: -1 to +1
    uint8_t restart;                    // 0: runs freely, 1 and 2: that trigger begins its cycle
    uint8_t div;
    uint8_t phase;                      // where in its cycle it begins, in steps of LFO_PHASE_DEG
    uint8_t width;                      // Square's: high for 1 to 99 % of the cycle
    uint8_t chance;                     // 0 to 100 %: that a cycle comes; else it rests (Random: keeps its value)
    uint16_t hz100;
    uint8_t level;                      // 0 to 100 %: how far it goes, before the CV Matrix's amounts
    uint8_t zero;
} lfo_data_t;

typedef struct {
    float pos;                          // the cycle by Hz
    float offs;                         // by the clock: where a trigger restarted it
    float phase;                        // in the cycle, as last played (with the setting's)
    float out;                          // -1 to 1
    float raw;                          // as out, without its glide: for triggers, which it would blur
    float held;                         // Random's
    bool high;                          // Square's last block
    bool rests;                         // this cycle does not come
    uint32_t seed;
} lfo_t;

void lfo_defaults(lfo_data_t *d);
float lfo_block(lfo_t *l, const lfo_data_t *d, const beat_t *beat, bool restart);
// all of them. restart: for each, the bit of trigs that begins its cycle again, 0: none. Those by Hz with
// the same speed and restart run together (else their Phase would say nothing about one another), but for moved's
// (a bit each): their speed is moved. idle: these move nothing: only their place in the cycle goes on, out keeps
// its value (once in use they are where they would have been)
void lfo_block_all(lfo_t *l, const lfo_data_t *d, int n, const beat_t *beat, const uint8_t *restart, unsigned trigs, unsigned moved, unsigned idle, float *out);
const char *lfo_shape_name(int shape);
const char *lfo_div_name(int div);      // "x4", "/16"
float lfo_div_beats(int div);           // a cycle's length
int lfo_hz_step(int hz100, int steps);  // the next speeds up or down, in round numbers
