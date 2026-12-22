// The distortion types. All take the voice's signal (+-1 is full scale) times the drive.
#include <math.h>
#include <stddef.h>
#include <string.h>
#include "esp_attr.h"
#include "distortion.h"

float dist_gain(float step)
{
    if (step <= 0.0f) return 1.0f;
    if (step <= 255.0f) return 1.0f + step * (4.0f / 255.0f);
    if (step <= 330.0f) return 5.0f * powf(4.0f, (step - 255.0f) / 75.0f);
    if (step > DIST_DRIVE_MAX) step = DIST_DRIVE_MAX;
    return 20.0f * powf(5.0f, (step - 330.0f) / (DIST_DRIVE_MAX - 330.0f));
}

// close to tanh; reaches 1 at 3, where it has to stop (the formula goes on rising)
static inline __attribute__((always_inline)) float soft(float x)
{
    if (x >= 3.0f) return 1.0f;
    if (x <= -3.0f) return -1.0f;
    const float x2 = x * x, d = 27.0f + 9.0f * x2;
    // 1 / d (27 to 108) without a division (the ESP32's is a library call): the best straight
    // line, then three Newton steps (22 %, 4.8 %, 0.23 %, 0.0005 %)
    float r = 0.0361336947f - 0.000267656998f * d;
    r *= 2.0f - d * r;
    r *= 2.0f - d * r;
    r *= 2.0f - d * r;
    return x * (27.0f + x2) * r;
}

// Warm: the curve off its centre by WARM_BIAS, and by WARM_FOLLOW of the signal's own (driven)
// peaks, as a tube's bias shifts. A fixed offset would vanish next to a strong drive (Soft
// again), one growing with the drive alone would silence quiet sounds.
#define WARM_BIAS 0.6f
#define WARM_FOLLOW 0.25f
#define WARM_DECAY 0.9997f        // the peaks' fall: 75 ms
// the even part's high-pass: 40 Hz, Butterworth (b2 = b0)
#define WARM_HP_B0 9.9597828302e-01f
#define WARM_HP_B1 -1.9919565660e+00f
#define WARM_HP_A1 -1.9919403918e+00f
#define WARM_HP_A2 9.9197274031e-01f
static inline __attribute__((always_inline)) float warm(float x, float peak)
{
    const float bias = WARM_BIAS + WARM_FOLLOW * peak;
    return soft(x + bias) - soft(bias);             // (silence stays silence)
}

// sin(x * pi / 2) nearly: up to 1 at x = 1, then folded back down, and so on
static inline __attribute__((always_inline)) float fold(float x)
{
    float t = x * 0.25f + 0.25f;
    int k = (int)t;
    if (t < k) k--;
    t = (t - k) * 4.0f;                         // 0..4: up from -1 to 1, down again
    const float p = t < 2.0f ? t - 1.0f : 3.0f - t;
    return p * (1.5f - 0.5f * p * p);
}

// the curve's loudness for a sine at half of full scale, to take it out again
static float level_for(int type, float gain)
{
    static const float quarter[8] = {0.098017f, 0.290285f, 0.471397f, 0.634393f,
                                     0.773010f, 0.881921f, 0.956940f, 0.995185f};
    float sum = 0.0f, sq = 0.0f;
    for (int i = 0; i < 16; i++) {
        const float x = gain * 0.5f * (i < 8 ? quarter[i] : -quarter[i - 8]);
        const float y = type == DIST_FOLD ? fold(x) : type == DIST_WARM ? warm(x, gain * 0.5f) : soft(x);
        sum += y;
        sq += y * y;
    }
    const float rms = sqrtf(sq / 16.0f - sum * sum / 256.0f);
    const float l = 0.35355f / (rms > 0.05f ? rms : 0.05f);
    return l > 2.0f ? 2.0f : l;
}

float dist_crush_rate(float step, bool snap)
{
    const float g = dist_gain(step);
    return snap ? 44100.0f / (int)(g + 0.5f) : 44100.0f / g;
}

