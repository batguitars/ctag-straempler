// The reverb switched on again: nothing of its old tail, though its buffer is cleared in parts.
#include <math.h>
#include <stdio.h>
#include "reverb.h"

static float peak(float level, int blocks, const reverb_params_t *p)
{
    float top = 0.0f;
    for (int b = 0; b < blocks; b++) {
        float send[64], out[64] = {0};
        for (int i = 0; i < 64; i++) send[i] = level * sinf((b * 64 + i) * 0.13f);
        reverb_process(send, out, 32, p);
        for (int i = 0; i < 64; i++) top = fmaxf(top, fabsf(out[i]));
    }
    return top;
}

int main(void)
{
    const reverb_params_t p = {1.0f, 0.98f, 0.97f, 0.63f, 0.2f};
    int failed = 0;
#define CHECK(ok, ...) do { const bool k = (ok); printf(k ? "ok    " : "FAIL  "); printf(__VA_ARGS__); puts(""); failed += !k; } while (0)
    if (!reverb_init()) return 1;
    const float loud = peak(0.5f, 700, &p), tail = peak(0.0f, 100, &p);
    CHECK(loud > 0.05f && tail > 0.05f, "it sounds (%.3f) and has a tail (%.3f)", loud, tail);
    for (int part = 0; part < 2; part++) {          // (part: switched off again half way through)
        peak(0.5f, 700, &p);
        reverb_clear();
        if (part) { peak(0.5f, 7, &p); reverb_clear(); }
        const float old = peak(0.0f, 5000, &p);
        CHECK(old == 0.0f, "%sswitched on again: silence for 3.6 s (%g)", part ? "off and on while clearing, " : "", old);
    }
    const float again = peak(0.5f, 700, &p);
    CHECK(again > 0.05f, "then it sounds as before (%.3f)", again);
    return failed != 0;
}
