// The voices' filter (vfilter.h). The core is the trapezoidal (zero-delay-feedback) state-
// variable filter of Mutable Instruments' stmlib (stmlib/dsp/filter.h, class Svf, Copyright
// 2014 Emilie Gillet, MIT licence), in C: one pass gives low-pass, band-pass and high-pass
// together, and it stays stable when its settings move every sample. As in Plaits' VA VCF,
// two in a row make 24 dB/oct. A soft limit on the band-pass integrator lets the damping go
// below 0 at the top of the resonance: the filter then sings by itself at a held level.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of this
// software and associated documentation files (the "Software"), to deal in the Software
// without restriction, including without limitation the rights to use, copy, modify, merge,
// publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons
// to whom the Software is furnished to do so, subject to the following conditions: The above
// copyright notice and this permission notice shall be included in all copies or substantial
// portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.

#include "vfilter.h"
#include <math.h>
#include <string.h>
#include "esp_attr.h"
#include "fast_math.h"

#define FS 44100.0f
#define K_24_A 0.5412f              // 24 dB: a Butterworth pair, Q 1.307 and 0.541
#define K_24_B 1.8478f
#define Q_TOP 100.0f                // the Q at RES_RING; above it the damping falls below 0
#define RES_RING 0.95f
#define K_SING -0.012f              // the damping at Resonance 100 %
// the limit on the integrators: straight up to a, then a soft knee to 1.5 a. a follows the
// damping: LIM_FREE while it is LIM_K or more (the peaks of a playing sound untouched), down to
// LIM_SING as it reaches 0 and below (the level the filter sings at, about half the full scale)
#define LIM_FREE 4.0f
#define LIM_SING 0.4f
#define LIM_K 0.05f
#define SING_HZ 440.0f              // below it a singing filter's damping is lower still: it
                                    // starts as soon (its growth goes with the damping x the pitch)
#define SEED 1e-5f                  // left in after a reset, so a filter set to sing starts

// tan(pi x) for x up to 0.45 (stmlib's FREQUENCY_ACCURATE polynomial)
static inline float vf_tan(float x)
{
    if (x > 0.45f) x = 0.45f;
    const float pi = 3.14159265f, pi3 = pi * pi * pi, pi5 = pi3 * pi * pi, pi7 = pi5 * pi * pi,
                pi9 = pi7 * pi * pi, pi11 = pi9 * pi * pi;
    const float a = 3.333314036e-01f * pi3, b = 1.333923995e-01f * pi5, c = 5.33740603e-02f * pi7,
                d = 2.900525e-03f * pi9, e = 9.5168091e-03f * pi11;
    const float x2 = x * x;
    return x * (pi + x2 * (a + x2 * (b + x2 * (c + x2 * (d + x2 * e)))));
}

IRAM_ATTR float vfilter_damping(float res)
{
    if (res <= 0.0f) return 1.41421356f;
    if (res < RES_RING)     // Q from 0.707 to Q_TOP, evenly in octaves of Q
        return 1.41421356f * fast_exp2f(-res * (1.0f / RES_RING) * 7.14385f);   // log2(100 / 0.707)
    if (res > 1.0f) res = 1.0f;
    return (1.0f / Q_TOP) + (res - RES_RING) * (1.0f / (1.0f - RES_RING)) * (K_SING - 1.0f / Q_TOP);
}

static inline float limit(float x, float a, float inv_c)
{
    const float m = fabsf(x);
    if (m <= a) return x;
    float u = (m - a) * inv_c;      // (c = a / 2)
    if (u > 1.5f) u = 1.5f;
    const float y = a + 0.5f * a * (u - (4.0f / 27.0f) * u * u * u);
    return x < 0.0f ? -y : y;
}

void vfilter_reset(vfilter_t *f)
{
    memset(f->s1, 0, sizeof(f->s1));
    memset(f->s2, 0, sizeof(f->s2));
    f->s1[0][0] = f->s1[0][1] = SEED;
}

