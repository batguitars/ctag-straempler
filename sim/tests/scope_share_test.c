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

// busy: the part of the core above the screen; stop: voice 1 stops sounding after 10 s; notes: both sound for 100 ms,
// then not for 50. rule: with the share or without
static float run(float busy, bool stop, bool notes, bool rule, int frames[2], int *last_flat)
{
    scope_share_t s = {0};
    int64_t now = 0, posted[2] = {-POST_US, -POST_US + 1000}, drawing = 0;
    bool on[2] = {true, true}, flat[2] = {false, false}, shown_on[2] = {false, false};
    frames[0] = frames[1] = 0;
    for (int64_t t = 0; now < 20000000; ) {
        for (; t <= now; t += 1000)
            for (int k = 0; k < 2; k++) {   // (audio.c scope_push)
                const bool sounds = notes && t < 19000000 ? (t + k * 40000) % 150000 < 100000 : !notes && !(stop && k == 1 && t >= 10000000);
                if (on[k] && !sounds) flat[k] = true;
                on[k] = sounds;
            }
        int vid = -1;
        for (int k = 0; k < 2; k++) {       // the frame that waits longest
            const bool due = (on[k] || flat[k]) && now - posted[k] >= POST_US;
            if (due && (vid < 0 || posted[k] < posted[vid])) vid = k;
        }
        if (vid < 0) { now += 1000; continue; }
        posted[vid] = now;
        flat[vid] = false;
        const int draw = rule ? scope_share_next(&s, vid, now) : vid;
        if (draw != vid && !on[vid]) flat[vid] = true;      // (audioScopeFlat)
        if (draw >= 0 && !on[draw]) flat[draw] = false;
        if (draw < 0) continue;
        const int64_t from = now, took = CPU_US / (1.0f - busy);
        shown_on[draw] = on[draw];
        now += took;
        drawing += took;
        frames[draw]++;
        scope_share_drawn(&s, draw, from, now);
    }
    *last_flat = shown_on[0] == on[0] && shown_on[1] == on[1];     // what the screen shows at the end is so
    return (1.0f - busy) * (1.0f - (float)drawing / now);
}

int main(void)
{
    int f[2], flat;
    float left = run(0.0f, false, false, true, f, &flat);
    check(f[0] >= 95 && f[1] >= 95, "a free core: every frame", left, f);
    left = run(0.80f, false, false, false, f, &flat);
    check(left < 0.01f, "(without the rule: nothing left)", left, f);
    left = run(0.80f, false, false, true, f, &flat);
    check(left > 0.05f && f[0] > 45 && f[1] > 45 && f[0] - f[1] < 4 && f[1] - f[0] < 4, "two heavy WORMs: a tenth stays", left, f);
    left = run(0.90f, false, false, true, f, &flat);
    check(left > 0.015f && f[0] > 15 && f[1] > 10, "heavier still", left, f);
    left = run(0.80f, true, false, true, f, &flat);
    check(flat && f[0] > f[1] + 15, "a voice that stops: its flat line", left, f);
    left = run(0.80f, false, true, true, f, &flat);
    check(flat && left > 0.05f && f[0] > 40 && f[1] > 40, "short notes on both, then silence", left, f);
    left = run(0.0f, false, true, true, f, &flat);
    check(flat && left > 0.5f && f[0] > 60, "short notes on a free core", left, f);
    printf("%d failed\n", failed);
    return failed != 0;
}
