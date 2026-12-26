// net_in.h: sound that comes in packets over the network (Link Audio), as a stream for the audio task.
// One task puts packets in, the audio task takes blocks out. What the packets come early or late by is
// taken up by `target` frames in hand; the sender's clock is followed by playing a little faster or slower
// (0.2 % at the most: 3.5 cents).
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int16_t *buf;               // stereo frames
    uint32_t size;              // of them, a power of 2
    uint32_t target;            // frames in hand
    atomic_uint w, r;           // frames put in, taken out
    atomic_uint rate;           // the packets'
    // who puts in
    uint64_t next;              // the number of the next packet
    bool begun;
    atomic_uint lost, dropped;  // packets that did not come; that found no room
    // the audio task
    float frac, avg;            // of a frame; in hand, on the average
    bool plays;
    atomic_uint gaps;           // times it ran dry
} net_in_t;

// buf: size frames of stereo; size a power of 2
void net_in_init(net_in_t *n, int16_t *buf, uint32_t size, uint32_t target);
// a packet: its number in the stream (a gap in the numbers is filled with as much silence), interleaved samples
void net_in_put(net_in_t *n, uint64_t count, const int16_t *x, uint32_t frames, int channels, uint32_t rate);
// n_frames at 44100 Hz, full scale 1.0; false: silence (nothing there, or it fills up)
bool net_in_get(net_in_t *n, float *left, float *right, int n_frames);
