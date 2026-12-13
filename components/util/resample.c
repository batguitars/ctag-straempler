#include "resample.h"

/*
 * The input is seen as one stream x[]: x[-2..0] are the last three frames of the previous
 * blocks (silence before the first), x[1..n] the current block. An output frame at
 * position p (32.32 fixed point, i = floor(p), t = p - i) lies on the cubic through
 * x[i - 1] .. x[i + 2], so it needs x[i + 2]: after a block, p can be down to
 * -1 (between x[-1] and x[0]). p starts at 1, so the first output frame is the first input
 * frame.
 */

void resampler_init(resampler_t *r, int in_rate, int out_rate)
{
    r->step = ((uint64_t)in_rate << 32) / (uint64_t)out_rate;
    r->pos = 1ll << 32;
    for (int k = 0; k < 3; k++) r->hist[k][0] = r->hist[k][1] = 0;
}

int resampler_max_out(const resampler_t *r, int in_frames)
{
    return (int)((((uint64_t)in_frames << 32) / r->step) + 2);
}

static inline int32_t x_at(const resampler_t *r, const int16_t *in, int64_t k, int c)
{
    return k <= 0 ? r->hist[k + 2][c] : in[2 * (k - 1) + c];
}

static inline int16_t clamp16(float v)
{
    return v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int16_t)(v + (v >= 0 ? 0.5f : -0.5f));
}

int resampler_process(resampler_t *r, const int16_t *in, int in_frames, int16_t *out, int out_cap)
{
    int n = 0;
    if (in_frames <= 0) return 0;
    while (n < out_cap) {
        int64_t i = r->pos >> 32;                  /* floor, also below 0 */
        if (i + 2 > in_frames) break;              /* x[i + 2] is in the next block */
        float t = (float)(uint32_t)r->pos * (1.0f / 4294967296.0f);
        for (int c = 0; c < 2; c++) {
            float x0 = (float)x_at(r, in, i - 1, c), x1 = (float)x_at(r, in, i, c);
            float x2 = (float)x_at(r, in, i + 1, c), x3 = (float)x_at(r, in, i + 2, c);
            /* 4-point Lagrange: the cubic through x[i - 1] .. x[i + 2] */
            float tp = t + 1.0f, tm = t - 1.0f, tm2 = t - 2.0f;
            float v = x0 * (-t * tm * tm2 * (1.0f / 6.0f)) + x1 * (tp * tm * tm2 * 0.5f)
                    + x2 * (-tp * t * tm2 * 0.5f) + x3 * (tp * t * tm * (1.0f / 6.0f));
            out[2 * n + c] = clamp16(v);
        }
        n++;
        r->pos += (int64_t)r->step;
    }
    /* out_cap too small: drop the rest of this block's output */
    if ((r->pos >> 32) + 2 <= in_frames)
        r->pos = (int64_t)(in_frames - 1) << 32;
    /* x[n - 2 .. n] become the history */
    int16_t h[3][2];
    for (int k = 0; k < 3; k++)
        for (int c = 0; c < 2; c++) h[k][c] = (int16_t)x_at(r, in, in_frames - 2 + k, c);
    for (int k = 0; k < 3; k++) r->hist[k][0] = h[k][0], r->hist[k][1] = h[k][1];
    r->pos -= (int64_t)in_frames << 32;
    return n;
}

int resampler_finish(resampler_t *r, int16_t *out, int out_cap)
{
    /* the outputs up to the last input frame, x[0] (p <= 0): x[1] and x[2] repeat it */
    int pending = 0;
    for (int64_t p = r->pos; p <= 0; p += (int64_t)r->step) pending++;
    if (pending > out_cap) pending = out_cap;
    const int16_t pad[4] = { r->hist[2][0], r->hist[2][1], r->hist[2][0], r->hist[2][1] };
    return resampler_process(r, pad, 2, out, pending);
}