static IRAM_ATTR void stage_target(vfilter_t *f, int s, float hz, float k)
{
    if (hz < VF_HZ_MIN) hz = VF_HZ_MIN;
    if (hz > 19000.0f) hz = 19000.0f;
    if (k < 0.0f && hz < SING_HZ) k *= SING_HZ / hz;
    const float g = vf_tan(hz * (1.0f / FS));
    f->tg[s] = g;
    f->tk[s] = k;
    f->th[s] = 1.0f / (1.0f + k * g + g * g);
    const float a = k >= LIM_K ? LIM_FREE : k <= 0.0f ? LIM_SING : LIM_SING + (LIM_FREE - LIM_SING) * (k * (1.0f / LIM_K));
    f->lim[s] = a;
    f->lim_inv_c[s] = 2.0f / a;
}

IRAM_ATTR void vfilter_set(vfilter_t *f, const vfilter_params_t *p, bool jump)
{
    const vfilter_params_t *o = &f->set;    // nothing moved since the last block: the targets stand
    if (f->primed && !jump && p->type == o->type && p->slope24 == o->slope24 && p->hz == o->hz &&
        p->res == o->res && p->width == o->width && p->morph == o->morph)
        return;
    f->set = *p;
    const float k = vfilter_damping(p->res);
    f->tgain = 1.0f;
    f->tmix[0] = f->tmix[1] = f->tmix[2] = 0.0f;
    switch (p->type) {
    case VF_LP:
    case VF_HP:
        stage_target(f, 0, p->hz, p->slope24 ? k * K_24_A : k);
        stage_target(f, 1, p->hz, K_24_B);
        break;
    case VF_BP: {           // a high-pass and a low-pass Width octaves apart, around hz
        float w = p->width < VF_WIDTH_MIN ? VF_WIDTH_MIN : p->width > VF_WIDTH_MAX ? VF_WIDTH_MAX : p->width;
        const float half = fast_exp2f(0.5f * w);
        stage_target(f, 0, p->hz / half, k);
        stage_target(f, 1, p->hz * half, k);
        f->tgain = 1.0f + fast_exp2f(-2.0f * w);   // the centre's loss at Resonance 0, made up
        break;
    }
    case VF_NOTCH: {        // Width octaves between the -3 dB points
        float w = p->width < VF_WIDTH_MIN ? VF_WIDTH_MIN : p->width > VF_WIDTH_MAX ? VF_WIDTH_MAX : p->width;
        const float r = fast_exp2f(w);
        stage_target(f, 0, p->hz, (r - 1.0f) / sqrtf(r));
        break;
    }
    default: {              // Morph
        float m = p->morph < 0.0f ? 0.0f : p->morph > 1.0f ? 1.0f : p->morph;
        stage_target(f, 0, p->hz, k);
        if (m < 0.5f) {
            f->tmix[0] = 1.0f - 2.0f * m;
            f->tmix[1] = 2.0f * m;
        } else {
            f->tmix[1] = 2.0f - 2.0f * m;
            f->tmix[2] = 2.0f * m - 1.0f;
        }
        break;
    }
    }
    if (p->type != f->type || p->slope24 != f->slope24) {   // another shape: no glide, and the
        jump = true;                                         // second stage starts clean
        memset(f->s1[1], 0, sizeof(f->s1[1]));
        memset(f->s2[1], 0, sizeof(f->s2[1]));
    }
    f->type = p->type;
    f->slope24 = p->slope24;
    if (jump || !f->primed) {
        memcpy(f->g, f->tg, sizeof(f->g));
        memcpy(f->k, f->tk, sizeof(f->k));
        memcpy(f->h, f->th, sizeof(f->h));
        memcpy(f->mix, f->tmix, sizeof(f->mix));
        f->gain = f->tgain;
        f->primed = true;
    }
}

