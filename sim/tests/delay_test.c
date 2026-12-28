// The delay's line in 16 bits a side against one of floats (as it was until 2026-12-26): how far apart the
// echoes are, loud and in the quiet tail; that nothing is left over; switched on again: no old echoes; another time
// gone to as a tape does: without a click, the pitch an octave off at the most, and then the echoes as ever.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "delay.h"

#define LEN 1500
#define N 64
static int failed;
#define CHECK(ok, ...) do { printf("%s", (ok) ? "ok    " : "FAIL  "); printf(__VA_ARGS__); puts(""); if (!(ok)) failed++; } while (0)

static float ref_buf[2 * 66200];
static uint32_t ref_pos;
static void ref_process(const delay_t *d, const float *in, float *out)
{
    const uint32_t len = d->bufLen;
    const float pan = 2 * d->pan, neg = 2 * (1 - d->pan);
    for (int i = 0; i < N / 2; i++) {
        const uint32_t rd = (ref_pos + len - (d->at >> 15)) % len;
        const float l = ref_buf[2 * rd], r = ref_buf[2 * rd + 1], x = in[2 * i] + in[2 * i + 1];
        float a = (d->cfg.mode ? r : l) * d->feedback + x * neg, b = (d->cfg.mode ? l : r) * d->feedback + x * pan;
        if (fabsf(a) < 0.0001f) a = 0;
        if (fabsf(b) < 0.0001f) b = 0;
        ref_buf[2 * ref_pos] = a;
        ref_buf[2 * ref_pos + 1] = b;
        ref_pos = (ref_pos + 1) % len;
        out[2 * i] += l * d->volume;
        out[2 * i + 1] += r * d->volume;
    }
}

static void echoes(float feedback, int mode, float level, float ms)
{
    delay_t d;
    delay_cfg_t c = {.msLength = ms, .feedback = feedback, .volume = 1, .pan = 0.4f, .mode = mode};
    delay_create(&d, 44100, LEN, c);
    memset(ref_buf, 0, sizeof(ref_buf));
    ref_pos = 0;
    // a note of 0.2 s, then only its echoes for 20 s. The error, over a tenth of a second at a time: far below an
    // echo that is loud (over -30 dB); beside a quiet one, below what is heard at all
    double worst = 1000;        // the smallest distance of signal and error over a tenth of a second, dB
    float quiet = 0, end = 0, ref_end = 0;
    double s = 0, e = 0;
    for (long n = 0, k = 0; n < 20 * 44100; n += N / 2) {
        float in[N] = {0}, a[N] = {0}, b[N] = {0};
        for (int i = 0; i < N / 2 && n + i < 8820; i++) in[2 * i] = in[2 * i + 1] = 0.5f * level * sinf((n + i) * 0.05f) * (1 - (n + i) / 8820.0f);
        delay_process(&d, in, a, N);
        ref_process(&d, in, b);
        end = ref_end = 0;
        for (int i = 0; i < N; i++) {
            s += b[i] * b[i];
            e += (a[i] - b[i]) * (a[i] - b[i]);
            end = fmaxf(end, fabsf(a[i]));
            ref_end = fmaxf(ref_end, fabsf(b[i]));
        }
        if (++k == 138) {
            const float rms = sqrt(s / (138 * N));
            if (rms > 0.03f) { const double db = 10 * log10(s / (e + 1e-30)); if (db < worst) worst = db; }
            else quiet = fmaxf(quiet, sqrt(e / (138 * N)));
            s = e = k = 0;
        }
    }
    // (3 ms is 132 frames, 55 dB; it was 133, 59 dB, when the time was rounded up)
    CHECK(worst > 54 && quiet < 0.0001f && end <= ref_end + 0.0005f, "feedback %3.0f %%, %s, level %.2f, %.0f ms: error %.0f dB below a loud echo (1000: none was), %.0f dB of full scale beside a quiet one; after 20 s %.6f (floats %.6f)",
          feedback * 100, mode ? "ping-pong" : "stereo", level, ms, worst, 20 * log10(quiet + 1e-9), end, ref_end);
    delay_free(&d);
}

