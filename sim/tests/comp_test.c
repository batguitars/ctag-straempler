// The compressor: at 0 and off the sound itself, to the bit; louder sounds held down and the quiet ones up, no peak sent over the top, Mix
// between the two, no steps; the duck by voice 1 (which stays) and by the beat, down at once and back within the beat
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compressor.h"
#include "tape_deck.h"

#define F 32
#define RATE 44100.0
static int failed;
static void check(bool ok, const char *what, double a, double b)
{
    printf("%s  %s (%.4g, %.4g)\n", ok ? "ok  " : "FAIL", what, a, b);
    if (!ok) failed++;
}
static float s[2 * F], in[2 * F];
static long t;
static void tone(double level, double hz)
{
    for (int i = 0; i < F; i++, t++) in[2 * i] = level * sin(2 * M_PI * hz * t / RATE), in[2 * i + 1] = 0.5 * in[2 * i];
    memcpy(s, in, sizeof(s));
}
static double db(double x) { return 20 * log10(x); }
// the level out after ms of a tone; *peak: counts the values over the top
static double after(comp_t *c, double level, double hz, double amount, double mix, int ms, double *peak)
{
    double top = 0;
    for (int b = 0, n = ms * RATE / 1000 / F; b < n; b++) {
        tone(level, hz);
        comp_block(c, amount, mix, 0, s, NULL, F, false, 0);
        for (int i = 0; i < 2 * F; i++) {
            if (peak && fabs(s[i]) > 1.0) (*peak)++;
            if (b > n / 2 && fabs(s[i]) > top) top = fabs(s[i]);
        }
    }
    return top;
}

