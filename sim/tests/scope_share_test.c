// The live waveforms' share of core 0 (scope_share.h), on a clock of its own: each voice has a frame every
// 200 ms at most, one waiting at a time (audio.c scope_push); a frame takes CPU_US of the core, longer by what
// the WORM and the Macro Osc, which go before it, take.
#include <stdio.h>
#include "scope_share.h"

#define CPU_US 28000
#define POST_US 200000

static int failed;
static void check(bool ok, const char *what, float left, const int *frames)
{
    printf("%s  %-34s %4.1f %% left below, frames in 20 s: %d and %d\n", ok ? "ok  " : "FAIL", what, 100 * left, frames[0], frames[1]);
    failed += !ok;
}

// busy: the part of the core above the screen; stop: voice 1 stops sounding after 10 s. rule: with the share or without
static float run(float busy, bool stop, bool rule, int frames[2], int *last_flat)
{
    scope_share_t s = {0};
    int64_t now = 0, posted[2] = {-POST_US, -POST_US + 1000}, drawing = 0;
    bool on[2] = {true, true}, was_on[2] = {true, true};
    frames[0] = frames[1] = 0;
    *last_flat = 0;
    while (now < 20000000) {
        if (stop && now >= 10000000) on[1] = false;
        int vid = -1;
        for (int k = 0; k < 2; k++) {       // the frame that waits longest
            const bool due = on[k] ? now - posted[k] >= POST_US : was_on[k];
            if (due && (vid < 0 || posted[k] < posted[vid])) vid = k;
        }
        if (vid < 0) { now += 1000; continue; }
        posted[vid] = now;
        was_on[vid] = on[vid];
        const int draw = rule ? scope_share_next(&s, vid, on, now) : vid;
        if (draw < 0) continue;
        const int64_t from = now, took = CPU_US / (1.0f - busy);
        now += took;
        drawing += took;
        frames[draw]++;
        if (!on[draw]) *last_flat = 1;
        scope_share_drawn(&s, draw, from, now);
    }
    return (1.0f - busy) * (1.0f - (float)drawing / now);
}

int main(void)
{
    int f[2], flat;
    float left = run(0.0f, false, true, f, &flat);
    check(f[0] >= 95 && f[1] >= 95, "a free core: every frame", left, f);
    left = run(0.74f, false, false, f, &flat);
    check(left < 0.01f, "(without the rule: nothing left)", left, f);
    left = run(0.74f, false, true, f, &flat);
    check(left > 0.11f && f[0] > 30 && f[1] > 30 && f[0] - f[1] < 4 && f[1] - f[0] < 4, "two heavy WORMs: half of the rest", left, f);
    left = run(0.90f, false, true, f, &flat);
    check(left > 0.04f && f[0] > 10 && f[1] > 10, "heavier still", left, f);
    left = run(0.74f, true, true, f, &flat);
    check(flat && f[0] > f[1] + 15, "a voice that stops: its flat line", left, f);
    printf("%d failed\n", failed);
    return failed != 0;
}
