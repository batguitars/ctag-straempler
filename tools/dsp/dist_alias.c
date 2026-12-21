// The voice distortion's aliasing (components/audio/distortion.c), measured on the desktop:
// a sine through the firmware's code, against the same code run 64 times faster and filtered
// back to 44.1 kHz (what an analog circuit would give). Prints the power of the extra aliases
// in dB below the tone, and where the worst one is.
//   cc -O2 -Iinc -I../../components/audio/include dist_alias.c ../../components/audio/distortion.c -lm -o dist_alias
//   (inc/esp_attr.h: #define IRAM_ATTR)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "distortion.h"
#define N 32768
#define OS 64
#define TAPS (OS * 64 + 1)

static void fft(double *re, double *im, int n)
{
    for (int i = 1, j = 0; i < n; i++) {
        int b = n >> 1;
        for (; j & b; b >>= 1) j ^= b;
        j ^= b;
        if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const double a = -2 * M_PI / len;
        for (int i = 0; i < n; i += len)
            for (int k = 0; k < len / 2; k++) {
                const double wr = cos(a * k), wi = sin(a * k);
                double *r2 = &re[i + k + len / 2], *i2 = &im[i + k + len / 2];
                const double xr = *r2 * wr - *i2 * wi, xi = *r2 * wi + *i2 * wr;
                *r2 = re[i + k] - xr; *i2 = im[i + k] - xi; re[i + k] += xr; im[i + k] += xi;
            }
    }
}

static double bh(int i, int n)      // Blackman-Harris
{
    return 0.35875 - 0.48829 * cos(2 * M_PI * i / n) + 0.14128 * cos(4 * M_PI * i / n) - 0.01168 * cos(6 * M_PI * i / n);
}

static void spectrum(const float *x, double *db)
{
    static double re[N], im[N];
    for (int i = 0; i < N; i++) { re[i] = x[i] * bh(i, N); im[i] = 0; }
    fft(re, im, N);
    for (int i = 0; i <= N / 2; i++) db[i] = 10 * log10(re[i] * re[i] + im[i] * im[i] + 1e-30);
}

static void setup(dist_t *d, int type, float step, int bits, bool snap)
{
    memset(d, 0, sizeof(*d));
    d->type = -1;
    dist_set(d, type, step, false, bits, snap);
}

int main(int argc, char **argv)
{
    static float h[TAPS], out[N], ref[N];
    static double dn[N / 2 + 1], dr[N / 2 + 1];
    for (int i = 0; i < TAPS; i++) {
        const double t = (i - (TAPS - 1) / 2.0) / OS;
        h[i] = (t == 0 ? 1 : sin(M_PI * t * 0.9) / (M_PI * t * 0.9)) * bh(i, TAPS - 1) * 0.9 / OS;  // to 19.8 kHz
    }
    float *os = malloc(sizeof(float) * (N + 128) * OS);
    const char *names[] = {"", "Soft", "Warm", "Fold", "Crush"};
    const float freqs[] = {110, 440, 1760, 5000};
    const float steps[] = {10, 128, 255, 330, 410};
    printf("%-6s %6s %6s  %s\n", "type", "Hz", "step", "aliases below the tone, the worst one");
    for (int type = DIST_SOFT; type <= DIST_CRUSH; type++)
        for (int fi = 0; fi < 4; fi++)
            for (int si = 0; si < 5; si++) {
                const double f = round(freqs[fi] * N / 44100.0) * 44100.0 / N;   // whole cycles
                dist_t d, o;
                setup(&d, type, steps[si], 0, false);
                setup(&o, type, steps[si], 0, false);
                o.phase_inc /= OS;      // Crush's clock at the faster rate
                const int M = (N + 128) * OS;
                for (int i = 0; i < M; i++) os[i] = dist_run_mono(&o, 0.5 * sin(2 * M_PI * f * i / OS / 44100.0));
                for (int n = 0; n < N; n++) {
                    double acc = 0;
                    const int c = (n + 64) * OS;
                    for (int k = 0; k < TAPS; k++) acc += h[k] * os[c - (TAPS - 1) / 2 + k];
                    ref[n] = acc;
                }
                for (int n = 0; n < N + 64; n++) {
                    const float y = dist_run_mono(&d, 0.5 * sin(2 * M_PI * f * n / 44100.0));
                    if (n >= 64) out[n - 64] = y;
                }
                spectrum(out, dn);
                spectrum(ref, dr);
                double pk = -1e9, bad = 0, worst = -1e9;
                int wb = 0;
                for (int i = 1; i <= N / 2; i++) if (dr[i] > pk) pk = dr[i];
                for (int i = 2; i <= N / 2 * 0.9; i++)
                    if (dn[i] > dr[i] + 6) {
                        bad += pow(10, dn[i] / 10) - pow(10, dr[i] / 10);
                        if (dn[i] > worst) { worst = dn[i]; wb = i; }
                    }
                printf("%-6s %6.0f %6.0f  %6.1f dB   worst %6.1f dB at %5.0f Hz\n", names[type], f, steps[si],
                       10 * log10(bad + 1e-30) - pk, worst - pk, wb * 44100.0 / N);
            }
    return 0;
}
