// net_in.h: sound that comes in packets over the network (Link Audio), as a stream for the audio task.
// One task puts packets in, the audio task takes blocks out. What the packets come early or late by is
// taken up by `target` frames in hand; the sender's clock is followed by playing a little faster or slower
// (0.2 % at the most: 3.5 cents).
#pragma once
#ifdef __cplusplus
#include <atomic>
using std::atomic_uint;             // (the same word as C's)
#else
#include <stdatomic.h>
#endif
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
// a note begins: if nobody took any for a while, on with the newest (the audio task)
void net_in_note(net_in_t *n);
// n_frames at 44100 Hz, full scale 1.0; false: silence (nothing there, or it fills up)
bool net_in_get(net_in_t *n, float *left, float *right, int n_frames);

// ---- audio.c: from is voice vid's source instead of its own; -1: no voice's. from stays for good (NULL: the one given before)
void audioLiveIn(int vid, net_in_t *from);
