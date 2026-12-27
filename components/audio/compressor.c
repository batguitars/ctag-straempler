// compressor.c: see compressor.h
#include "compressor.h"
#include "tape_deck.h"
#include "esp_attr.h"

#define HOT IRAM_ATTR __attribute__((optimize("Os")))
#define DB_OCT 6.0206f              // a factor of two
#define KNEE 6.0f                   // dB
#define ATTACK 0.135f               // a block's part of the way: 5 ms
#define RELEASE 0.006f              // 120 ms
#define TOP (-0.2f)                 // dB: a peak is not made louder than this
#define GLIDE 0.03f                 // a block's step of a setting: all of it in 24 ms
#define DUCK_IN (1.0f / 6.0f)       // down in 4 ms
#define DUCK_BEATS 0.75f            // and back

typedef union { float f; int32_t i; } bits_t;

// (always_inline: built for size, GCC left them as functions, in flash)

static inline __attribute__((always_inline)) float log2_near(float x)      // within 0.01 (0.06 dB)
{
    bits_t b = {x};
    const int e = (b.i >> 23) - 128;
    b.i = (b.i & 0x7fffff) | 0x3f800000;
    return e + ((-1.0f / 3.0f) * b.f + 2.0f) * b.f - 2.0f / 3.0f;
}

static inline __attribute__((always_inline)) float exp2_near(float x)      // within 0.02 %
{
    if (x < -60.0f) return 0.0f;
    int e = (int)x;
    if (x < e) e--;
    const float f = x - e;
    const bits_t b = {.i = (e + 127) << 23};
    return b.f * (1.0f + f * (0.6960656f + f * (0.2244943f + f * 0.0794415f)));
}

static inline __attribute__((always_inline)) float toward(float is, float to)
{
    return to > is + GLIDE ? is + GLIDE : to < is - GLIDE ? is - GLIDE : to;
}

void comp_init(comp_t *c) { *c = (comp_t){.gain = 1.0f, .open = 1.0f, .x = 1.0f}; }

// the largest value, by the bits of the floats without their sign: they are in the floats' order (a third of the time)
static inline __attribute__((always_inline)) int32_t largest(const float *s, int n, int32_t most)
{
    const bits_t *const b = (const bits_t *)s;
    for (int i = 0; i < n; i++)
    {
        const int32_t a = b[i].i & 0x7fffffff;
        if (a > most) most = a;
    }
    return most;
}

// the gain for a block with this peak (c->amount not 0); *quick: it must be there in a few samples
static HOT __attribute__((noinline)) float gain_for(comp_t *c, float peak, bool *quick)
{
    const float level = DB_OCT * log2_near(peak), from = -8.0f - 22.0f * c->amount;
    const float ratio = 1.0f + 5.0f * c->amount, slope = 5.0f * c->amount * (1.0f / ratio), up = -0.65f * slope * from;
    float over = level - from;
    over = over <= -0.5f * KNEE ? 0.0f : over < 0.5f * KNEE ? (over + 0.5f * KNEE) * (over + 0.5f * KNEE) * (0.5f / KNEE) : over;
    const float to = slope * over;
    c->less += (to - c->less) * (to > c->less ? ATTACK : RELEASE);
    // the loudness made up must not send a peak over the top: down at once, and back as slowly as from any other
    float least = up + level - TOP;
    if (least > up) least = up;
    if (c->less < least) c->less = least, *quick = c->gain * peak > 1.02f;      // (at once only if it would go over)
    return 1.0f + c->mix * (exp2_near((up - c->less) * (1.0f / DB_OCT)) - 1.0f);
}

