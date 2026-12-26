#include "lfo.h"
#include "esp_attr.h"
#include <string.h>

// cycles in so many beats. The beats' count goes round at BEATS_ROUND, a multiple of each
static const struct { const char *name; uint8_t cycles, beats; } divs[LFO_DIVS] = {
    {"x8", 8, 1}, {"x4", 4, 1}, {"x3", 3, 1}, {"x2", 2, 1}, {"x1", 1, 1}, {"/2", 1, 2},
    {"/3", 1, 3}, {"/4", 1, 4}, {"/8", 1, 8}, {"/16", 1, 16}, {"/32", 1, 32}, {"/64", 1, 64}};
_Static_assert(BEATS_ROUND % 64 == 0 && BEATS_ROUND % 3 == 0, "a whole number of cycles in the beats' round");

static const char *const shapes[LFO_SHAPES] = {"Sine", "Triangle", "Saw up", "Saw down", "Square", "Random"};

#define LFO_GLIDE 0.35f                 // a block: a jump takes about 2 ms (at once it would click)

const char *lfo_shape_name(int shape) { return shapes[shape >= 0 && shape < LFO_SHAPES ? shape : 0]; }
const char *lfo_div_name(int div) { return divs[div >= 0 && div < LFO_DIVS ? div : LFO_DIV_BEAT].name; }

float lfo_div_beats(int div)
{
    if (div < 0 || div >= LFO_DIVS) div = LFO_DIV_BEAT;
    return (float)divs[div].beats / divs[div].cycles;
}

int lfo_hz_step(int hz100, int steps)
{
    for (; steps != 0; steps += steps > 0 ? -1 : 1) {
        const int at = steps > 0 ? hz100 : hz100 - 1;       // (down from 1 Hz: by 0.01)
        const int d = at < 100 ? 1 : at < 1000 ? 10 : 50;
        hz100 = steps > 0 ? (hz100 / d + 1) * d : (hz100 - 1) / d * d;
        if (hz100 < LFO_HZ_MIN) hz100 = LFO_HZ_MIN;
        if (hz100 > LFO_HZ_MAX) hz100 = LFO_HZ_MAX;
    }
    return hz100;
}

void lfo_defaults(lfo_data_t *d)
{
    memset(d, 0, sizeof(*d));
    d->div = LFO_DIV_BEAT;
    d->hz100 = 100;
    d->width = 50;
    d->chance = 100;
    d->level = 100;
}

static float triangle(float p)          // from 0 up, as a sine
{
    return p < 0.25f ? 4.0f * p : p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f;
}

IRAM_ATTR float lfo_block(lfo_t *l, const lfo_data_t *d, const beat_t *beat, bool restart)
{
    float p;
    if (d->clocked) {
        const int k = d->div < LFO_DIVS ? d->div : LFO_DIV_BEAT;
        p = divs[k].beats > 1 ? (beat->beat % divs[k].beats + beat->part) / divs[k].beats : beat->part * divs[k].cycles;
        p -= (int)p;
        if (restart) l->offs = p;
        p -= l->offs;
        if (p < 0.0f) p += 1.0f;
    } else {
        l->offs = 0.0f;                 // (the clock's cycles begin with its beats again)
        l->pos += d->hz100 * (0.01f * 0.001f * CLOCK_BLOCK_MS);
        if (l->pos >= 1.0f) l->pos -= (int)l->pos;
        if (restart) l->pos = 0.0f;
        p = l->pos;
    }
    p += d->phase * (1.0f / LFO_PHASES);
    if (p >= 1.0f) p -= 1.0f;
    const bool begins = restart || p < l->phase - 0.5f || l->seed == 0;
    if (begins) {
        l->seed = l->seed * 1664525u + 1013904223u;
        l->rests = (l->seed >> 16) * 100u >> 16 >= d->chance;
        if (!l->rests) {
            l->seed = l->seed * 1664525u + 1013904223u;
            l->held = (int32_t)l->seed * (1.0f / 2147483648.0f);
        }
    }
    l->phase = p;

    float x;
    switch (d->shape) {
        case LFO_TRIANGLE:
        case LFO_SINE:
            if (d->unipolar) p = p < 0.25f ? p + 0.75f : p - 0.25f;     // begins at its lowest
            x = triangle(p);
            if (d->shape == LFO_SINE) {
                const float q = x * x;                                  // sin(x * pi / 2)
                x *= 1.5706268f + q * (-0.6432292f + q * 0.0727102f);
            }
            break;
        case LFO_SAW_UP: x = 2.0f * p - 1.0f; break;
        case LFO_SAW_DOWN: x = 1.0f - 2.0f * p; break;
        case LFO_SQUARE:
            // the shortest pulse and the shortest gap are a block, so that each cycle is a trigger
            x = begins ? (l->high ? -1.0f : 1.0f) : p < 0.01f * d->width ? 1.0f : -1.0f;
            if (l->rests) x = -1.0f;
            l->high = x > 0.0f;
            break;
        default: x = l->held;
    }
    if (d->unipolar) x = 0.5f * (x + 1.0f);
    if (l->rests && d->shape < LFO_SQUARE) x = 0.0f;
    l->raw = x;
    l->out += LFO_GLIDE * (x - l->out);
    return l->out;
}

IRAM_ATTR void lfo_block_all(lfo_t *l, const lfo_data_t *d, int n, const beat_t *beat, const uint8_t *restart, unsigned trigs, unsigned moved, unsigned idle, float *out)
{
    for (int k = 0; k < n; k++) {
        if (idle >> k & 1 && !(trigs & restart[k])) {
            if (!d[k].clocked) {        // (by the clock its place is the beats')
                l[k].offs = 0.0f;
                l[k].pos += d[k].hz100 * (0.01f * 0.001f * CLOCK_BLOCK_MS);
                if (l[k].pos >= 1.0f) l[k].pos -= (int)l[k].pos;
            }
            out[k] = l[k].out;
        } else out[k] = lfo_block(&l[k], &d[k], beat, trigs & restart[k]);
        if (d[k].clocked || moved >> k & 1) continue;
        for (int j = 0; j < k; j++)
            if (!d[j].clocked && !(moved >> j & 1) && d[j].hz100 == d[k].hz100 && restart[j] == restart[k]) {
                l[k].pos = l[j].pos;            // (heard from the next block on)
                break;
            }
    }
}
