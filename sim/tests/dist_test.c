// The distortion's Mix: the clean signal as late as the distorted one, at 0 the input itself, at 100 as without it, no
// jump when it is turned
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "distortion.h"

#define N 4096
static int failed;
static void check(bool ok, const char *what, double v)
{
    printf("%s  %s (%g)\n", ok ? "ok  " : "FAIL", what, v);
    if (!ok) failed++;
}
static const char *const names[] = {"off", "Soft", "Warm", "Fold", "Crush"};
static float in[N], a[N], b[N], c[N], r[N];
static uint32_t seed = 1;
static float rnd(void) { seed = seed * 1664525u + 1013904223u; return (int32_t)seed / 2147483648.0f; }

// through blocks of 32, as a voice; odd: of other lengths, as at a note's end
static void run(dist_t *d, float *x, float *y, bool odd)
{
    static const int len[] = {32, 5, 27, 1, 31, 32, 13, 19};
    for (int i = 0, k = 0; i < N; k++) {
        int n = odd ? len[k % 8] : 32;
        if (n > N - i) n = N - i;
        if (y) dist_block(d, x + i, y + i, n);
        else dist_block_mono(d, x + i, n);
        i += n;
    }
}
static void start(dist_t *d, int type, float step, bool level, bool snap, float mix)
{
    memset(d, 0, sizeof(*d));
    dist_mix(d, mix);
    dist_set(d, type, step, level, 6, snap);
}
static double apart(const float *x, const float *y, int late, int from)
{
    double m = 0;
    for (int i = from; i < N; i++) m = fmax(m, fabs(x[i] - y[i - late]));
    return m;
}
// the level of this frequency in x
static double level(const float *x, double hz)
{
    double s = 0, q = 0, w = 0;
    for (int i = 512; i < N; i++) {
        const double h = 0.5 - 0.5 * cos(2 * M_PI * (i - 512) / (N - 512)), p = 2 * M_PI * hz * i / 44100;
        s += h * x[i] * sin(p), q += h * x[i] * cos(p), w += h;
    }
    return 2 * sqrt(s * s + q * q) / w;
}