HOT void comp_block(comp_t *c, float amount, float mix, float duck, float *s, const float *keep, int frames, bool hit, float back)
{
    c->amount = toward(c->amount, amount);
    c->mix = toward(c->mix, mix);
    c->duck = toward(c->duck, duck);
    if (hit) c->x = 0.0f;
    if (c->amount == 0.0f && c->duck == 0.0f && c->gain == 1.0f && c->open == 1.0f)     // the sound untouched
    {
        c->less = 0.0f;
        c->x = 1.0f;
        c->down = 0.0f;
        return;
    }

    float gain = 1.0f;
    bool quick = false;
    if (c->amount > 0.0f)
    {
        const bits_t least = {1e-5f}, top = {.i = largest(s, 2 * frames, least.i)};
        gain = gain_for(c, top.f, &quick);
    }
    else c->less = 0.0f;

    // the duck: down in 4 ms, back in an S over 3/4 of a beat
    float down = 1.0f - c->x * c->x * (3.0f - 2.0f * c->x);
    if (c->x == 0.0f && c->down + DUCK_IN < 1.0f) down = c->down + DUCK_IN;
    else if (c->x < 1.0f) c->x = c->x + back < 1.0f ? c->x + back : 1.0f;
    c->down = down;
    const float open = 1.0f - c->duck * down;

    const int n = quick ? 8 : frames;       // (frames: a power of two, 8 at least)
    const float per = quick ? 1.0f / 8.0f : 1.0f / frames;
    float g = c->gain * c->open, k = c->gain - g;
    const float dg = (gain * open - g) * per, dk = (gain * (1.0f - open) - k) * per;
    if (k == 0.0f && dk == 0.0f) keep = 0;
    for (int at = 0; at < 2 * frames; at += 2 * n)          // (n frames of the way, then none)
    {
        float *restrict o = s + at;
        const float by = at ? 0.0f : dg, kby = at ? 0.0f : dk;
        if (keep)
        {
            const float *restrict v = keep + at;
            for (int i = 0; i < 2 * n; i += 2)
            {
                g += by, k += kby;
                o[i] = o[i] * g + v[i] * k;
                o[i + 1] = o[i + 1] * g + v[i + 1] * k;
            }
        }
        else for (int i = 0; i < 2 * n; i += 2)
        {
            g += by;
            o[i] *= g;
            o[i + 1] *= g;
        }
    }
    c->gain = gain;
    c->open = open;
}

// ---- a voice's: after its filter, before pan and sends

static HOT void scale(float *s, int n, int ramp, float from, float to)
{
    const float by = (to - from) / ramp;
    for (int i = 0; i < ramp; i++) s[i] *= from += by;
    for (int i = ramp; i < n; i++) s[i] *= to;
}

HOT void comp_voice(comp_t *c, float amount, float mix, float *l, float *r, int n, float env)
{
    c->amount = toward(c->amount, amount);
    c->mix = toward(c->mix, mix);
    float gain = 1.0f;
    bool quick = false;
    if (c->amount > 0.0f)
    {
        int32_t most = largest(l, n, 0);
        if (r) most = largest(r, n, most);
        const bits_t top = {.i = most};
        gain = gain_for(c, top.f * env + 1e-5f, &quick);
    }
    else c->less = 0.0f;
    if (gain == 1.0f && c->gain == 1.0f) return;
    const int ramp = quick && n > 8 ? 8 : n;
    scale(l, n, ramp, c->gain, gain);
    if (r) scale(r, n, ramp, c->gain, gain);
    c->gain = gain;
}

// ---- the main one

static comp_t it = {.gain = 1.0f, .open = 1.0f, .x = 1.0f};
static volatile float most;         // for the page
static volatile bool asked;

HOT int comp_main_keeps(const comp_data_t *d)
{
    if (d->duck_by == COMP_DUCK_BEAT || !((d->is_active && d->duck > 0) || it.open < 1.0f)) return -1;
    return d->duck_by == COMP_DUCK_VOICE2;
}

HOT void comp_main(const comp_data_t *d, float *sum, const float *own, int frames, int at, float bpm)
{
    const float on = d->is_active ? 0.01f : 0.0f;
    const int by = d->duck_by == COMP_DUCK_BEAT ? DECK_AT_BEAT : d->duck_by == COMP_DUCK_VOICE2 ? DECK_AT_TRIG2 : DECK_AT_TRIG1;
    comp_block(&it, d->amount * on, d->mix * 0.01f, d->duck * on, sum, by == DECK_AT_BEAT ? 0 : own, frames, on > 0.0f && at & by,
               bpm * frames * (1.0f / (60.0f * 44100.0f * DUCK_BEATS)));
    const float less = it.mix * it.less + (it.open < 1.0f ? -DB_OCT * log2_near(it.open + 0.001f) : 0.0f);
    if (asked || less > most) most = less, asked = false;
}

float comp_main_reduction(void)
{
    const float v = most;
    asked = true;
    return v;
}