// a steady tone in the line (nothing fed back), the time changed: the output's largest step from sample to sample against
// the steady tone's, the times between its zero crossings (its pitch), and how long until the time stands
static void glide(float from, float to, double wobble)
{
    delay_t d;
    delay_cfg_t c = {.msLength = from, .feedback = 0, .volume = 1, .pan = 0.5f};
    delay_create(&d, 44100, LEN, c);
    const double w = 2 * M_PI * 441 / 44100;        // 100 samples a period
    float last = 0, step = 0;
    double cross = 0, shortest = 1e9, longest = 0, err = 0;
    long there = -1, n = 0;
    const long start = 2 * 44100, end = 8 * 44100;
    unsigned rnd = 1;
    for (; n < end; n += N / 2) {
        float in[N], out[N] = {0};
        for (int i = 0; i < N / 2; i++) in[2 * i] = in[2 * i + 1] = 0.25f * sin(w * (n + i));
        if (n >= start) {
            rnd = rnd * 1103515245 + 12345;
            c.msLength = to + wobble * ((int)(rnd >> 16 & 255) - 128) / 128;     // (a CV's noise)
        }
        delay_set(&d, &c);
        delay_process(&d, in, out, N);
        if (n >= start && there < 0 && d.at == d.target) there = n - start;
        for (int i = 0; i < N / 2; i++) {
            const float y = out[2 * i];
            if (n > start - 4410) {
                step = fmaxf(step, fabsf(y - last));
                if (last < 0 && y >= 0) {
                    const double at = n + i - y / (y - last);
                    if (cross) shortest = fmin(shortest, at - cross), longest = fmax(longest, at - cross);
                    cross = at;
                }
                if (n > end - 4410 && wobble == 0) err = fmax(err, fabs(y - 0.5 * sin(w * (n + i - (d.at >> 15)))));
            }
            last = y;
        }
    }
    if (wobble) CHECK(longest < 100.4 && shortest > 99.6, "%4.0f ms with a CV's noise of %.1f ms: a period of 100 samples %.2f to %.2f", from, wobble, shortest, longest);
    else CHECK(step < 2.05 * 0.5 * w && shortest > 49 && longest < 202 && there > 0 && there < 4 * 44100 && err < 0.001,
          "%4.0f to %4.0f ms: largest step %.2f of the tone's own, a period of 100 samples %.1f to %.1f, there after %.2f s, then off by %.5f",
          from, to, step / (0.5 * w), shortest, longest, there / 44100.0, err);
    delay_free(&d);
}

int main(void)
{
    glide(250, 500, 0), glide(500, 250, 0), glide(1500, 2, 0), glide(2, 1500, 0), glide(250, 252, 0), glide(300, 299, 0);
    glide(700, 700, 0.4);
    static const float fb[] = {0.32f, 0.7f, 0.9f, 0.99f, 1.0f};
    for (int k = 0; k < 5; k++) echoes(fb[k], k & 1, 1.0f, 250), echoes(fb[k], !(k & 1), 0.05f, 333);
    echoes(0.95f, 0, 1.0f, 3);
    echoes(0.5f, 1, 1.0f, 1500);

    // much too loud: held at the line's most, no wrap round
    delay_t d;
    delay_cfg_t c = {.msLength = 100, .feedback = 1, .volume = 1, .pan = 0.5f};
    delay_create(&d, 44100, LEN, c);
    float most = 0, least = 9;
    for (int k = 0; k < 2000; k++) {
        float in[N], out[N] = {0};
        for (int i = 0; i < N; i++) in[i] = 1.0f;
        delay_process(&d, in, out, N);
        if (k > 1500) for (int i = 0; i < N; i++) most = fmaxf(most, out[i]), least = fminf(least, out[i]);
    }
    CHECK(most < 8.001f && least > 7.9f, "fed for ever at 100 %% feedback: %.3f to %.3f", least, most);
    delay_restart(&d);
    float old = 0;
    for (int k = 0; k < 3000; k++) {
        float in[N] = {0}, out[N] = {0};
        delay_process(&d, in, out, N);
        for (int i = 0; i < N; i++) old = fmaxf(old, fabsf(out[i]));
    }
    CHECK(old == 0, "switched on again: %.6f of the old echoes", old);
    // its line empty again it rests; the next note's echoes are those of a line that never rested
    delay_t fresh;
    delay_cfg_t c2 = {.msLength = 100, .feedback = 0.5f, .volume = 1, .pan = 0.3f};
    delay_create(&fresh, 44100, LEN, c2);
    delay_set(&d, &c2);
    const uint32_t stands = d.pos;
    for (int k = 0; k < 100; k++) { float in[N] = {0}, out[N] = {0}; delay_process(&d, in, out, N); }
    const int rests = d.pos == stands;
    int other = 0;
    float heard = 0;
    for (int k = 0; k < 3000; k++) {
        float in[N] = {0}, a[N] = {0}, b[N] = {0};
        for (int i = 0; i < N && k < 20; i++) in[i] = 0.3f * sinf((k * N + i) * 0.07f);
        delay_process(&d, in, a, N);
        delay_process(&fresh, in, b, N);
        for (int i = 0; i < N; i++) other += a[i] != b[i], heard = fmaxf(heard, fabsf(a[i]));
    }
    CHECK(rests && other == 0 && heard > 0.1f, "empty it rests (%d), and wakes with the next note: %d samples other than without a rest, %.2f loud", rests, other, heard);
    delay_free(&fresh);
    delay_free(&d);
    printf("%d failed\n", failed);
    return failed != 0;
}