int main(void)
{
    char t[120];
    dist_init();
    for (int i = 0; i < N; i++) in[i] = 0.5f * sinf(i * 0.031f) + 0.3f * rnd();
    for (int type = DIST_SOFT; type < DIST_TYPES; type++)
        for (int snap = 0; snap <= (type == DIST_CRUSH); snap++) {
            const int late = type == DIST_CRUSH ? 1 : DIST_HIST;
            dist_t d;
            const char *const s = snap ? ", Snap" : "";
            for (int odd = 0; odd < 2; odd++) {
                start(&d, type, 200, true, snap, 0.0f);
                memcpy(a, in, sizeof(a));
                run(&d, a, NULL, odd);
                snprintf(t, sizeof(t), "%s%s, Mix 0%s: the input itself, %d late", names[type], s, odd ? ", blocks of other lengths" : "", late);
                check(apart(a, in, late, late) < 2e-7, t, apart(a, in, late, late));
            }
            start(&d, type, 200, true, snap, 1.0f);
            memcpy(b, in, sizeof(b));
            run(&d, b, NULL, false);
            start(&d, type, 200, true, snap, 0.25f);
            memcpy(c, in, sizeof(c));
            run(&d, c, NULL, true);
            for (int i = 0; i < N; i++) r[i] = 0.25f * b[i] + 0.75f * a[i];
            snprintf(t, sizeof(t), "%s%s, Mix 25: a quarter of the one, the rest of the other", names[type], s);
            check(apart(c, r, 0, 0) < 1e-6 && apart(a, b, 0, 0) > 0.05, t, apart(c, r, 0, 0));
            // both channels: the same as a mono one
            start(&d, type, 200, true, snap, 0.25f);
            float l2[N], r2[N];
            memcpy(l2, in, sizeof(l2)), memcpy(r2, in, sizeof(r2));
            run(&d, l2, r2, true);
            snprintf(t, sizeof(t), "%s%s: left and right as mono", names[type], s);
            check(apart(l2, c, 0, 0) == 0 && apart(r2, c, 0, 0) == 0, t, apart(l2, c, 0, 0));
            // turned from one end to the other and half way back: never more than the glide's step
            start(&d, type, 200, true, snap, 1.0f);
            memcpy(c, in, sizeof(c));
            double worst = 0, share = 0;
            for (int i = 0; i < N; i += 32) {
                dist_mix(&d, i < 1024 ? 1.0f : i < 2048 ? 0.0f : 0.5f);
                dist_block_mono(&d, c + i, 32);
                for (int m = i; m < i + 32; m++) {
                    if (fabsf(a[m] - b[m]) < 0.05f) continue;
                    const double now = (c[m] - b[m]) / (a[m] - b[m]);       // the clean one's share
                    worst = fmax(worst, m > 1024 ? fabs(now - share) : fabs(now));
                    share = now;
                }
            }
            snprintf(t, sizeof(t), "%s%s: turned at once it glides, and ends at a half", names[type], s);
            check(worst < 0.06 && fabs(share - 0.5) < 0.001, t, worst);      // (a few samples are left out between)
        }
    // no comb: Soft and Fold are clean for a quiet sound at Drive 1; half and half then has its level at all frequencies
    for (int type = DIST_SOFT; type <= DIST_FOLD; type += 2) {
        double low = 1e9, high = 0;
        for (double hz = 200; hz < 16000; hz *= 1.5) {
            dist_t d;
            for (int i = 0; i < N; i++) in[i] = 0.01f * sinf(2 * M_PI * hz * i / 44100);
            start(&d, type, 0, false, false, 1.0f);
            memcpy(b, in, sizeof(b)), run(&d, b, NULL, false);
            start(&d, type, 0, false, false, 0.5f);
            memcpy(c, in, sizeof(c)), run(&d, c, NULL, false);
            const double half = 0.5 * (level(b, hz) + level(in, hz)), q = level(c, hz) / half;
            low = fmin(low, q), high = fmax(high, q);
        }
        snprintf(t, sizeof(t), "%s: nothing taken away from 200 Hz to 16 kHz, at the most %.4f too much", names[type], high - 1);
        check(low > 0.99 && high < 1.01, t, low);
    }
    // Warm in silence does nothing (warm_rests): no step as it begins, none as the next note comes, and that one is as ever
    for (int mono = 0; mono < 2; mono++) {
        static float y[8 * N], y2[8 * N], w[N], w2[N];
        const int end = 2 * N, on = 6 * N;          // (N is 93 ms; the peaks are at 0 after about a second at the most: a quiet note)
        dist_t d, f;
        for (int i = 0; i < 8 * N; i++) y[i] = y2[i] = i < end || i >= on ? 0.0001f * sinf((i < end ? i : i - on) * 0.031f) : 0;
        start(&d, DIST_WARM, 200, true, false, 1.0f);
        int rests = 0;
        for (int i = 0; i < 8 * N; i += 32) {
            if (mono) dist_block_mono(&d, y + i, 32);
            else dist_block(&d, y + i, y2 + i, 32);
            if (!rests && i > end && d.hp1[0] == 0.0f) rests = i;
        }
        double step = 0, left = 0, wrong = 0;
        for (int i = rests ? rests : on; i < on; i++) left = fmax(left, fabs(y[i]));
        if (rests) step = fabs(y[rests] - y[rests - 1]);
        start(&f, DIST_WARM, 200, true, false, 1.0f);
        for (int i = 0; i < N; i++) w[i] = w2[i] = 0.0001f * sinf(i * 0.031f);
        run(&f, w, mono ? NULL : w2, false);
        for (int i = 0; i < N; i++) wrong = fmax(wrong, fabs(w[i] - y[on + i]));
        snprintf(t, sizeof(t), "Warm%s: at rest %d ms after a note, silent then", mono ? "" : ", stereo", (rests - end) * 10 / 441);
        check(rests && left == 0, t, left);
        check(step < 3e-5 && wrong < 3e-5, "no step into the rest, and the next note is as the first", fmax(step, wrong));
    }
    printf("%d failed\n", failed);
    return failed != 0;
}
