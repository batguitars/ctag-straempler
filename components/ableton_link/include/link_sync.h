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

#ifdef __cplusplus
}
#endif