// One stage over one channel's block, in place: a pass of its own per stage and channel, its
// state and settings in registers (2026-12: all stages and channels in one pass had twice the
// FPU's 16 registers' worth, and most of the time went into reloading them). want: which output;
// gl: the settings sample by sample (a glide), NULL: held.
enum { OUT_LP, OUT_HP, OUT_MIX };
#define VF_MAX_N 32             // samples a block (a voice's block)

typedef struct {
    float g[VF_MAX_N], kg[VF_MAX_N], h[VF_MAX_N];
} glide_t;

static inline __attribute__((always_inline)) void stage_pass(vfilter_t *f, int s, int c, float *x, int n, int want,
                                                             const glide_t *gl, float mix[3][VF_MAX_N])
{
    float g = f->g[s], kg = f->k[s] + g, h = f->h[s];
    const float a = f->lim[s], ic = f->lim_inv_c[s], a2 = 2.0f * a, ic2 = 0.5f * ic;
    float s1 = f->s1[s][c], s2 = f->s2[s][c];
    for (int i = 0; i < n; i++) {
        if (gl) {
            g = gl->g[i];
            kg = gl->kg[i];
            h = gl->h[i];
        }
        const float hp = (x[i] - kg * s1 - s2) * h;
        const float bp = g * hp + s1;
        s1 = limit(g * hp + bp, a, ic);
        const float lp = g * bp + s2;
        s2 = limit(g * bp + lp, a2, ic2);
        x[i] = want == OUT_LP ? lp : want == OUT_HP ? hp : mix ? mix[0][i] * lp + mix[1][i] * bp + mix[2][i] * hp : lp + hp;
    }
    f->s1[s][c] = s1;
    f->s2[s][c] = s2;
}

// (a loop each for low-pass and high-pass; the others share one)
static IRAM_ATTR __attribute__((noinline)) void stage_lp(vfilter_t *f, int s, int c, float *x, int n, const glide_t *gl)
{
    if (gl) stage_pass(f, s, c, x, n, OUT_LP, gl, NULL);
    else stage_pass(f, s, c, x, n, OUT_LP, NULL, NULL);
}

static IRAM_ATTR __attribute__((noinline)) void stage_hp(vfilter_t *f, int s, int c, float *x, int n, const glide_t *gl)
{
    if (gl) stage_pass(f, s, c, x, n, OUT_HP, gl, NULL);
    else stage_pass(f, s, c, x, n, OUT_HP, NULL, NULL);
}

// g and k glide; h = 1 / (1 + k g + g g) follows them by a Newton step a sample (from its
// exact value at the block's start): glided on its own it did not match them, and a big
// move went unstable. False: nothing moves.
static IRAM_ATTR bool stage_glide(const vfilter_t *f, int s, glide_t *gl, int n, float inv)
{
    float g = f->g[s], k = f->k[s], h = f->h[s];
    const float dg = (f->tg[s] - g) * inv, dk = (f->tk[s] - k) * inv;
    if (dg == 0.0f && dk == 0.0f) return false;
    for (int i = 0; i < n; i++) {
        g += dg;
        k += dk;
        h *= 2.0f - (1.0f + (k + g) * g) * h;
        gl->g[i] = g;
        gl->kg[i] = k + g;
        gl->h[i] = h;
    }
    return true;
}

