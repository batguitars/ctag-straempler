// net_in.c: see net_in.h
#include "net_in.h"

#define OUT_RATE 44100.0f
#define PULL_S 10.0f            // off the target: back in about this time
#define PULL_MAX 0.002f
#define MEAN 0.0007f            // a block's part in the average: about 1 s

void net_in_init(net_in_t *n, int16_t *buf, uint32_t size, uint32_t target)
{
    *n = (net_in_t){.buf = buf, .size = size, .target = target};
}

static bool room(net_in_t *n, uint32_t w, uint32_t frames)
{
    return w + frames - atomic_load_explicit(&n->r, memory_order_acquire) <= n->size - 8;
}

// total lost frames from w on: what came before them, played backwards and faded out, into what comes after them,
// the same way: no step at either end. Longer than a packet: silence in the middle
static void bridge(net_in_t *n, uint32_t w, uint32_t total, const int16_t *x, uint32_t frames, int channels)
{
    const uint32_t mask = n->size - 1, len = total < frames ? total : frames, had = w < len ? w : len;
    const float per = 1.0f / (len + 1);
    for (uint32_t i = 0; i < total; i++)
    {
        const uint32_t left = total - i;            // (to the first new one)
        const float a = i < had ? 1.0f - (i + 1) * per : 0.0f, b = left <= len ? 1.0f - left * per : 0.0f;
        const int16_t *from = n->buf + 2 * ((w - 1 - (i < had ? i : 0)) & mask), *to = x + (left <= len ? left - 1 : 0) * channels;
        int16_t *out = n->buf + 2 * ((w + i) & mask);
        out[0] = (int16_t)(a * from[0] + b * to[0]);
        out[1] = (int16_t)(a * from[1] + b * to[channels > 1]);
    }
}

void net_in_put(net_in_t *n, uint64_t count, const int16_t *x, uint32_t frames, int channels, uint32_t rate)
{
    uint32_t w = atomic_load_explicit(&n->w, memory_order_relaxed);
    if (channels < 1 || frames == 0 || rate < 8000 || rate > 192000) return;
    if (n->begun && count < n->next && n->next - count < 1000) return;      // (twice, or too late for its place)
    if (n->begun && count > n->next && count - n->next < 1000)
    {
        const uint32_t miss = (uint32_t)(count - n->next);
        atomic_fetch_add(&n->lost, miss);
        uint32_t total = 0;
        while (total < miss * frames && room(n, w, total + frames)) total += frames;
        bridge(n, w, total, x, frames, channels);
        w += total;
    }
    n->next = count + 1;
    n->begun = true;
    atomic_store(&n->rate, rate);
    if (!room(n, w, frames)) atomic_fetch_add(&n->dropped, 1);
    else
        for (uint32_t i = 0; i < frames; i++, w++, x += channels)
        {
            int16_t *to = n->buf + 2 * (w & (n->size - 1));
            to[0] = x[0];
            to[1] = x[channels > 1];
        }
    atomic_store_explicit(&n->w, w, memory_order_release);
}

static inline float cubic(float a, float b, float c, float d, float f)
{
    const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * f + c2) * f + c1) * f + b;
}

void net_in_note(net_in_t *n)
{
    const uint32_t have = atomic_load_explicit(&n->w, memory_order_acquire) - atomic_load_explicit(&n->r, memory_order_relaxed);
    if (have > 2 * n->target) n->plays = false;     // (net_in_get begins target frames back)
}

bool net_in_get(net_in_t *n, float *left, float *right, int n_frames)
{
    const uint32_t w = atomic_load_explicit(&n->w, memory_order_acquire), mask = n->size - 1;
    uint32_t r = atomic_load_explicit(&n->r, memory_order_relaxed);
    const uint32_t have = w - r;
    float gain = 1.0f, fade = 0.0f;
    if (!n->plays)
    {
        if (have < n->target)
        {
            for (int i = 0; i < n_frames; i++) left[i] = right[i] = 0.0f;
            return false;
        }
        r = w - n->target;          // (the newest: what came before is late already)
        n->avg = n->target;
        n->frac = 0.0f;
        n->plays = true;
        gain = 0.0f;
        fade = 1.0f / n_frames;
    }
    n->avg += (w - r - n->avg) * MEAN;
    float pull = (n->avg - n->target) / (PULL_S * OUT_RATE);
    pull = pull > PULL_MAX ? PULL_MAX : pull < -PULL_MAX ? -PULL_MAX : pull;
    const float step = atomic_load_explicit(&n->rate, memory_order_relaxed) / OUT_RATE * (1.0f + pull);
    if (w - r < 2 * step * n_frames + 8)        // the last block there is: faded out, then it fills up again
    {
        gain = 1.0f;
        fade = -1.0f / n_frames;
        n->plays = false;
        atomic_fetch_add(&n->gaps, 1);
    }
    float f = n->frac;
    for (int i = 0; i < n_frames; i++)
    {
        const int16_t *a = n->buf + 2 * (r & mask), *b = n->buf + 2 * ((r + 1) & mask), *c = n->buf + 2 * ((r + 2) & mask), *d = n->buf + 2 * ((r + 3) & mask);
        const float g = gain * (1.0f / 32768.0f);
        left[i] = g * cubic(a[0], b[0], c[0], d[0], f);
        right[i] = g * cubic(a[1], b[1], c[1], d[1], f);
        gain += fade;
        f += step;
        const int on = (int)f;
        r += on;
        f -= on;
    }
    n->frac = f;
    atomic_store_explicit(&n->r, r, memory_order_release);
    return true;
}