IRAM_ATTR void dist_set(dist_t *d, int type, float step, bool keep_level, int bits, bool snap)
{
    if (type == d->type && step == d->step && keep_level == d->keep_level && bits == d->bits && snap == d->snap)
        return;
    if (type != d->type)                        // a clean start: no history of another curve
        memset(&d->env, 0, sizeof(*d) - offsetof(dist_t, env));
    d->type = type;
    d->step = step;
    d->keep_level = keep_level;
    d->bits = bits;
    d->snap = snap;
    d->gain = dist_gain(step);
    d->level = keep_level && type != DIST_CRUSH ? level_for(type, d->gain) : 1.0f;
    if (type == DIST_CRUSH) {                   // no gain: fewer samples (44.1 to 2.2, then 0.44 kHz) and bits
        d->phase_inc = 1.0f / d->gain;
        d->hold_n = (int)(d->gain + 0.5f);
        if (d->count >= d->hold_n) d->count = 0;
        d->steps = bits > 0 ? (float)(1 << (bits - 1))      // Bits: 2^(bits-1) steps from 0 to 1
                            : powf(2.0f, 11.0f - 9.0f * (step < 330.0f ? step / 330.0f : 1.0f));
        d->step_size = 1.0f / d->steps;
    }
}

// A new note (a restart after the fade): no history of the last one. The 2x filters hold the
// last 9 samples before the fade (the fade comes after the distortion), at full level: they
// came out first, a pop on every retrigger.
IRAM_ATTR void dist_reset(dist_t *d)
{
    memset(d->env, 0, sizeof(d->env));
    memset(d->hp1, 0, sizeof(d->hp1));
    memset(d->hp2, 0, sizeof(d->hp2));
    memset(d->xh, 0, sizeof(d->xh));
    memset(d->eh, 0, sizeof(d->eh));
    memset(d->held, 0, sizeof(d->held));
    memset(d->xp, 0, sizeof(d->xp));
    memset(d->next, 0, sizeof(d->next));
    d->phase = 0.0f;                            // (Crush's settings kept: phase_inc, steps, hold_n)
    d->count = 0;
}

// the halfband filter's taps on one side (the other side the same, the centre 0.5); a sixth,
// 1.7e-6, left out
static const float hb[DIST_HB_TAPS] = {2.944855513e-04f, -3.392053693e-03f, 1.832393499e-02f,
                                       -6.881646113e-02f, 3.035918407e-01f};

#define DIST_CHUNK 32               // samples per pass (a voice's block)

// One channel at twice the rate, n samples in place (n <= DIST_CHUNK). The doubled stream's
// even samples are the halfband of the input (curve stored in e), the odd ones the input itself
// DIST_HB_TAPS - 1 back; down again, the even ones through the halfband and the odd one at 0.5.
// SHAPE(v, m) is the curve of v at sample m.
#define OVERSAMPLED(SHAPE)                                                                     \
    do {                                                                                       \
        float xb[DIST_HIST + DIST_CHUNK], eb[DIST_HIST + DIST_CHUNK];                          \
        memcpy(xb, d->xh[ch], sizeof(d->xh[ch]));                                              \
        memcpy(xb + DIST_HIST, x, n * sizeof(float));                                          \
        memcpy(eb, d->eh[ch], sizeof(d->eh[ch]));                                              \
        for (int m = 0; m < n; m++) {                                                          \
            const float *p = xb + DIST_HIST + m;                                               \
            float up = 0.0f;                                                                   \
            for (int j = 0; j < DIST_HB_TAPS; j++) up += hb[j] * (p[-j] + p[j - DIST_HIST]);   \
            eb[DIST_HIST + m] = SHAPE(2.0f * up, m);                                           \
        }                                                                                      \
        for (int m = 0; m < n; m++) {                                                          \
            const float *e = eb + DIST_HIST + m;                                               \
            float y = 0.5f * SHAPE(xb[m], m);                                                  \
            for (int j = 0; j < DIST_HB_TAPS; j++) y += hb[j] * (e[-j] + e[j - DIST_HIST]);    \
            x[m] = y;                                                                          \
        }                                                                                      \
        memcpy(d->xh[ch], xb + n, sizeof(d->xh[ch]));                                          \
        memcpy(d->eh[ch], eb + n, sizeof(d->eh[ch]));                                          \
    } while (0)

