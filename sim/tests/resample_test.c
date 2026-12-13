/* Unit test of the sample rate converter (components/util/resample.c): sines at several
 * rates and block sizes, converted to 44.1 kHz; checks length, pitch and error. Run by ctest
 * in the simulator build (sim/CMakeLists.txt). */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "resample.h"
/* sine at f Hz, rate `in` -> 44100 in blocks of `blk`; checks length, pitch, smoothness */
static int test(int in, double f, int blk, double secs){
    int nin = (int)(in * secs);
    int16_t *x = malloc(nin * 4);
    for (int i = 0; i < nin; i++) x[2*i] = x[2*i+1] = (int16_t)lrint(20000 * sin(2*M_PI*f*i/in));
    resampler_t r; resampler_init(&r, in, 44100);
    int16_t *y = malloc((size_t)(nin * 44100.0 / in + 64) * 4); int ny = 0;
    int16_t tmp[2 * 8000];
    for (int o = 0; o < nin; o += blk) {
        int n = nin - o < blk ? nin - o : blk;
        int cap = resampler_max_out(&r, n);
        if (cap > 8000) { printf("cap %d too big\n", cap); return 1; }
        int got = resampler_process(&r, x + 2*o, n, tmp, cap);
        for (int k = 0; k < 2*got; k++) y[2*ny + k] = tmp[k];
        ny += got;
    }
    {
        int cap = resampler_max_out(&r, 2), got = resampler_finish(&r, tmp, cap);
        for (int k = 0; k < 2*got; k++) y[2*ny + k] = tmp[k];
        ny += got;
    }
    /* expected output frames: nin * 44100 / in (within 2) */
    /* outputs at input positions 0, step, 2 step, ... up to the last input frame */
    double expect = floor((nin - 1) * 44100.0 / in) + 1;
    /* pitch: rising zero crossings over the whole output */
    int z = 0; for (int i = 1; i < ny; i++) if (y[2*(i-1)] < 0 && y[2*i] >= 0) z++;
    double hz = z / (ny / 44100.0);
    /* error against the ideal sine at 44.1 kHz (the phase at output frame i is f*i/44100) */
    /* (the first and last frames are left out: the stream starts and ends with a jump,
     * where the ideal sine has no counterpart) */
    double maxerr = 0; for (int i = 0; i < ny; i++) {
        int edge = 3 * 44100 / in + 4;   /* three input frames */
        if (i < edge || i > ny - edge) continue;
        double ideal = 20000 * sin(2*M_PI*f*i/44100.0);
        double e = fabs(y[2*i] - ideal); if (e > maxerr) maxerr = e;
        if (y[2*i] != y[2*i+1]) { printf("L != R\n"); return 1; }
    }
    double db = 20 * log10(maxerr / 20000 + 1e-9);
    int ok = fabs(ny - expect) < 0.5 && fabs(hz - f) < f * 0.002 + 1 && db < (f / in <= 0.1 ? -45 : -24);
    printf("%5d Hz -> 44100, %6.0f Hz sine, blocks of %4d: %d frames (expected %.1f), %.1f Hz, max error %5.0f (%5.1f dB)  %s\n",
           in, f, blk, ny, expect, hz, maxerr, db, ok ? "ok" : "FAIL");
    free(x); free(y); return !ok;
}
int main(void){
    int fail = 0;
    fail |= test(48000, 1000, 1152, 2.0);
    fail |= test(48000, 5000, 1152, 2.0);
    fail |= test(48000, 9600, 1152, 2.0);
    fail |= test(44100, 1000, 1152, 2.0);
    fail |= test(32000, 1000, 1152, 2.0);
    fail |= test(22050, 1000, 576, 2.0);
    fail |= test(8000, 440, 576, 2.0);
    fail |= test(48000, 1000, 1, 0.5);
    fail |= test(48000, 1000, 7, 0.5);
    return fail;
}
