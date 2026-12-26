// net_in_test.c: packets of a sine, early and late, by a sender's clock of its own
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net_in.h"

#define SIZE 32768
#define N 32
static int failed;
static void check(int ok, const char *what, double a, double b)
{
    printf("%s  %s (%.5g, %.5g)\n", ok ? "ok  " : "FAIL", what, a, b);
    failed += !ok;
}

static int16_t buf[2 * SIZE];
static net_in_t in;
static double sent, phase_l, phase_r;   // frames sent; the sines
static uint64_t number;
static double out_peak, out_step, least, most;
static int silent;

// secs of it: packets of `frames` at rate * (1 + ppm), held back by up to late ms in bursts; loses one in `lose`
static void run(double secs, double rate, double ppm, int frames, int channels, double late, int lose)
{
    int16_t x[2 * 600];
    static double t, due;
    static float wl, was2;
    const double t0 = t;
    double held = 0;
    out_peak = out_step = 0; least = 1e9; most = 0; silent = 0;
    while (t - t0 < secs)
    {
        if (late > 0 && t > held + 0.3) held = t + (rand() % 1000) * late / 1e6;
        while (due <= t && t >= held)
        {
            for (int i = 0; i < frames; i++)
            {
                const int16_t l = 16000 * sin(phase_l), r = 8000 * sin(phase_r);
                if (channels == 2) x[2 * i] = l, x[2 * i + 1] = r;
                else x[i] = l;
                phase_l = fmod(phase_l + 2 * M_PI * 440 / rate, 2 * M_PI);
                phase_r = fmod(phase_r + 2 * M_PI * 1000 / rate, 2 * M_PI);
            }
            if (!lose || rand() % lose) net_in_put(&in, number, x, frames, channels, rate);
            number++;
            sent += frames;
            due += frames / (rate * (1 + ppm * 1e-6));
        }
        float l[N], r[N];
        if (!net_in_get(&in, l, r, N)) silent++;
        const double have = atomic_load(&in.w) - atomic_load(&in.r);
        if (in.plays) { if (have < least) least = have; if (have > most) most = have; }
        for (int i = 0; i < N; i++)
        {
            out_peak = fmax(out_peak, fabs(l[i]));
            out_step = fmax(out_step, fabs(l[i] - 2 * wl + was2));      // (a click: the sine's bend is small)
            was2 = wl; wl = l[i];
        }
        t += N / 44100.0;
    }
}

static void begin(uint32_t target)
{
    net_in_init(&in, buf, SIZE, target);
}

int main(void)
{
    const double bend = 0.4883 * pow(2 * M_PI * 440 / 44100, 2);
    srand(3);
    begin(11025);
    run(0.2, 44100, 0, 294, 2, 0, 0);
    check(silent > 200 && out_peak == 0, "silent while it fills up", silent, out_peak);
    run(1, 44100, 0, 294, 2, 0, 0);             // (it fades in)
    run(20, 44100, 0, 294, 2, 0, 0);
    check(in.gaps == 0 && fabs(out_peak - 0.4883) < 0.002 && out_step < 1.3 * bend, "a steady stream: the same sine, no click", out_peak, out_step / bend);
    for (int k = -1; k < 2; k += 2)
    {
        run(60, 44100, 150 * k, 294, 2, 120, 0);
        check(in.gaps == 0 && silent == 0 && least > 2000 && most < 20000 && out_step < 1.3 * bend, "another clock, up to 120 ms late: no gap, the store in its middle", least, most);
    }
    run(30, 44100, 0, 294, 2, 60, 200);
    check(in.lost > 3 && in.gaps == 0, "packets lost: silence in their place, the rest on time", in.lost, in.gaps);
    const unsigned gaps = in.gaps;
    for (int i = 0; i < 700; i++) { float l[N], r[N]; net_in_get(&in, l, r, N); }       // 0.5 s without any
    check(in.gaps == gaps + 1 && !in.plays, "none for 0.5 s: one gap", in.gaps, in.plays);
    run(5, 44100, 0, 294, 2, 0, 0);
    check(in.gaps == gaps + 1 && in.plays && in.dropped == 0, "it goes on by itself", in.gaps, in.dropped);
    begin(11025);
    run(20, 48000, 40, 588, 1, 50, 0);
    check(in.gaps == 0 && fabs(out_peak - 0.4883) < 0.002, "48 kHz, mono", out_peak, least);
    begin(11025);
    run(3, 44100, 0, 294, 2, 0, 0);
    {
        int16_t x[588] = {0};
        for (int i = 0; i < 80; i++) net_in_put(&in, number++, x, 294, 2, 44100);       // 0.5 s that nobody took
        const unsigned g = in.gaps;
        float l[N], r[N];
        net_in_note(&in);
        net_in_get(&in, l, r, N);
        const unsigned have = atomic_load(&in.w) - atomic_load(&in.r);
        net_in_note(&in);
        check(have + N <= 11025 + 8 && have + N + 8 >= 11025 && in.gaps == g && in.plays, "a note after a pause: the newest sound", have, in.gaps);
    }
    begin(11025);
    for (int i = 0; i < 300; i++) { int16_t x[588] = {0}; net_in_put(&in, i, x, 294, 2, 44100); }
    check(in.dropped > 100 && atomic_load(&in.w) - atomic_load(&in.r) <= SIZE, "nobody takes it: the store does not run over", in.dropped, atomic_load(&in.w));
    return failed != 0;
}