static IRAM_ATTR void process(vfilter_t *f, float *L, float *R, int n)
{
    const float inv = 1.0f / (float)n;
    const int channels = R ? 2 : 1;
    const int type = f->type;
    const bool two = type == VF_BP || ((type == VF_LP || type == VF_HP) && f->slope24);
    glide_t gl;
    const glide_t *g = stage_glide(f, 0, &gl, n, inv) ? &gl : NULL;
    if (type == VF_LP) {
        for (int c = 0; c < channels; c++) stage_lp(f, 0, c, c ? R : L, n, g);
    } else if (type == VF_HP || type == VF_BP) {        // (Band-pass: into the low-pass, below)
        for (int c = 0; c < channels; c++) stage_hp(f, 0, c, c ? R : L, n, g);
    } else {
        float mix[3][VF_MAX_N];
        if (type != VF_NOTCH)
            for (int j = 0; j < 3; j++) {
                float m = f->mix[j];
                const float dm = (f->tmix[j] - m) * inv;
                for (int i = 0; i < n; i++) mix[j][i] = m += dm;
            }
        for (int c = 0; c < channels; c++) {
            if (!g) {                   // (one loop for all of these, held or not: IRAM)
                for (int i = 0; i < n; i++) {
                    gl.g[i] = f->g[0];
                    gl.kg[i] = f->k[0] + f->g[0];
                    gl.h[i] = f->h[0];
                }
                g = &gl;
            }
            stage_pass(f, 0, c, c ? R : L, n, OUT_MIX, g, type == VF_NOTCH ? NULL : mix);
        }
    }
    if (two) {
        g = stage_glide(f, 1, &gl, n, inv) ? &gl : NULL;
        for (int c = 0; c < channels; c++) {
            float *x = c ? R : L;
            if (type == VF_HP) stage_hp(f, 1, c, x, n, g);
            else stage_lp(f, 1, c, x, n, g);
            if (type == VF_BP) {
                float gain = f->gain;
                const float dgain = (f->tgain - gain) * inv;
                for (int i = 0; i < n; i++) x[i] *= gain += dgain;
            }
        }
    }
}

IRAM_ATTR void vfilter_process(vfilter_t *f, float *L, float *R, int n)
{
    if (n <= 0) return;
    if (n > VF_MAX_N) n = VF_MAX_N;         // (no caller has more)
    process(f, L, R, n);
    memcpy(f->g, f->tg, sizeof(f->g));      // (exactly the targets: no drift from the steps)
    memcpy(f->k, f->tk, sizeof(f->k));
    memcpy(f->h, f->th, sizeof(f->h));
    memcpy(f->mix, f->tmix, sizeof(f->mix));
    f->gain = f->tgain;
    for (int s = 0; s < 2; s++)             // (no denormals left ringing)
        for (int c = 0; c < 2; c++) {
            if (fabsf(f->s1[s][c]) < 1e-20f) f->s1[s][c] = 0.0f;
            if (fabsf(f->s2[s][c]) < 1e-20f) f->s2[s][c] = 0.0f;
        }
}

float vfilter_tan(float hz)
{
    if (hz < VF_HZ_MIN) hz = VF_HZ_MIN;
    if (hz > 19000.0f) hz = 19000.0f;
    return vf_tan(hz * (1.0f / FS));
}

// |H|^2 of one stage at w (the frequency over the stage's own): num over 1 - w^2 + jkw
static inline float stage_mag2(float w, float k, float num_re, float num_im)
{
    const float dr = 1.0f - w * w, di = k * w;
    const float d2 = dr * dr + di * di;
    return (num_re * num_re + num_im * num_im) / (d2 > 1e-12f ? d2 : 1e-12f);
}

