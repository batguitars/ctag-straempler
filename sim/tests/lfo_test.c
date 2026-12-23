// The LFOs and the beats they follow (components/audio/lfo.c, tempo.c)
#include "lfo.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int failed;
static void check(int ok, const char *what, double got)
{
    printf("%s %s (%.4f)\n", ok ? "ok   " : "FAIL ", what, got);
    if (!ok) failed++;
}

#define BLOCKS(s) ((int)((s) * 1000.0 / CLOCK_BLOCK_MS + 0.5))

// cycles begun in secs, and the values' range
static int run(lfo_t *l, const lfo_data_t *d, beat_t *b, float bpm, double secs, float *lo, float *hi)
{
    int begun = 0;
    *lo = 9;
    *hi = -9;
    for (int i = 0; i < BLOCKS(secs); i++) {
        beat_block(b, NULL, 1, bpm);
        const float was = l->phase, v = lfo_block(l, d, b, false);
        begun += l->phase < was - 0.5f;
        if (i < 20) continue;               // (glides to its first value)
        if (v < *lo) *lo = v;
        if (v > *hi) *hi = v;
    }
    return begun;
}

int main(void)
{
    char what[120];
    lfo_data_t d;
    beat_t b = {0};
    float lo, hi;
    for (int shape = 0; shape < LFO_SHAPES; shape++)
        for (int uni = 0; uni < 2; uni++) {
            lfo_t l = {0};
            lfo_defaults(&d);
            d.shape = shape;
            d.unipolar = uni;
            d.hz100 = 200;
            const int n = run(&l, &d, &b, 120, 60.2, &lo, &hi);
            snprintf(what, sizeof(what), "%s, %s, 2 Hz: %d cycles in a minute, %.2f to %.2f", lfo_shape_name(shape),
                     uni ? "unipolar" : "bipolar", n, lo, hi);
            const float bottom = uni ? 0.0f : -1.0f;
            check(n == 120 && lo >= bottom - 0.002f && lo < bottom + 0.06f && hi <= 1.002f && hi > 0.94f, what, n);
        }
    // a unipolar sine begins at its lowest, a bipolar one in its middle, going up
    for (int uni = 0; uni < 2; uni++) {
        lfo_t l = {0};
        lfo_defaults(&d);
        d.unipolar = uni;
        lfo_block(&l, &d, &b, true);
        float v = 0;
        for (int i = 0; i < 25; i++) v = lfo_block(&l, &d, &b, false);
        check(v > 0.0f && v < 0.13f, uni ? "unipolar: from 0 up" : "bipolar: from the middle up", v);
    }
    // by the clock: a cycle each so many beats
    static const int divs[] = {0, 2, 3, LFO_DIV_BEAT, 6, 7, 9, 11};
    for (int i = 0; i < 8; i++) {
        lfo_t l = {0};
        memset(&b, 0, sizeof(b));
        lfo_defaults(&d);
        d.clocked = 1;
        d.div = divs[i];
        const int n = run(&l, &d, &b, 120, 96.02, &lo, &hi);    // 192 beats
        const int want = (int)(192 / lfo_div_beats(divs[i]) + 0.5);
        snprintf(what, sizeof(what), "%s at 120: %d cycles in 192 beats", lfo_div_name(divs[i]), want);
        check(n == want, what, n);
    }
    // a clock at a jack: after an hour still on its pulse (its tempo is only known to a part)
    clock_in_t c;
    clock_in_reset(&c);
    memset(&b, 0, sizeof(b));
    lfo_t l = {0};
    lfo_defaults(&d);
    d.clocked = 1;
    d.div = 7;                              // /4
    const double bpm = 123.37, pulse = 60000.0 / bpm / 4;
    double worst = 0, back = 0;
    int after = 0;
    for (int i = 0; i < BLOCKS(3600); i++) {
        const double t = i * CLOCK_BLOCK_MS;
        clock_in_block(&c, fmod(t, pulse) < 5 ? 4095 : 2048, 4);
        const double was = b.beat + b.part;
        beat_block(&b, &c, 4, c.bpm > 0 ? c.bpm : 120);
        const double now = b.beat + b.part;
        lfo_block(&l, &d, &b, false);
        if (t < 5000) continue;
        if (now < was && now > 1) back = was - now;
        const double due = fmod(t / (60000.0 / bpm), 4.0) / 4.0;
        double off = fabs(l.phase - due);
        if (off > 0.5) off = 1 - off;
        if (off > worst) worst = off;
        after = i;
    }
    snprintf(what, sizeof(what), "an hour on a clock of %.2f BPM, /4: never further off than (of a cycle)", bpm);
    check(after > 0 && worst < 0.004, what, worst);
    check(back == 0, "and never backwards", back);
    // stopped, it goes on; started again, its first pulse is beat 0
    for (int i = 0; i < 9000; i++) { clock_in_block(&c, 2048, 4); beat_block(&b, &c, 4, c.bpm); lfo_block(&l, &d, &b, false); }
    const float idle = b.beat + b.part;
    for (int i = 0; i < 300; i++) { clock_in_block(&c, 2048, 4); beat_block(&b, &c, 4, c.bpm); }
    check(!c.running && fabs(b.beat + b.part - idle) > 0.3, "the clock stopped: the beats go on", b.beat + b.part);
    const int wait = 400;
    for (int i = 0; i < BLOCKS(6); i++) {
        const double t = (i - wait) * CLOCK_BLOCK_MS;
        clock_in_block(&c, t >= 0 && fmod(t, pulse) < 5 ? 4095 : 2048, 4);
        beat_block(&b, &c, 4, c.bpm);
    }
    const double due = (BLOCKS(6) - 1 - wait) * CLOCK_BLOCK_MS / (60000.0 / bpm);
    check(fabs(b.beat + b.part - due) < 0.02, "started again: counted from its first pulse", b.beat + b.part - due);
    // a trigger begins the cycle, by Hz and by the clock
    for (int clocked = 0; clocked < 2; clocked++) {
        lfo_defaults(&d);
        d.clocked = clocked;
        d.div = 7;
        for (int i = 0; i < 333; i++) { beat_block(&b, NULL, 1, 120); lfo_block(&l, &d, &b, false); }
        beat_block(&b, NULL, 1, 120);
        lfo_block(&l, &d, &b, true);
        check(l.phase == 0.0f, clocked ? "restarted by a trigger, on the clock" : "restarted by a trigger, by Hz", l.phase);
    }
    // Phase: two at one speed, however they were before; by the clock; from a trigger
    for (int how = 0; how < 3; how++) {
        lfo_t two[2] = {{.pos = 0.31f}, {.pos = 0.77f}};
        lfo_data_t set[2];
        float out[2];
        memset(&b, 0, sizeof(b));
        for (int k = 0; k < 2; k++) {
            lfo_defaults(&set[k]);
            set[k].clocked = how == 1;
            set[k].div = 7;
            set[k].restart = how == 2;
        }
        set[1].phase = 90 / LFO_PHASE_DEG;
        double off = 0;
        for (int i = 0; i < BLOCKS(20); i++) {
            beat_block(&b, NULL, 1, 120);
            lfo_block_all(two, set, 2, &b, how == 2 && i == 700, out);
            double by = two[1].phase - two[0].phase;
            if (by < 0) by += 1;
            if (i > 710 && fabs(by - 0.25) > off) off = fabs(by - 0.25);
        }
        check(off < 1e-4, how == 0 ? "90 degrees apart, by Hz" : how == 1 ? "90 degrees apart, by the clock" : "90 degrees apart, from a trigger", off);
    }
    // the speeds the encoder goes through: round, and the same down as up
    int bad = 0, n = 0;
    for (int h = LFO_HZ_MIN; h < LFO_HZ_MAX; n++) {
        const int up = lfo_hz_step(h, 1);
        bad += up <= h || lfo_hz_step(up, -1) != h;
        h = up;
    }
    check(bad == 0 && n < 260, "Hz: every step up is undone by one down", n);
    // a sine is one
    lfo_defaults(&d);
    memset(&l, 0, sizeof(l));
    double err = 0;
    for (int i = 0; i < BLOCKS(3); i++) {
        const float v = lfo_block(&l, &d, &b, false);
        const double e = fabs(v - sin(2 * M_PI * (l.phase - 0.00135)));     // (the glide's delay)
        if (i > 50 && e > err) err = e;
    }
    check(err < 0.003, "the sine's shape", err);
    return failed != 0;
}
