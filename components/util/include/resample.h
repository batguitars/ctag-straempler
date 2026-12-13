#pragma once
#include <stdint.h>

/*
 * Streaming sample rate conversion of 16 bit stereo audio (interleaved L/R) by 4-point
 * Lagrange (cubic) interpolation. The state carries over from block to block, so a
 * stream converted in blocks (e.g. one MP3 frame at a time) has no seams.
 *
 * Error for a full-scale sine (measured): -85 dB at a fiftieth of the input rate (1 kHz
 * from 48 kHz), -48 dB at a tenth (5 kHz), -26 dB at a fifth (10 kHz). Linear
 * interpolation, for comparison: -53, -25 and -14 dB. MP3
 * previews have little energy that high, and decoding does not run in real time, so this
 * is a fair trade for a few multiplications per sample.
 */
typedef struct {
    uint64_t step;          /* input frames per output frame, 32.32 fixed point */
    int64_t pos;            /* next output position, 32.32, counted from hist[2] (>= -1) */
    int16_t hist[3][2];     /* the last three input frames of the previous blocks */
} resampler_t;

void resampler_init(resampler_t *r, int in_rate, int out_rate);

/* the most output frames resampler_process can produce from in_frames input frames */
int resampler_max_out(const resampler_t *r, int in_frames);

/* converts in_frames frames from in to out (room for out_cap frames, at least
 * resampler_max_out(r, in_frames)); returns the number of frames written. The output
 * lags one input frame behind: resampler_finish gives the rest at the end. */
int resampler_process(resampler_t *r, const int16_t *in, int in_frames, int16_t *out, int out_cap);

/* the output still held back at the end of the stream (room for resampler_max_out(r, 2)) */
int resampler_finish(resampler_t *r, int16_t *out, int out_cap);
