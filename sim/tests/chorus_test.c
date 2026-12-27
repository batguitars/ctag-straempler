// The chorus: silent until it is sent to; its pitch swings by what Rate and Depth say; Width 0 mono, 100 opposite; no clicks on, off or
// when it is turned; loud sums do not wrap round
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "chorus.h"

#define F 32
#define RATE 44100.0
static int failed;
static void check(bool ok, const char *what, double a, double b)
{
    printf("%s  %s (%.4g, %.4g)\n", ok ? "ok  " : "FAIL", what, a, b);
    if (!ok) failed++;
}
static float in[2 * F], out[2 * F];
static long t;
static void block(const chorus_data_t *d, double level, double hz)
{
    const double g = chorus_send(d, 0);         // (the send as the firmware has it: with its gain, none while it is off)
    for (int i = 0; i < F; i++, t++) in[2 * i] = in[2 * i + 1] = g * level * sin(2 * M_PI * hz * t / RATE);
    memset(out, 0, sizeof(out));
    chorus_process(d, in, out, F);
}
// the frequency of a channel by its upward crossings over ms
static double pitch(const chorus_data_t *d, int side, int ms, double *low, double *high)
{
    double last = -1, was = 0;
    long k = 0;
    *low = 1e9, *high = 0;
    for (int b = 0; b < ms * RATE / 1000 / F; b++) {
        block(d, 0.5, 1000);
        for (int i = 0; i < F; i++, k++) {
            const double x = out[2 * i + side];
            if (was < 0 && x >= 0) {
                const double at = k - x / (x - was);
                if (last >= 0) {
                    const double hz = RATE / (at - last);
                    if (hz < *low) *low = hz;
                    if (hz > *high) *high = hz;
                }
                last = at;
            }
            was = x;
        }
    }
    return *high - *low;
}

int main(void)
{
    chorus_data_t d = {.rate = 35, .depth = 40, .width = 100, .send = {100, 0}};
    check(chorus_init(), "its memory", 0, 0);
    double top = 0;
    for (int b = 0; b < 200; b++) { block(&d, 0.5, 440); for (int i = 0; i < 2 * F; i++) if (fabs(out[i]) > top) top = fabs(out[i]); }
    check(top == 0, "off: nothing", top, 0);
    d.is_active = true;
    for (int b = 0; b < 200; b++) { block(&d, 0, 440); for (int i = 0; i < 2 * F; i++) if (fabs(out[i]) > top) top = fabs(out[i]); }
    check(top == 0, "on, nothing sent: nothing", top, 0);

    // the pitch: the delay's slope at most 2 pi Rate x the swing
    for (int k = 0; k < 2; k++) {
        double lo, hi;
        d.rate = 50, d.depth = k ? 100 : 40;
        for (int b = 0; b < 800; b++) block(&d, 0.5, 1000);
        pitch(&d, 0, 3000, &lo, &hi);
        const double by = 2 * M_PI * chorus_hz(50) * 243 / RATE * d.depth * 0.01 * 1000;
        check(fabs(hi - 1000 - by) < 0.12 * by && fabs(1000 - lo - by) < 0.12 * by, "a 1 kHz tone swings as calculated (up, wanted: Hz)", hi - 1000, by);
    }

    for (int w = 0; w <= 100; w += 50) {
        d.width = w, d.depth = 60;
        for (int b = 0; b < 1000; b++) block(&d, 0.5, 300);
        double apart = 0, lv = 0;
        for (int b = 0; b < 3000; b++) { block(&d, 0.5, 300); for (int i = 0; i < F; i++) apart += fabs(out[2 * i] - out[2 * i + 1]), lv = fmax(lv, fabs(out[2 * i])); }
        apart /= 3000 * F;
        if (w == 0) check(apart < 1e-6 && fabs(lv - 0.5) < 0.005, "Width 0: left and right the same, as loud as it was sent", apart, lv);
        else check(apart > 0.1, w == 50 ? "Width 50: apart" : "Width 100: apart", apart, 0.1);
    }

    // clicks: a slow tone has small second differences; on, off, everything turned at random
    for (int b = 0; b < 200; b++) block(&d, 0.5, 100);   // (the tone's own jump, from 300 Hz)
    double bend = 0, p1 = out[2 * F - 1], p2 = out[2 * F - 3];
    srand(5);
    for (int b = 0; b < 60000; b++) {
        if (b % 90 == 0) {
            if (rand() % 4 == 0) d.is_active = !d.is_active;
            d.rate = rand() % 101, d.depth = rand() % 101, d.width = rand() % 101, d.send[0] = rand() % 101;
        }
        block(&d, 0.5, 100);
        for (int i = 0; i < F; i++) {
            const double x = out[2 * i + 1];
            if (fabs(x - 2 * p1 + p2) > bend) bend = fabs(x - 2 * p1 + p2);
            p2 = p1, p1 = x;
        }
    }
    check(bend < 0.01, "on, off and turned at random: no clicks (the largest bend, of 0.5)", bend, 0.01);

    d = (chorus_data_t){.is_active = true, .rate = 20, .depth = 50, .width = 100, .send = {100, 0}};
    for (int b = 0; b < 200; b++) block(&d, 6, 100);     // (the level's own jump, from 0.5)
    p1 = out[2 * F - 2], top = 0, bend = 0;
    for (int b = 0; b < 3000; b++) {
        block(&d, 6, 100);
        for (int i = 0; i < F; i++) {
            const double x = out[2 * i];
            top = fmax(top, fabs(x)), bend = fmax(bend, fabs(x - p1)), p1 = x;
        }
    }
    check(top < 4.01 && bend < 0.2, "six times full scale: cut off at four, it does not wrap round", top, bend);
    printf("%d failed\n", failed);
    return failed != 0;
}