int main(void)
{
    comp_t c;
    comp_init(&c);
    bool same = true;
    for (int b = 0; b < 200; b++) {
        tone(0.9, 300);
        comp_block(&c, 0, 1, 0, s, in, F, b % 50 == 0, 0.01f);
        same = same && !memcmp(s, in, sizeof(s));
    }
    check(same, "Amount 0 and Duck 0: the sound itself, to the bit", 0, 0);

    double last = 100;
    bool falls = true;
    for (int a = 1; a <= 10; a++) {         // the span from -30 to 0 dB gets smaller with each step
        comp_init(&c);
        const double quiet = db(after(&c, 0.0316, 1000, a * 0.1, 1, 1500, NULL));
        comp_init(&c);
        const double loud = db(after(&c, 1.0, 1000, a * 0.1, 1, 1500, NULL));
        if (a == 5 || a == 10) printf("      Amount %d %%: -30 dB comes out at %.1f, 0 dB at %.1f\n", a * 10, quiet, loud);
        falls = falls && loud - quiet < last && quiet > -30.1 && loud < 0.1;
        last = loud - quiet;
    }
    check(falls && last < 12, "the more Amount, the closer quiet and loud (dB between them at 100 %, of 30)", last, 30);

    double peak = 0;
    comp_init(&c);
    after(&c, 0.01, 200, 1, 1, 2000, NULL);         // the most made up, then a full note out of nothing
    after(&c, 0.97, 200, 1, 1, 50, &peak);
    check(peak <= 8, "a loud note after silence: over the top for 8 samples at most (0.2 ms)", peak, 8);
    peak = 0;
    after(&c, 0.97, 200, 1, 1, 200, &peak);
    check(peak == 0, "and none after it", peak, 0);

    comp_init(&c);
    const double full = after(&c, 1.0, 1000, 1, 1, 1500, NULL);
    comp_init(&c);
    const double half = after(&c, 1.0, 1000, 1, 0.5, 1500, NULL);
    check(fabs(half - 0.5 * (1 + full)) < 0.01, "Mix 50 %: half of each", half, 0.5 * (1 + full));
    comp_init(&c);
    check(fabs(after(&c, 1.0, 1000, 1, 0, 1500, NULL) - 1) < 1e-4, "Mix 0: the sound as it was", c.gain, 1);

    // no steps: the gain itself, on a constant, while Amount and Mix jump about
    double step = 0, was = 0.25;
    comp_init(&c);
    srand(3);
    float am = 0, mx = 1;
    for (int b = 0; b < 40000; b++) {
        if (b % 60 == 0) am = rand() % 101 * 0.01f, mx = rand() % 101 * 0.01f;
        for (int i = 0; i < 2 * F; i++) s[i] = 0.25f;
        comp_block(&c, am, mx, 0, s, NULL, F, false, 0);
        for (int i = 0; i < F; i++) {
            if (fabs(s[2 * i] - was) > step) step = fabs(s[2 * i] - was);
            was = s[2 * i];
        }
    }
    check(step < 0.006, "turned at random: never faster than 2 % a sample, and that only to stay below the top", step, 0.006);

    // a voice's: the same gain as the main one for the same sound; by the level after its envelope; no steps
    {
        comp_t m, v;
        comp_init(&m), comp_init(&v);
        double off = 0;
        for (int b = 0; b < 3000; b++) {
            float l[F], r[F];
            tone(b < 1500 ? 0.05 : 0.9, 220);
            for (int i = 0; i < F; i++) l[i] = in[2 * i], r[i] = in[2 * i + 1];
            comp_block(&m, 0.7f, 0.8f, 0, s, NULL, F, false, 0);
            comp_voice(&v, 0.7f, 0.8f, l, r, F, 1.0f);
            for (int i = 0; i < F; i++) off = fmax(off, fmax(fabs(l[i] - s[2 * i]), fabs(r[i] - s[2 * i + 1])));
        }
        check(off < 1e-4, "a voice's compressor does what the main one does", off, 1e-4);
        float l[F];
        comp_init(&v);
        bool same = true;
        for (int b = 0; b < 100; b++) {
            tone(0.9, 300);
            for (int i = 0; i < F; i++) l[i] = in[2 * i];
            comp_voice(&v, 0, 1, l, NULL, F, 1.0f);
            for (int i = 0; i < F; i++) same = same && l[i] == in[2 * i];
        }
        check(same, "a voice's at Amount 0: the sound itself, to the bit", 0, 0);
        double open = 0, half = 0;
        for (int k = 0; k < 2; k++) {                // the envelope half open: as a sound half as loud
            comp_init(&v);
            comp_init(&m);
            for (int b = 0; b < 2000; b++) {
                for (int i = 0; i < F; i++) l[i] = k ? 0.25f : 0.5f;
                comp_voice(&v, 1, 1, l, NULL, F, k ? 1.0f : 0.5f);
            }
            *(k ? &half : &open) = l[F - 1] / (k ? 0.25 : 0.5);
        }
        check(fabs(open - half) < 1e-3, "the envelope counts: its gain at half open is that of half the sound", open, half);
        double jump = 0, last = 0;
        long over = 0;
        comp_init(&v);
        float a = 0, x = 1, env = 1;
        for (int b = 0; b < 40000; b++) {
            if (b % 60 == 0) a = rand() % 101 * 0.01f, x = rand() % 101 * 0.01f;
            env = b % 200 < 100 ? 1.0f : 0.0f;      // (notes with silence between them)
            const int n = b % 200 == 0 ? 11 : F;    // (a block cut by a retrigger)
            for (int i = 0; i < n; i++) l[i] = 0.25f;
            comp_voice(&v, a, x, l, NULL, n, env);
            for (int i = 0; i < n; i++) {
                if (env > 0 && b % 200 > 1) jump = fmax(jump, fabs(l[i] - last));
                if (env > 0 && b % 200 > 1 && l[i] > 1.0f) over++;
                last = l[i];
            }
        }
        check(jump < 0.02 && over == 0, "turned at random, notes and silence: no step in a note, none over the top", jump, over);
    }

    // the main one's duck: voice 1's own sound in the sum stays
    comp_data_t d = {.is_active = true, .amount = 0, .mix = 100, .duck = 80, .duck_by = COMP_DUCK_VOICE1};
    float v1[2 * F], most_down = 1, v1_off = 0, end = 0;
    int low_at = -1;
    step = 0, was = 0.5;
    for (int b = 0; b < 1400; b++) {                // 120 BPM: a beat is 689 blocks
        for (int i = 0; i < 2 * F; i++) v1[i] = 0.25f, s[i] = 0.5f + v1[i];
        const bool keeps = comp_main_keeps(&d) == 0;
        comp_main(&d, s, keeps ? v1 : NULL, F, b == 100 ? DECK_AT_TRIG1 : b == 400 ? DECK_AT_BEAT : 0, 120);
        for (int i = 0; i < F; i++) {
            const float rest = s[2 * i] - 0.25f;
            if (b >= 100 && rest / 0.5f < most_down) most_down = rest / 0.5f, low_at = b;
            if (fabs(rest - was) > step) step = fabs(rest - was);
            was = rest;
        }
        end = s[0];
        if (b == 100 + 517 + 12 && fabs(s[0] - 0.75f) > 0.002f) v1_off = s[0];
    }
    check(fabs(most_down - 0.2) < 0.01 && low_at >= 104 && low_at < 112, "Duck 80 %: the rest down to a fifth within 8 ms, voice 1 stays", most_down, low_at - 100);
    check(v1_off == 0 && fabs(end - 0.75) < 1e-4, "all back after 3/4 of a beat; the beat does nothing here", v1_off, end);
    check(step < 0.004, "without a step", step, 0.004);
    d.duck_by = COMP_DUCK_VOICE2;                   // the same by voice 2: its trigger alone, its own sound stays
    most_down = 1;
    float by_other = 1;
    for (int b = 0; b < 1400; b++) {
        for (int i = 0; i < 2 * F; i++) v1[i] = 0.25f, s[i] = 0.75f;
        const int keeps = comp_main_keeps(&d);
        comp_main(&d, s, keeps == 1 ? v1 : NULL, F, b == 100 ? DECK_AT_TRIG1 | DECK_AT_BEAT : b == 700 ? DECK_AT_TRIG2 : 0, 120);
        const float rest = (s[2 * F - 1] - 0.25f) / 0.5f;
        if (b < 700 && rest < by_other) by_other = rest;
        if (b >= 700 && rest < most_down) most_down = rest;
    }
    check(fabs(most_down - 0.2) < 0.01 && by_other > 0.9999, "by voice 2: only at its trigger, it stays itself", most_down, by_other);
    d.duck_by = COMP_DUCK_BEAT;
    most_down = 1;
    for (int b = 0; b < 600; b++) {
        for (int i = 0; i < 2 * F; i++) s[i] = 0.75f;
        comp_main(&d, s, v1, F, b == 20 ? DECK_AT_BEAT : 0, 120);
        if (s[2 * F - 1] / 0.75f < most_down) most_down = s[2 * F - 1] / 0.75f;
    }
    check(fabs(most_down - 0.2) < 0.01, "by the beat: all of it", most_down, 0.2);
    comp_main_reduction();
    for (int b = 0; b < 40; b++) {
        for (int i = 0; i < 2 * F; i++) s[i] = 0.75f;
        comp_main(&d, s, v1, F, b == 5 ? DECK_AT_BEAT : 0, 120);
    }
    const double r = comp_main_reduction();
    check(fabs(r - 13.98) < 0.3, "the page's reduction, dB", r, 13.98);
    d.is_active = false;
    for (int b = 0; b < 600; b++) {
        for (int i = 0; i < 2 * F; i++) s[i] = in[i];
        comp_main(&d, s, v1, F, DECK_AT_BEAT, 120);
    }
    check(!memcmp(s, in, sizeof(s)) && comp_main_keeps(&d) < 0, "off: the sound itself again", 0, 0);
    printf("%d failed\n", failed);
    return failed != 0;
}