void vfilter_response_mag2(const vfilter_params_t *p, const float *t, float *mag2, int n)
{
    const float k = vfilter_damping(p->res);
    float wd = p->width < VF_WIDTH_MIN ? VF_WIDTH_MIN : p->width > VF_WIDTH_MAX ? VF_WIDTH_MAX : p->width;
    const float half = fast_exp2f(0.5f * wd);
    float g0, g1;           // the stages' own tan
    switch (p->type) {
    case VF_BP: g0 = vfilter_tan(p->hz / half); g1 = vfilter_tan(p->hz * half); break;
    default: g0 = g1 = vfilter_tan(p->hz); break;
    }
    const float i0 = 1.0f / g0, i1 = 1.0f / g1;
    const float r = fast_exp2f(wd), kn = (r - 1.0f) / sqrtf(r);
    const float m = p->morph < 0.0f ? 0.0f : p->morph > 1.0f ? 1.0f : p->morph;
    const float ma = m < 0.5f ? 1.0f - 2.0f * m : 0.0f, mb = m < 0.5f ? 2.0f * m : 2.0f - 2.0f * m,
                mc = m < 0.5f ? 0.0f : 2.0f * m - 1.0f;
    const float bp_gain = 1.0f + fast_exp2f(-2.0f * wd);
    for (int j = 0; j < n; j++) {
        const float w = t[j] * i0;
        float h2;
        switch (p->type) {
        case VF_LP:
        case VF_HP: {
            const float nr = p->type == VF_HP ? -w * w : 1.0f;
            h2 = stage_mag2(w, p->slope24 ? k * K_24_A : k, nr, 0.0f);
            if (p->slope24) h2 *= stage_mag2(w, K_24_B, nr, 0.0f);
            break;
        }
        case VF_BP: {
            const float wl = t[j] * i1;
            h2 = stage_mag2(w, k, -w * w, 0.0f) * stage_mag2(wl, k, 1.0f, 0.0f) * bp_gain * bp_gain;
            break;
        }
        case VF_NOTCH: h2 = stage_mag2(w, kn, 1.0f - w * w, 0.0f); break;
        default: h2 = stage_mag2(w, k, ma - mc * w * w, mb * w); break;
        }
        mag2[j] = h2;
    }
}

// |H| of one stage at w (the frequency over the stage's own, prewarped): num over 1 - w^2 + jkw
static float stage_mag(float w, float k, float num_re, float num_im)
{
    const float dr = 1.0f - w * w, di = k * w;
    const float d2 = dr * dr + di * di;
    return sqrtf((num_re * num_re + num_im * num_im) / (d2 > 1e-12f ? d2 : 1e-12f));
}

float vfilter_response_db(const vfilter_params_t *p, float hz)
{
    const float t = vf_tan(hz * (1.0f / FS));
    const float k = vfilter_damping(p->res);
    float mag;
#define W(fc) (t / vf_tan(((fc) < VF_HZ_MIN ? VF_HZ_MIN : (fc) > 19000.0f ? 19000.0f : (fc)) * (1.0f / FS)))
    switch (p->type) {
    case VF_LP:
    case VF_HP: {
        const float w = W(p->hz), hp = p->type == VF_HP;
        const float n_re = hp ? -w * w : 1.0f;
        mag = stage_mag(w, p->slope24 ? k * K_24_A : k, n_re, 0.0f);
        if (p->slope24) mag *= stage_mag(w, K_24_B, n_re, 0.0f);
        break;
    }
    case VF_BP: {
        float wd = p->width < VF_WIDTH_MIN ? VF_WIDTH_MIN : p->width > VF_WIDTH_MAX ? VF_WIDTH_MAX : p->width;
        const float half = exp2f(0.5f * wd);
        const float wh = W(p->hz / half), wl = W(p->hz * half);
        mag = stage_mag(wh, k, -wh * wh, 0.0f) * stage_mag(wl, k, 1.0f, 0.0f) * (1.0f + exp2f(-2.0f * wd));
        break;
    }
    case VF_NOTCH: {
        float wd = p->width < VF_WIDTH_MIN ? VF_WIDTH_MIN : p->width > VF_WIDTH_MAX ? VF_WIDTH_MAX : p->width;
        const float r = exp2f(wd), w = W(p->hz);
        mag = stage_mag(w, (r - 1.0f) / sqrtf(r), 1.0f - w * w, 0.0f);
        break;
    }
    default: {
        const float m = p->morph < 0.0f ? 0.0f : p->morph > 1.0f ? 1.0f : p->morph;
        const float a = m < 0.5f ? 1.0f - 2.0f * m : 0.0f, b = m < 0.5f ? 2.0f * m : 2.0f - 2.0f * m,
                    c = m < 0.5f ? 0.0f : 2.0f * m - 1.0f, w = W(p->hz);
        mag = stage_mag(w, k, a - c * w * w, b * w);
        break;
    }
    }
#undef W
    return 20.0f * log10f(mag > 1e-6f ? mag : 1e-6f);
}
