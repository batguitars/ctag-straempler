// chorus.c: see chorus.h. (In whole numbers in the loop: the first one, in floats, took 17 us a block and the tape ran dry)
#include "chorus.h"
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"

#define HOT IRAM_ATTR __attribute__((optimize("Os")))       // (in every block)
#define LEN 1024                    // frames, a power of two
#define MASK (LEN - 1)
#define FINE 20                     // bits of a frame's fraction
#define MIDDLE 353.0f               // 8 ms
#define SWING 243.0f                // 5.5 ms each way at Depth 100
#define ROOM 0.25f                  // the line holds sums up to 4 (12 dB over full scale)
#define FADE 0.05f                  // a block's step, on and off: 15 ms

#define SLEW 0.005f                 // a send's, a block

static int16_t *line;
static uint32_t at;
static float phase;                 // 0 to 1
static float depth, width;          // as they are now
static float wet;                   // 0: not heard
static int fill;                    // blocks until the line holds only what was sent since it was switched on
static bool runs;
static float gain[3];               // the sends, as they are now
static int32_t tap[2];              // the delays where the last block ended

static inline __attribute__((always_inline)) float hz_of(int rate)      // (squared: slow ones finer)
{
    const float r = rate * 0.01f;
    return 0.05f + 5.95f * r * r;
}

float chorus_hz(int rate) { return hz_of(rate); }

bool chorus_init(void)
{
    line = heap_caps_calloc(LEN, sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return line != NULL;
}

// -1 to 1, x in turns, 0 or more: a sine within 0.1 %
static inline __attribute__((always_inline)) float wave(float x)
{
    x -= (int)x;
    x = x < 0.5f ? x * 4.0f - 1.0f : 3.0f - x * 4.0f;       // a triangle, -1 to 1 and back
    const float y = x * x;
    return x * (1.5706268f + y * (-0.6432292f + y * 0.0727102f));
}

// d: the two delays, in 1 / 2^FINE frames; they are where the block ends after it
static IRAM_ATTR __attribute__((noinline)) void run(const float *send, float *out, int frames, int32_t *d, const int32_t *step, float g, float dg)
{
    int16_t *const ln = line;
    uint32_t w = at;
    int32_t l = d[0], r = d[1];
    const int32_t dl = step[0], dr = step[1];
    for (int i = 0; i < frames; i++, w++)
    {
        int32_t in = (int32_t)(send[i] * (ROOM * 32767.0f) + 32768.5f);         // (rounded)
        in = in > 65535 ? 65535 : in < 1 ? 1 : in;
        ln[w & MASK] = (int16_t)(in - 32768);
        l += dl;
        r += dr;
        g += dg;
        const uint32_t pl = w - (l >> FINE), pr = w - (r >> FINE);
        const int32_t a = ln[pl & MASK], b = ln[pr & MASK];
        // (14 bits between two samples: 15 + 14 bits, nothing lost)
        out[2 * i] += g * (float)(a * 16384 + (ln[(pl - 1) & MASK] - a) * ((l >> (FINE - 14)) & 16383));
        out[2 * i + 1] += g * (float)(b * 16384 + (ln[(pr - 1) & MASK] - b) * ((r >> (FINE - 14)) & 16383));
    }
    at = w;
    d[0] = l;
    d[1] = r;
}

HOT float chorus_send(const chorus_data_t *d, int k)
{
    const float want = (k == 2 ? d->in_send : d->send[k]) * 0.01f;
    if (!runs) return gain[k] = d->is_active ? want : 0.0f;
    const float by = want - gain[k];                    // (0 to 100 % in 0.15 s: each step is 46 dB down, not heard)
    return gain[k] = by > SLEW ? gain[k] + SLEW : by < -SLEW ? gain[k] - SLEW : want;
}

HOT void chorus_process(const chorus_data_t *d, const float *send, float *out, int frames)
{
    if (!line || (!d->is_active && wet == 0.0f))
    {
        runs = false;
        return;
    }
    if (!runs)                      // switched on
    {
        runs = true;
        fill = LEN / frames + 1;
        depth = d->depth * 0.01f;
        width = d->width * 0.01f;
        tap[0] = tap[1] = (int32_t)(MIDDLE * (1 << FINE));
    }
    depth += (d->depth * 0.01f - depth) * 0.02f;        // (35 ms)
    width += (d->width * 0.01f - width) * 0.02f;
    phase += hz_of(d->rate) * frames * (1.0f / 44100.0f);
    if (phase >= 1.0f) phase -= 1.0f;
    const float was = wet, per = 1.0f / frames, swing = SWING * depth;
    if (fill) fill--;
    else wet = d->is_active ? (wet + FADE > 1.0f ? 1.0f : wet + FADE) : wet - FADE < 0.0f ? 0.0f : wet - FADE;
    const float to[2] = {MIDDLE + swing * wave(phase), MIDDLE + swing * wave(phase + 0.5f * width)};
    const int32_t step[2] = {((int32_t)(to[0] * (1 << FINE)) - tap[0]) / frames, ((int32_t)(to[1] * (1 << FINE)) - tap[1]) / frames};
    const float full = 1.0f / (ROOM * 32767.0f * 16384.0f);
    run(send, out, frames, tap, step, was * full, (wet - was) * per * full);
}
