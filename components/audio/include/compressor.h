// Effects > Compressor: on the whole mix, before the output. One knob (Amount: threshold, ratio and the loudness made up go together), Mix
// (the untouched sound beside it) and Duck (a voice's trigger or the beat pushes the rest down). The gain is found once a block and
// glides over it, so that it costs little. comp_block alone is for any stereo signal
#pragma once
#include <stdbool.h>
#include "audio_types.h"

typedef struct {
    float amount, mix, duck;        // as they are now: they glide to what is set
    float less;                     // the reduction, dB
    float gain, open;               // at the last block's end: the compressor's, and what the duck lets through
    float x, down;                  // the duck: its way back, 0 to 1; how far down it is
} comp_t;

void comp_init(comp_t *c);
// s: interleaved, frames of it. keep: what is in s and is not ducked (or NULL). hit: the duck begins; back: a block's part of its way back
void comp_block(comp_t *c, float amount, float mix, float duck, float *s, const float *keep, int frames, bool hit, float back);

// a voice's: l and r (NULL: mono), n frames up to a block; env: what their level counts times (what comes after, or came before and is not to count). amount 0 and gain 1: need not be called
void comp_voice(comp_t *c, float amount, float mix, float *l, float *r, int n, float env);

// the main one
int comp_main_keeps(const comp_data_t *d);          // the voice whose own sound is wanted (0, 1): its trigger does not duck itself; -1: none
void comp_main(const comp_data_t *d, float *sum, const float *own, int frames, int at, float bpm);   // at: as deck_block's DECK_AT_*
float comp_main_reduction(void);                    // the most since it was asked last, in dB (for the page)
