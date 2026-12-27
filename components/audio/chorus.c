// chorus.c: see chorus.h
#include "chorus.h"
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"

#define LEN 1024                    // frames, a power of two
#define MASK (LEN - 1)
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
static float tap[2];                // where the last block ended

float chorus_hz(int rate)           // (squared: slow ones finer)
{
    const float r = rate * 0.01f;
    return 0.05f + 5.95f * r * r;
}

bool chorus_init(void)
{
    line = heap_caps_calloc(LEN, sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return line != NULL;
}

// -1 to 1, x in turns, 0 or more: a sine within 0.1 %
static inline float wave(float x)
{
    x -= (int)x;
    x = x < 0.5f ? x * 4.0f - 1.0f : 3.0f - x * 4.0f;       // a triangle, -1 to 1 and back
    const float y = x * x;
    return x * (1.5706268f + y * (-0.6432292f + y * 0.0727102f));
}

static IRAM_ATTR __attribute__((noinline, optimize("Os"))) void run(const float *send, float *out, int frames, const float *d, const float *step, float g, float dg)
{
    uint32_t w = at;
    float l = d[0], r = d[1];
    for (int i = 0; i < frames; i++, w++)
    {
        float in = (send[2 * i] + send[2 * i + 1]) * (0.5f * ROOM * 32767.0f);
        in = in > 32767.0f ? 32767.0f : in < -32767.0f ? -32767.0f : in;
        line[w & MASK] = (int16_t)((int)(in + 32768.5f) - 32768);       // (rounded)
        l += step[0];
        r += step[1];
        g += dg;
        const int li = (int)l, ri = (int)r;
        const float a = line[(w - li) & MASK], b = line[(w - ri) & MASK];
        out[2 * i] += g * (a + (l - li) * (line[(w - li - 1) & MASK] - a));
        out[2 * i + 1] += g * (b + (r - ri) * (line[(w - ri - 1) & MASK] - b));
    }
    at = w;
}

float chorus_send(const chorus_data_t *d, int k)
{
    const float want = (k == 2 ? d->in_send : d->send[k]) * 0.01f;
    if (!runs) return gain[k] = d->is_active ? want : 0.0f;
    const float by = want - gain[k];                    // (0 to 100 % in 0.15 s: each step is 46 dB down, not heard)
    return gain[k] = by > SLEW ? gain[k] + SLEW : by < -SLEW ? gain[k] - SLEW : want;
}

void chorus_process(const chorus_data_t *d, const float *send, float *out, int frames)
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
        tap[0] = tap[1] = MIDDLE;
    }
    depth += (d->depth * 0.01f - depth) * 0.02f;        // (35 ms)
    width += (d->width * 0.01f - width) * 0.02f;
    phase += chorus_hz(d->rate) * frames * (1.0f / 44100.0f);
    if (phase >= 1.0f) phase -= 1.0f;
    const float was = wet, per = 1.0f / frames, swing = SWING * depth;
    if (fill) fill--;
    else wet = d->is_active ? (wet + FADE > 1.0f ? 1.0f : wet + FADE) : wet - FADE < 0.0f ? 0.0f : wet - FADE;
    const float to[2] = {MIDDLE + swing * wave(phase), MIDDLE + swing * wave(phase + 0.5f * width)};
    const float step[2] = {(to[0] - tap[0]) * per, (to[1] - tap[1]) * per};
    const float full = 1.0f / (ROOM * 32767.0f);
    run(send, out, frames, tap, step, was * full, (wet - was) * per * full);
    tap[0] = to[0];
    tap[1] = to[1];
}
