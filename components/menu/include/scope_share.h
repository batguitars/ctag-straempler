#pragma once
#include <stdbool.h>
#include <stdint.h>

// The live waveforms' share of core 0. They are drawn above the web server, below the WORM and the
// Macro Osc. With two heavy WORMs two waveforms took all that these left: nothing below got any time, for
// minutes (measured 2026-12-24). So a frame that took long, as the core is busy, is followed by a rest as
// long; the voice that was drawn longer ago comes next.
#define SCOPE_QUICK_US 40000        // a frame on a free core takes about half of it: no rest

typedef struct {
    int64_t rest_until, drawn[2];
    bool waits[2];                  // its frame came in a rest
} scope_share_t;

// a frame of vid's is there; on: which voices sound. The voice to draw now, -1: none
static inline int scope_share_next(scope_share_t *s, int vid, const bool on[2], int64_t now)
{
    if (!on[vid]) {                 // its last one, the flat line: no other will come
        s->waits[vid] = false;
        return vid;
    }
    if (now < s->rest_until) {
        s->waits[vid] = true;
        return -1;
    }
    const int other = 1 - vid;
    int draw = vid;
    if (s->waits[other] && on[other] && s->drawn[other] < s->drawn[vid]) {
        draw = other;
        s->waits[vid] = true;
    }
    s->waits[draw] = false;
    return draw;
}

static inline void scope_share_drawn(scope_share_t *s, int vid, int64_t from, int64_t now)
{
    s->drawn[vid] = now;
    if (now - from > SCOPE_QUICK_US) s->rest_until = now + (now - from);
}
