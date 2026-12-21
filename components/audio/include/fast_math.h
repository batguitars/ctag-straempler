#pragma once
#include <stdint.h>
// 2^x without powf (newlib's exp2f calls powf: about 15 us on the ESP32, from flash). The
// whole part goes into the exponent, the fraction through a degree-6 polynomial (least squares,
// relative error about 2e-9 in double; in float about 1e-7, 0.0002 cents). x within +-126.
static inline float fast_exp2f(float x)
{
    if (x < -126.0f) x = -126.0f;
    if (x > 126.0f) x = 126.0f;
    int i = (int)x;
    if ((float)i > x) i--;                  // floor
    const float f = x - (float)i;
    float p = 2.1613165807e-04f;
    p = p * f + 1.2467562572e-03f;
    p = p * f + 9.6755126166e-03f;
    p = p * f + 5.5485229880e-02f;
    p = p * f + 2.4022932309e-01f;
    p = p * f + 6.9314704243e-01f;
    p = p * f + 1.0f;
    union { float f; uint32_t u; } v = { p };
    v.u += (uint32_t)i << 23;
    return v.f;
}

// log2(x) without logf (newlib's log2f calls logf, from flash). The exponent's bits give the
// whole part; the mantissa, taken to sqrt(1/2)..sqrt(2), a degree-8 polynomial (least squares,
// within 5e-8 in double: 0.00006 cents as 12 * log2). x > 0; 0, negatives and NaN give -126.
static inline float fast_log2f(float x)
{
    union { float f; uint32_t u; } v = { x };
    if (!(x > 1.1754944e-38f)) return -126.0f;     // (no denormals, zero, negatives, NaN)
    int e = (int)((v.u >> 23) & 0xff) - 127;
    v.u = (v.u & 0x007fffff) | 0x3f800000;          // the mantissa, 1..2
    if (v.f > 1.41421356f) { v.f *= 0.5f; e++; }    // sqrt(1/2)..sqrt(2)
    const float t = v.f - 1.0f;
    float p = -1.4302387845e-01f;
    p = p * t + 2.3571556579e-01f;
    p = p * t - 2.5049733869e-01f;
    p = p * t + 2.8688511332e-01f;
    p = p * t - 3.6006466385e-01f;
    p = p * t + 4.8093231918e-01f;
    p = p * t - 7.2135757463e-01f;
    p = p * t + 1.4426948208e+00f;
    return (float)e + p * t;
}
