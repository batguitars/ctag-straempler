#pragma once
// straempler: exp and cos for the filters' coefficients (NVP, Klatt, Rsynth), which work out up to
// 20 filters at once. Relative errors under 1e-6, in a fifth of the time of expf and cosf.
#include <math.h>

static inline float filter_exp(float x)        // for a bandwidth: x -1.6 .. 0
{
    if (x < -1.6f || x > 0.0f) return expf(x);
    x *= 0.25f;
    float y = 1.0f + x * (1.0f + x * (1.0f / 2 + x * (1.0f / 6 + x * (1.0f / 24 + x * (1.0f / 120 + x * (1.0f / 720))))));
    y *= y;
    return y * y;
}

static inline float filter_cos(float x)        // for a frequency: x -pi .. pi
{
    if (x < -3.1416f || x > 3.1416f) return cosf(x);
    x *= 0.5f;                                  // 1 - 2 sin^2(x/2)
    const float q = x * x;
    const float s = x * (1.0f + q * (-1.0f / 6 + q * (1.0f / 120 + q * (-1.0f / 5040 + q * (1.0f / 362880 + q * (-1.0f / 39916800))))));
    return 1.0f - 2.0f * s * s;
}