static inline __attribute__((always_inline)) void oversampled(dist_t *d, int ch, float *x, int n)
{
    const float g = d->gain, level = d->level;
    switch (d->type) {
    case DIST_SOFT:
#define SOFT_SHAPE(v, m) soft(g * (v))
        OVERSAMPLED(SOFT_SHAPE);
        break;
    case DIST_FOLD:
#define FOLD_SHAPE(v, m) fold(g * (v))
        OVERSAMPLED(FOLD_SHAPE);
        break;
    default: {                      // Warm: its offset follows the signal's peaks, sample by sample
        float bias[DIST_CHUNK], base[DIST_CHUNK];
        float env = d->env[ch];
        for (int m = 0; m < n; m++) {
            const float a = fabsf(x[m]), fall = env * WARM_DECAY;
            env = a > fall ? a : fall < 1e-6f ? 0.0f : fall;
            bias[m] = WARM_BIAS + WARM_FOLLOW * g * env;
            base[m] = soft(bias[m]);
        }
        d->env[ch] = env;
        // The curve's even part, (f(v) + f(-v)) / 2, carries its even harmonics and an offset
        // that follows the loudness: a note's end was a step through a 10 Hz DC blocker, a thump
        // (a retrigger's 12 ms fade at Drive 100: 14 % of the note). Now only the even part's
        // lows (its part under 40 Hz: e - HP(e), 2nd order) come out; the odd part, the
        // fundamental, is kept whole: 4 %. Taken at the base rate from the input the
        // oversampled path shapes (9 samples late, xh), so they line up.
        float low[DIST_CHUNK];
        {
            float z1 = d->hp1[ch], z2 = d->hp2[ch];
            for (int m = 0; m < n; m++) {
                const float v = g * (m < DIST_HIST ? d->xh[ch][m] : x[m - DIST_HIST]);
                const float e = 0.5f * (soft(v + bias[m]) + soft(bias[m] - v)) - base[m];
                const float h = WARM_HP_B0 * e + z1;                       // HP, transposed form
                z1 = WARM_HP_B1 * e - WARM_HP_A1 * h + z2;
                z2 = WARM_HP_B0 * e - WARM_HP_A2 * h;
                low[m] = e - h;
            }
            d->hp1[ch] = fabsf(z1) < 1e-15f ? 0.0f : z1;
            d->hp2[ch] = fabsf(z2) < 1e-15f ? 0.0f : z2;
        }
#define WARM_SHAPE(v, m) (soft(g * (v) + bias[m]) - base[m])
        OVERSAMPLED(WARM_SHAPE);
        for (int m = 0; m < n; m++) x[m] -= low[m];
        break;
    }
    }
    if (level != 1.0f)
        for (int m = 0; m < n; m++) x[m] *= level;
}

static inline __attribute__((always_inline)) float crushed(const dist_t *d, float x)
{
    const float v = x * d->steps;
    return (float)(int)(v < 0.0f ? v - 0.5f : v + 0.5f) * d->step_size;
}

// the clock for this sample: -1 no new value, else how long ago it fell due (0 to 1 sample)
static inline __attribute__((always_inline)) float crush_tick(dist_t *d)
{
    if (d->snap) {
        if (++d->count < d->hold_n) return -1.0f;
        d->count = 0;
        return 0.0f;
    }
    d->phase += d->phase_inc;
    if (d->phase < 1.0f) return -1.0f;
    d->phase -= 1.0f;
    return d->phase * d->gain;              // (phase_inc is 1 / gain)
}

static inline __attribute__((always_inline)) float crush(dist_t *d, int ch, float x, float t)
{
    float out = d->next[ch], cur = d->held[ch];
    if (t >= 0.0f) {
        if (d->snap) {
            cur = d->held[ch] = crushed(d, x);
        } else {
            const float v = crushed(d, x + (d->xp[ch] - x) * t);       // the input at the crossing
            const float jump = v - d->held[ch];
            d->held[ch] = v;
            out += jump * (t * t * 0.5f);                               // the sample before leans in
            cur = v - jump * ((1.0f - t) * (1.0f - t) * 0.5f);
        }
    }
    d->xp[ch] = x;
    d->next[ch] = cur;
    return out;
}

void IRAM_ATTR dist_block(dist_t *d, float *l, float *r, int n)
{
    if (d->type == DIST_CRUSH) {
        for (int i = 0; i < n; i++) {
            const float t = crush_tick(d);
            l[i] = crush(d, 0, l[i], t);
            r[i] = crush(d, 1, r[i], t);
        }
        return;
    }
    for (int k = 0; k < n; k += DIST_CHUNK) {
        const int c = n - k < DIST_CHUNK ? n - k : DIST_CHUNK;
        { const int ch = 0; float *x = l + k; oversampled(d, ch, x, c); }
        { const int ch = 1; float *x = r + k; oversampled(d, ch, x, c); }
    }
}

void IRAM_ATTR dist_block_mono(dist_t *d, float *x, int n)
{
    if (d->type == DIST_CRUSH) {
        for (int i = 0; i < n; i++) x[i] = crush(d, 0, x[i], crush_tick(d));
        return;
    }
    for (int k = 0; k < n; k += DIST_CHUNK)
        oversampled(d, 0, x + k, n - k < DIST_CHUNK ? n - k : DIST_CHUNK);
}

float dist_run_mono(dist_t *d, float x)
{
    dist_block_mono(d, &x, 1);
    return x;
}
