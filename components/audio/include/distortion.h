#pragma once
#include <stdbool.h>
#include <stdint.h>

// A voice's distortion (Play > Voice > Distortion), after its volume and before its filter.
enum { DIST_OFF = 0, DIST_SOFT, DIST_WARM, DIST_FOLD, DIST_CRUSH, DIST_TYPES };  // presets store these

// Drive in the menu's steps: 0 to 255 as ever (1.00 to 5.00, linear), on to 20.0 at 330
// and 100.0 at 410 (each step the same ratio)
#define DIST_DRIVE_MAX 410
float dist_gain(float step);

// Crush's Bits: 0 follows Drive (12 bits down to 3 at Drive 20), else 1 to DIST_BITS_MAX
#define DIST_BITS_MAX 16
// Crush's sample rate in Hz at this Drive step; Snap: a whole fraction of 44.1 kHz
float dist_crush_rate(float step, bool snap);

// Soft, Warm and Fold run at twice the sample rate: the input doubled with a halfband filter,
// the curve on both samples, filtered back down (DIST_HB_TAPS taps a side; 9 samples late)
#define DIST_HB_TAPS 5
#define DIST_HIST (2 * DIST_HB_TAPS - 1)    // the samples before a block each stage needs

typedef struct {
    int type;
    float step;
    bool keep_level;
    int bits;
    bool snap;
    float gain, level;          // before and after the curve
    float dry, dry_to;          // Mix: the clean signal's share, as late as the distorted one; where it glides to
    float env[2];               // Warm: the signal's peaks, its curve shifts with them
    float wb0[2], wbase0[2], wslope0[2];   // Warm: soft(bias) worked out at the bias wb0, its slope
    float hp1[2], hp2[2];       // Warm: the 40 Hz high-pass of its asymmetric part (state)
    // the oversampling: per channel, the last inputs and the curve's last doubled even samples
    float xh[2][DIST_HIST], eh[2][DIST_HIST];
    // Crush: the value held until phase reaches 1 (Snap: count reaches hold_n), taken at the
    // crossing's own time (between two samples) and its steps smoothed over two samples (a
    // polyBLEP: the output one sample late); Snap holds whole samples, hard, as old samplers did
    float held[2], xp[2], next[2];
    float phase, phase_inc, steps, step_size;
    int hold_n, count;
} dist_t;

void dist_init(void);         // once, at start-up: Keep Level's table
// the settings for the next block (cheap when nothing changed, or only the Drive: a CV)
void dist_set(dist_t *d, int type, float step, bool keep_level, int bits, bool snap);
// Mix, 0 (clean) to 1 (all distorted, as a zeroed dist_t); before dist_set
static inline void dist_mix(dist_t *d, float mix) { d->dry_to = 1.0f - mix; }
void dist_reset(dist_t *d);   // a new note: the last one's history forgotten
// n samples of both channels, or of a mono voice, in place
void dist_block(dist_t *d, float *l, float *r, int n);
void dist_block_mono(dist_t *d, float *x, int n);
// one sample (the tools)
float dist_run_mono(dist_t *d, float x);
