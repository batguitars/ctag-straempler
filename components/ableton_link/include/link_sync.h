// Ableton Link: the tempo and the beats shared with other Link apps in the network (Live, ...).
// Off it costs nothing: its library, tasks and sockets are there from the first time it is turned on.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool on;
    int peers;              // others in the session
    float bpm;              // the session's
    float beat;             // now, of a bar of 4
    unsigned late_ms;       // the longest its own task has waited too long (core 0 was busy)
} link_status_t;

// UI task. bpm: the tempo to begin with; false: no memory for it
bool link_set(bool on, float bpm);
void link_tempo(float bpm);         // the tempo was turned here: for all in the session
void link_status(link_status_t *s);

// ---- Link Audio: a channel of another device (Live 12.4, Move, ...) as a voice's source
typedef struct {
    int channels;               // offered in the session
    char from[64];              // the one taken: "device / channel"; "": none
    bool on;                    // one is taken
    int voice;                  // 0, 1: for this voice whatever its Source; -1: for those with Source > Link
    unsigned packets, frames, rate, chans;      // that came; the last one's
    unsigned lost, dropped, gaps;               // net_in.h
    float ms;                                   // in hand
    float beats, off_ms;                        // by the beats: so many late; off that place
} link_audio_status_t;
void link_audio_status(link_audio_status_t *s);
// the name of channel i ("device / channel"); false: there is none
bool link_audio_channel(int i, char *name, int size);
// takes channel i for voice vid (0, 1; -1: the voices with Source > Link), target_ms in hand, or -1, -2, -4: played so many beats late (4: a bar), on the module's beats (half as many, if there is no memory); i -1: none any more. false: no such channel, Link is off, no memory
bool link_audio_take(int i, int vid, int target_ms);
// it is played fewer beats late than was asked for, and by now there is memory for all of them: take it again
bool link_audio_grow(void);

#ifdef __cplusplus
}
#endif
