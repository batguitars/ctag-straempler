// The distortion types. All take the voice's signal (+-1 is full scale) times the drive.
#include <math.h>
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
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// Warm: the curve off its centre by WARM_BIAS, and by WARM_FOLLOW of the signal's own (driven)
// peaks, as a tube's bias shifts. A fixed offset would vanish next to a strong drive (Soft
// again), one growing with the drive alone would silence quiet sounds.
#define WARM_BIAS 0.6f
#define WARM_FOLLOW 0.25f
#define WARM_DECAY 0.9997f        // the peaks' fall: 75 ms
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

void dist_set(dist_t *d, int type, float step, bool keep_level)
{
    if (type == d->type && step == d->step && keep_level == d->keep_level) return;
    if (type != d->type) {
        d->dc_in[0] = d->dc_in[1] = d->dc_out[0] = d->dc_out[1] = 0.0f;
        d->held[0] = d->held[1] = 0.0f;
        d->env[0] = d->env[1] = 0.0f;
        d->phase = 0.0f;
    }
    d->type = type;
    d->step = step;
    d->keep_level = keep_level;
    d->gain = dist_gain(step);
    d->level = keep_level && type != DIST_CRUSH ? level_for(type, d->gain) : 1.0f;
    if (type == DIST_CRUSH) {                   // no gain: fewer bits (12 to 3 at 20) and samples (44.1 to 2.2, then 0.44 kHz)
        d->phase_inc = 1.0f / d->gain;
        d->steps = powf(2.0f, 11.0f - 9.0f * (step < 330.0f ? step / 330.0f : 1.0f));
        d->step_size = 1.0f / d->steps;
    }
}

static inline __attribute__((always_inline)) float curve(dist_t *d, int ch, float x)
{
    switch (d->type) {
    case DIST_SOFT:
        return d->level * soft(d->gain * x);
    case DIST_WARM: {
        const float a = fabsf(x), fall = d->env[ch] * WARM_DECAY;
        d->env[ch] = a > fall ? a : fall < 1e-6f ? 0.0f : fall;
        const float y = warm(d->gain * x, d->gain * d->env[ch]);
        const float out = y - d->dc_in[ch] + 0.9985f * d->dc_out[ch];      // 10 Hz
        d->dc_in[ch] = y;
        d->dc_out[ch] = fabsf(out) < 1e-12f ? 0.0f : out;
        return d->level * out;
    }
    case DIST_FOLD:
        return d->level * fold(d->gain * x);
    default:
        return x;
    }
}

static inline __attribute__((always_inline)) float crushed(const dist_t *d, float x)
{
    const float v = x * d->steps;
    return (float)(int)(v < 0.0f ? v - 0.5f : v + 0.5f) * d->step_size;
}

void IRAM_ATTR dist_run(dist_t *d, float *l, float *r)
{
    if (d->type == DIST_CRUSH) {
        d->phase += d->phase_inc;
        if (d->phase >= 1.0f) {
            d->phase -= 1.0f;
            d->held[0] = crushed(d, *l);
            d->held[1] = crushed(d, *r);
        }
        *l = d->held[0];
        *r = d->held[1];
        return;
    }
    *l = curve(d, 0, *l);
    *r = curve(d, 1, *r);
}

float IRAM_ATTR dist_run_mono(dist_t *d, float x)
{
    if (d->type == DIST_CRUSH) {
        d->phase += d->phase_inc;
        if (d->phase >= 1.0f) {
            d->phase -= 1.0f;
            d->held[0] = crushed(d, x);
        }
        return d->held[0];
    }
    return curve(d, 0, x);
}
