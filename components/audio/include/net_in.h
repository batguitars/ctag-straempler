// net_in.h: sound that comes in packets over the network (Link Audio), as a stream for the audio task.
// One task puts packets in, the audio task takes blocks out. What the packets come early or late by is
// taken up by `target` frames in hand; the sender's clock is followed by playing a little faster or slower
// (0.2 % at the most: 3.5 cents).
// By the beats: packets that say which beat they begin at are played so many beats after it, by the module's own.
#pragma once
#ifdef __cplusplus
#include <atomic>
using std::atomic_uint;             // (the same word as C's)
#else
#include <stdatomic.h>
#endif
#include <stdbool.h>
#include <stdint.h>

// where a beat is in the stream. Beats: millionths, round after NET_IN_ROUND beats (as BEATS_ROUND, tempo.h)
#define NET_IN_ROUND 192
#define NET_IN_MARKS 128                // a power of 2; the store has them at even distances
// the store is in pieces, so that it fits between what else is in memory: frames of each, and room for the first
// ones of the next (they are read in fours)
#define NET_IN_PIECE 8192
#define NET_IN_GUARD 4
#define NET_IN_PIECE_BYTES ((NET_IN_PIECE + NET_IN_GUARD) * 4)
#define NET_IN_PIECES 36                // 6.7 s: a bar at 40 BPM
typedef struct { uint32_t at; int32_t beat; float per; } net_in_mark_t;     // frame, its beat, frames a beat

typedef struct {
    int16_t *piece[NET_IN_PIECES];      // stereo frames
    uint32_t pieces, size;      // of them; frames in all
    uint32_t every;             // frames from mark to mark, or a little more
    uint32_t target;            // frames in hand
    atomic_uint w, r;           // frames put in, taken out
    atomic_uint rate;           // the packets'
    // who puts in
    uint64_t next;              // the number of the next packet
    bool begun;
    bool has_beat;              // the next packet's:
    int32_t beat;
    float per;
    int32_t next_beat;          // the one that is due after the last packet's, as the sender counts
    uint32_t steady;            // frames since its beats last went back
    bool lost_beat;             // they go back again and again: by the module's own,
    int32_t own;                // this one,
    float lag;                  // so many frames behind `now` (less than 0: ahead of it)
    bool lag_known;
    net_in_mark_t *marks;       // NET_IN_MARKS of them, or NULL: by the time only
    atomic_uint marked;         // so many so far
    atomic_uint lost, dropped;  // packets that did not come; that found no room
    // the audio task
    float frac, avg;            // of a frame; in hand, on the average
    bool plays;
    float beats;                // so many late; 0: `target` frames in hand
    float late, off;            // as played (twice or half as many, if they do not fit); frames behind that place
    int32_t now;                // the module's beat
    uint32_t found;             // the mark last played by
    uint8_t turn, far;
    atomic_uint gaps;           // times it ran dry
} net_in_t;

// piece: so many, NET_IN_PIECE_BYTES each. (After 2^32 frames, 24 hours, the count of frames wraps: begin anew before)
void net_in_init(net_in_t *n, int16_t *const *piece, int pieces, uint32_t target);
int net_in_pieces(float beats, float per);  // enough for a sound so many beats late, with so many frames a beat
bool net_in_holds(int pieces, float beats, float per);
void net_in_by_beats(net_in_t *n, net_in_mark_t *marks, float beats);       // (after net_in_init)
// the next packet begins at this beat (millionths), with so many frames a beat
void net_in_beat(net_in_t *n, int64_t beat, float per);
// the audio task, before a block: the module's beat; nobody takes a block: the oldest goes
void net_in_now(net_in_t *n, int beat, float part);
void net_in_skip(net_in_t *n);
// a packet: its number in the stream (a gap in the numbers is filled with as much silence), interleaved samples
void net_in_put(net_in_t *n, uint64_t count, const int16_t *x, uint32_t frames, int channels, uint32_t rate);
// a note begins: if nobody took any for a while, on with the newest (the audio task)
void net_in_note(net_in_t *n);
// n_frames at 44100 Hz, full scale 1.0; false: silence (nothing there, or it fills up)
bool net_in_get(net_in_t *n, float *left, float *right, int n_frames);

// ---- audio.c: what Source > Link plays (NULL: nothing, any more); vid 0, 1: that voice plays it whatever its Source, -1: none
void audioLiveIn(int vid, net_in_t *from);
