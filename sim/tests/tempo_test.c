// The clock at a CV jack and the note values (components/audio/tempo.c)
#include "tempo.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int failed;
static void check(int ok, const char *what, double got)
{
    printf("%s %s (%.2f)\n", ok ? "ok   " : "FAIL ", what, got);
    if (!ok) failed++;
}

static double t_ms, next_ms;        // the time, and when the next pulse comes
static int moves;                   // how often the tempo changed

// secs of a clock at bpm; each pulse pulse_ms long, up to jitter_ms early or late
static void run(clock_in_t *c, double bpm, int pulses, double secs, double pulse_ms, double jitter_ms, int leave_out)
{
    const double step = 60000.0 / bpm / pulses, end = t_ms + secs * 1000;
    double from = -1e9;
    if (next_ms < t_ms) next_ms = t_ms;
    double due = next_ms;
    int k = 0;
    while (t_ms < end) {
        if (t_ms >= due) {
            if (++k != leave_out) from = due;
            next_ms += step;
            due = next_ms + jitter_ms * (2.0 * rand() / RAND_MAX - 1.0);
        }
        const float was = c->bpm;
        clock_in_block(c, t_ms - from < pulse_ms ? 4095 : 2048 + rand() % 21 - 10, pulses);
        moves += c->bpm != was;
        t_ms += CLOCK_BLOCK_MS;
    }
}

int main(void)
{
    static const int ppb[] = {1, 2, 4, 24};
    static const double tempi[] = {21, 60, 97.3, 120, 174, 295};
    char what[96];
    clock_in_t c;
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 6; k++) {
            clock_in_reset(&c);
            run(&c, tempi[k], ppb[i], 12, ppb[i] == 24 ? 2 : 10, 0, 0);
            moves = 0;
            run(&c, tempi[k], ppb[i], 20, ppb[i] == 24 ? 2 : 10, 0, 0);
            snprintf(what, sizeof(what), "%d a beat at %.1f: followed, and still (%d changes)", ppb[i], tempi[k], moves);
            check(c.running && fabs(c.bpm - tempi[k]) < 0.0003 * tempi[k] && moves <= 2, what, c.bpm);
        }
    clock_in_reset(&c);
    run(&c, 120, 4, 6, 5, 1, 0);
    moves = 0;
    run(&c, 120, 4, 30, 5, 1, 0);
    check(fabs(c.bpm - 120) < 0.05, "pulses up to 1 ms early or late", c.bpm);
    check(moves < 6, "and few changes in 30 s", moves);
    // small steps, as when a clock's knob turns: there soon, exact a little later
    static const double turns[] = {120.5, 121, 123, 124, 119, 119.9};
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 6; k++) {
            clock_in_reset(&c);
            run(&c, 120, ppb[i], 20, ppb[i] == 24 ? 2 : 10, 0.3, 0);
            run(&c, turns[k], ppb[i], 4, ppb[i] == 24 ? 2 : 10, 0.3, 0);
            const float soon = c.bpm;
            run(&c, turns[k], ppb[i], 21, ppb[i] == 24 ? 2 : 10, 0.3, 0);
            snprintf(what, sizeof(what), "%d a beat, 120 to %.1f: %.2f after 4 s, then exact", ppb[i], turns[k], soon);
            check(fabs(soon - turns[k]) < 0.6 && fabs(c.bpm - turns[k]) < 0.05, what, c.bpm);
        }
    clock_in_reset(&c);
    run(&c, 120, 4, 20, 5, 0, 0);
    run(&c, 90, 4, 3, 5, 0, 0);
    check(fabs(c.bpm - 90) < 0.6, "another tempo, 3 s later", c.bpm);
    moves = 0;
    run(&c, 90, 4, 5, 5, 0, 7);
    check(fabs(c.bpm - 90) < 0.6 && moves <= 1, "a pulse left out changes nothing", c.bpm);
    for (int i = 0; i < 6000; i++) clock_in_block(&c, 2048, 4);
    t_ms += 6000 * CLOCK_BLOCK_MS;
    check(!c.running && fabs(c.bpm - 90) < 0.6, "stopped: noticed, the tempo kept", c.bpm);
    run(&c, 140, 4, 3, 5, 0, 0);
    check(c.running && fabs(c.bpm - 140) < 0.9, "started again at another", c.bpm);
    clock_in_reset(&c);
    for (int i = 0; i < 20000; i++) clock_in_block(&c, 2048 + rand() % 200, 1);
    check(!c.running && c.bpm == 0, "no clock from a jack's noise", c.bpm);

    check(fabs(tempo_note_ms(6, 120) - 250) < 0.01, "1/8 at 120: 250 ms", tempo_note_ms(6, 120));
    check(fabs(tempo_note_ms(8, 120) - 375) < 0.01, "1/8 dotted at 120: 375 ms", tempo_note_ms(8, 120));
    check(fabs(tempo_note_ms(4, 120) - 500 / 3.0) < 0.01, "1/8 triplet at 120: 167 ms", tempo_note_ms(4, 120));
    check(tempo_note_ms(0, 120) == 0, "off: none", 0);
    // ---- a timeline from outside (Ableton Link): with it at once, then never backwards, back within a beat after a jump
    {
        beat_t b = {0};
        double at = 190.3, off = 0, back = 0, was = at, late = 0;
        for (int i = 0; i < 200000; i++) {
            const double bpm = i < 100000 ? 126.5 : 90, step = bpm * CLOCK_BLOCK_MS / 60000;
            if (i == 150000) at += 0.4;
            beat_follow(&b, (float)fmod(at, BEATS_ROUND), bpm);
            const double got = b.beat + b.part, d = fabs(remainder(got - at, BEATS_ROUND)), on = remainder(got - was, BEATS_ROUND);
            if (i < 150000 || i > 152000) off = fmax(off, d);
            if (i > 150000 && d > 0.01) late = (i - 150000) * step;
            back = fmin(back, on);
            was = got;
            at += step;
        }
        check(off < 0.004, "Link's beats: never further off than this part of one", off);
        check(back >= 0, "they never go back", back);
        check(late > 0.3 && late < 1.5, "a jump of 0.4 beats is made up in this many", late);
    }
    int bad = 0;
    for (int n = 1; n < TEMPO_NOTES; n++)
        for (int b = TEMPO_MIN; b <= TEMPO_MAX; b++) {
            const double ms = tempo_note_ms(tempo_note_played(n, b, 1500), b), full = tempo_note_ms(n, b), h = log2(full / ms);
            bad += ms < 5 || ms > 1500.01 || fabs(h - round(h)) > 0.001 || (full <= 1500 && ms != full);
        }
    check(bad == 0, "every note at every tempo fits 1.5 s, halved until it does", bad);
    return failed != 0;
}
