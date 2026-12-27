// The distortion types. All take the voice's signal (+-1 is full scale) times the drive.
#include "sdkconfig.h"
#include <math.h>
#include <stddef.h>
#include <string.h>
#include "esp_attr.h"
#include "distortion.h"
#include "fast_math.h"
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR        // (the simulator and the tools)
#endif
#if defined(__XTENSA__)
#include "xtensa/config/core-isa.h"
#endif

// in IRAM, and no powf (from flash): a CV on the Drive calls it from dist_set each block
IRAM_ATTR float dist_gain(float step)
{
    if (step <= 0.0f) return 1.0f;
    if (step <= 255.0f) return 1.0f + step * (4.0f / 255.0f);
    float base, e;                              // (one copy of fast_exp2f: IRAM is short)
    if (step <= 330.0f) {
        base = 5.0f;
        e = (step - 255.0f) * (2.0f / 75.0f);                                   // 4^t
    } else {
        base = 20.0f;
        e = ((step < DIST_DRIVE_MAX ? step : DIST_DRIVE_MAX) - 330.0f)
            * (2.3219280949f / (DIST_DRIVE_MAX - 330.0f));                      // 5^t
    }
    return base * fast_exp2f(e);
}

// 1 / d for d from 27 to 108, without a division (the ESP32's is a library call). On the
// module: the FPU's own first guess (RECIP0.S, 7.6e-3 measured), then one third-order step,
// r (1 + e + e^2) with e = 1 - d r (4.4e-7): one instruction fewer than two Newton steps, and
// every float instruction counts here (about 3 cycles each, however they are arranged).
// Elsewhere (the simulator) the division.
static inline __attribute__((always_inline)) float recip(float d)
{
#if defined(__XTENSA__) && XCHAL_HAVE_FP_RECIP && !CONFIG_STRAEMPLER_QEMU    // (QEMU does not know it)
    float r;
    __asm__("recip0.s %0, %1" : "=f"(r) : "f"(d));
    const float e = 1.0f - d * r;
    return r + r * (e + e * e);
#else
    return 1.0f / d;
#endif
}

// close to tanh; reaches 1 at 3, where it has to stop (the formula goes on rising)
static inline __attribute__((always_inline)) float soft(float x)
{
    if (x >= 3.0f) return 1.0f;
    if (x <= -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) * recip(27.0f + 9.0f * x2);
}

// the same for 0 <= x < 3, and its slope there: 9 (9 - x^2)^2 / (27 + 9 x^2)^2
static inline __attribute__((always_inline)) float soft_slope(float x, float *slope)
{
    const float x2 = x * x, r = recip(27.0f + 9.0f * x2), q = (9.0f - x2) * r;
    *slope = 9.0f * q * q;
    return x * (27.0f + x2) * r;
}

// soft() of n values in place. A pass of its own: its constants stay in the registers. Amid other work the compiler loaded all
// six again for each value (the same sum, to the bit)
static IRAM_ATTR __attribute__((noinline)) void soft_all(float *x, int n)
{
    for (int m = 0; m < n; m++) x[m] = soft(x[m]);
}

// Warm: the curve off its centre by WARM_BIAS, and by WARM_FOLLOW of the signal's own (driven)
// peaks, as a tube's bias shifts. A fixed offset would vanish next to a strong drive (Soft
// again), one growing with the drive alone would silence quiet sounds.
#define WARM_BIAS 0.6f
#define WARM_FOLLOW 0.25f
#define WARM_DECAY 0.9997f        // the peaks' fall: 75 ms
// soft(bias), taken off so that silence stays silence, is worked out again when the bias has
// moved this far, and followed along its slope in between: off by 0.385 x 0.004^2 = 6e-6 at
// the most (0.385: soft's largest curvature), and the even part's high-pass below takes its
// slow part out again. From 3 on it is 1 (strong drives), at no cost.
#define WARM_BASE_STEP 0.004f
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
static __attribute__((noinline)) float level_for(int type, float gain)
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

// level_for at every Drive step, worked out once (dist_init): a CV on the Drive needs another
// one each block, 10 us each to work out. The menu's whole steps are exact, a CV's go
// between. In PSRAM: one or two reads a block at the most.
#define LEVEL_TYPES (DIST_FOLD - DIST_SOFT + 1)     // (Soft, Warm, Fold; Crush has no level)
EXT_RAM_BSS_ATTR static float level_tab[LEVEL_TYPES][DIST_DRIVE_MAX + 1];
static bool level_tab_ok;

void dist_init(void)
{
    for (int t = 0; t < LEVEL_TYPES; t++)
        for (int i = 0; i <= DIST_DRIVE_MAX; i++) level_tab[t][i] = level_for(DIST_SOFT + t, dist_gain(i));
    level_tab_ok = true;
}

static inline __attribute__((always_inline)) float level_at(int type, float step, float gain)
{
    if (type < DIST_SOFT || type > DIST_FOLD) return 1.0f;
    if (!level_tab_ok) return level_for(type, gain);
    const float *t = level_tab[type - DIST_SOFT];
    if (step <= 0.0f) return t[0];
    if (step >= DIST_DRIVE_MAX) return t[DIST_DRIVE_MAX];
    const int i = (int)step;
    return t[i] + (step - i) * (t[i + 1] - t[i]);
}

float dist_crush_rate(float step, bool snap)
{
    const float g = dist_gain(step);
    return snap ? 44100.0f / (int)(g + 0.5f) : 44100.0f / g;
}

// (for size: IRAM is nearly full)
__attribute__((optimize("Os"))) IRAM_ATTR void dist_set(dist_t *d, int type, float step, bool keep_level, int bits, bool snap)
{
    if (type == d->type && step == d->step && keep_level == d->keep_level && bits == d->bits && snap == d->snap)
        return;
    if (type != d->type) {                      // a clean start: no history of another curve
        memset(&d->env, 0, sizeof(*d) - offsetof(dist_t, env));
        d->dry = d->dry_to;
    }
    d->type = type;
    d->step = step;
    d->keep_level = keep_level;
    d->bits = bits;
    d->snap = snap;
    d->gain = dist_gain(step);
    d->level = keep_level ? level_at(type, step, d->gain) : 1.0f;
    if (type == DIST_CRUSH) {                   // no gain: fewer samples (44.1 to 2.2, then 0.44 kHz) and bits
        d->phase_inc = 1.0f / d->gain;
        d->hold_n = (int)(d->gain + 0.5f);
        if (d->count >= d->hold_n) d->count = 0;
        d->steps = bits > 0 ? (float)(1 << (bits - 1))      // Bits: 2^(bits-1) steps from 0 to 1
                            : fast_exp2f(11.0f - 9.0f * (step < 330.0f ? step / 330.0f : 1.0f));
        d->step_size = 1.0f / d->steps;
    }
}

// A new note (a restart after the fade): no history of the last one. The 2x filters hold the
// last 9 samples before the fade (the fade comes after the distortion), at full level: they
// came out first, a pop on every retrigger.
IRAM_ATTR void dist_reset(dist_t *d)
{
    memset(d->env, 0, sizeof(d->env));
    memset(d->wb0, 0, sizeof(d->wb0));          // (0: below any bias, worked out on the first)
    memset(d->wbase0, 0, sizeof(d->wbase0));
    memset(d->wslope0, 0, sizeof(d->wslope0));
    memset(d->hp1, 0, sizeof(d->hp1));
    memset(d->hp2, 0, sizeof(d->hp2));
    memset(d->xh, 0, sizeof(d->xh));
    memset(d->eh, 0, sizeof(d->eh));
    memset(d->held, 0, sizeof(d->held));
    memset(d->xp, 0, sizeof(d->xp));
    memset(d->next, 0, sizeof(d->next));
    d->dry = d->dry_to;
    d->phase = 0.0f;                            // (Crush's settings kept: phase_inc, steps, hold_n)
    d->count = 0;
}

// the halfband filter's taps on one side (the other side the same, the centre 0.5); a sixth,
// 1.7e-6, left out
#define HB0 2.944855513e-04f
#define HB1 -3.392053693e-03f
#define HB2 1.832393499e-02f
#define HB3 -6.881646113e-02f
#define HB4 3.035918407e-01f
_Static_assert(DIST_HB_TAPS == 5 && DIST_HIST == 9, "hb_side: written out for 5 taps");

// the halfband's side taps at p (the newest) back to p[-9], written out: the coefficients as
// constants and two sums side by side (a loop reloaded them and waited on one sum, tap by tap)
static inline __attribute__((always_inline)) float hb_side(const float *p)
{
    const float a = HB0 * (p[0] + p[-9]) + HB2 * (p[-2] + p[-7]) + HB4 * (p[-4] + p[-5]);
    const float b = HB1 * (p[-1] + p[-8]) + HB3 * (p[-3] + p[-6]);
    return a + b;
}

#define DIST_CHUNK 32               // samples per pass (a voice's block)

// One channel at twice the rate, n samples in place (n <= DIST_CHUNK). The doubled stream's
// even samples are the halfband of the input (curve stored in e), the odd ones the input itself
// DIST_HB_TAPS - 1 back; down again, the even ones through the halfband and the odd one at 0.5.
// SHAPE(v, m) is the curve of v at sample m, THEN the rest of it, for all samples at once.
#define OVERSAMPLED(SHAPE, THEN)                                                               \
    do {                                                                                       \
        float xb[DIST_HIST + DIST_CHUNK], eb[DIST_HIST + DIST_CHUNK];                          \
        memcpy(xb, d->xh[ch], sizeof(d->xh[ch]));                                              \
        memcpy(xb + DIST_HIST, x, n * sizeof(float));                                          \
        memcpy(eb, d->eh[ch], sizeof(d->eh[ch]));                                              \
        for (int m = 0; m < n; m++) eb[DIST_HIST + m] = 2.0f * hb_side(xb + DIST_HIST + m);    \
        for (int m = 0; m < n; m++) {                                                          \
            eb[DIST_HIST + m] = SHAPE(eb[DIST_HIST + m], m);                                   \
            x[m] = SHAPE(xb[m], m);                                                            \
        }                                                                                      \
        THEN;                                                                                  \
        for (int m = 0; m < n; m++) x[m] = 0.5f * x[m] + hb_side(eb + DIST_HIST + m);          \
        memcpy(d->xh[ch], xb + n, sizeof(d->xh[ch]));                                          \
        memcpy(d->eh[ch], eb + n, sizeof(d->eh[ch]));                                          \
    } while (0)

// Warm in silence (Link's source stopped, a voice held on after its sound): nothing goes in, nothing is left to come out. What the
// high-pass still holds is under 2e-5, less than a step of 16 bits. (In flash: only with the peaks at 0, a second after the last sound)
static __attribute__((noinline)) bool warm_rests(dist_t *d, int ch, const float *x, int n)
{
    for (int m = 0; m < n; m++)
        if (x[m] != 0.0f) return false;
    for (int m = 0; m < DIST_HIST; m++)
        if (d->xh[ch][m] != 0.0f) return false;
    if (fabsf(d->hp1[ch]) > 2e-5f || fabsf(d->hp2[ch]) > 2e-5f) return false;
    d->hp1[ch] = d->hp2[ch] = 0.0f;
    memset(d->eh[ch], 0, sizeof(d->eh[ch]));
    return true;
}

// one copy, called by dist_block and dist_block_mono (inlined into both it took 7.5 KB of IRAM,
// which the audio task needed); a call per 32 samples costs nothing measurable
// (Warm: a stereo block took 73 us when loud, 99 when quiet: soft() is done at once from 3 on; silent, next to nothing: warm_rests)
static IRAM_ATTR __attribute__((noinline)) void oversampled(dist_t *d, int ch, float *x, int n)
{
    const float g = d->gain, level = d->level;
    switch (d->type) {
    case DIST_SOFT:
#define SOFT_GAIN(v, m) (g * (v))
#define SOFT_CURVE() (soft_all(eb + DIST_HIST, n), soft_all(x, n))
        OVERSAMPLED(SOFT_GAIN, SOFT_CURVE());
        break;
    case DIST_FOLD:
#define FOLD_SHAPE(v, m) fold(g * (v))
        OVERSAMPLED(FOLD_SHAPE, (void)0);
        break;
    default: {                      // Warm: its offset follows the signal's peaks, sample by sample
        if (d->env[ch] == 0.0f && warm_rests(d, ch, x, n)) return;
        float bias[DIST_CHUNK], base[DIST_CHUNK];
        float env = d->env[ch];
        const float follow = WARM_FOLLOW * g;
        float b0 = d->wb0[ch], base0 = d->wbase0[ch], slope0 = d->wslope0[ch];
        for (int m = 0; m < n; m++) {
            const float a = fabsf(x[m]), fall = env * WARM_DECAY;
            env = a > fall ? a : fall < 1e-6f ? 0.0f : fall;
            const float b = WARM_BIAS + follow * env;
            bias[m] = b;
            if (b >= 3.0f) {
                base[m] = 1.0f;
                continue;
            }
            if (fabsf(b - b0) > WARM_BASE_STEP) {
                b0 = b;
                base0 = soft_slope(b, &slope0);
            }
            base[m] = base0 + slope0 * (b - b0);
        }
        d->env[ch] = env;
        d->wb0[ch] = b0;
        d->wbase0[ch] = base0;
        d->wslope0[ch] = slope0;
        // as OVERSAMPLED, but the odd samples' curve, f(v) at the base rate, is shared with the
        // even part, (f(v) + f(-v)) / 2: it carries the even harmonics and an offset that
        // follows the loudness. A note's end was a step through a 10 Hz DC blocker, a thump
        // (a retrigger's 12 ms fade at Drive 100: 14 % of the note). Now only the even part's
        // lows (its part under 40 Hz: e - HP(e), 2nd order) come out; the odd part, the
        // fundamental, is kept whole: 4 %. Taken from the input the oversampled path shapes
        // (9 samples late, xb), so they line up.
        float xb[DIST_HIST + DIST_CHUNK], eb[DIST_HIST + DIST_CHUNK];
        memcpy(xb, d->xh[ch], sizeof(d->xh[ch]));
        memcpy(xb + DIST_HIST, x, n * sizeof(float));
        memcpy(eb, d->eh[ch], sizeof(d->eh[ch]));
        // in short passes: the ESP32 has 16 float registers, one pass with the filters, the curve
        // and the high-pass spilled and reloaded its constants on every sample
        const float g2 = 2.0f * g;
        for (int m = 0; m < n; m++) eb[DIST_HIST + m] = g2 * hb_side(xb + DIST_HIST + m) + bias[m];
        float up[DIST_CHUNK], even[DIST_CHUNK];     // the curve of v and of -v
        for (int m = 0; m < n; m++) {
            const float v = g * xb[m], b = bias[m];
            up[m] = b + v;
            even[m] = b - v;
        }
        soft_all(eb + DIST_HIST, n);
        soft_all(up, n);
        soft_all(even, n);
        for (int m = 0; m < n; m++) {
            const float bs = base[m], sp = up[m];
            eb[DIST_HIST + m] -= bs;
            even[m] = 0.5f * (sp + even[m]) - bs;
            x[m] = 0.5f * (sp - bs);
        }
        float z1 = d->hp1[ch], z2 = d->hp2[ch];
        for (int m = 0; m < n; m++) {                           // the even part's lows out
            const float e = even[m];
            const float h = WARM_HP_B0 * e + z1;                // HP, transposed form
            z1 = WARM_HP_B1 * e - WARM_HP_A1 * h + z2;
            z2 = WARM_HP_B0 * e - WARM_HP_A2 * h;
            x[m] -= e - h;
        }
        d->hp1[ch] = fabsf(z1) < 1e-15f ? 0.0f : z1;
        d->hp2[ch] = fabsf(z2) < 1e-15f ? 0.0f : z2;
        for (int m = 0; m < n; m++) x[m] = (x[m] + hb_side(eb + DIST_HIST + m)) * level;
        memcpy(d->xh[ch], xb + n, sizeof(d->xh[ch]));
        memcpy(d->eh[ch], eb + n, sizeof(d->eh[ch]));
        return;
    }
    }
    if (level != 1.0f)
        for (int m = 0; m < n; m++) x[m] *= level;
}

// Mix: the clean signal beside the distorted one, as late as that is (DIST_HIST samples; Crush: one), or the two would
// comb. Its share glides, all of it in 12 ms. The step of each of the next n samples; d->dry is then where they end
#define MIX_GLIDE (1.0f / 512.0f)
static inline __attribute__((always_inline)) float dry_step(dist_t *d, int n)
{
    const float to = d->dry_to - d->dry;
    if (to == 0.0f) return 0.0f;
    const float most = n * MIX_GLIDE;
    if (to > most) { d->dry += most; return MIX_GLIDE; }
    if (to < -most) { d->dry -= most; return -MIX_GLIDE; }
    d->dry = d->dry_to;
    return to / n;
}

static IRAM_ATTR __attribute__((noinline)) void oversampled_mix(dist_t *d, int ch, float *x, int n, float dry, float step)
{
    float late[DIST_HIST + DIST_CHUNK];
    memcpy(late, d->xh[ch], sizeof(d->xh[ch]));
    memcpy(late + DIST_HIST, x, n * sizeof(float));
    oversampled(d, ch, x, n);
    for (int m = 0; m < n; m++) {
        dry += step;
        x[m] += dry * (late[m] - x[m]);
    }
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
    float dry = d->dry;
    if (d->type == DIST_CRUSH) {
        const float step = dry_step(d, n);
        for (int i = 0; i < n; i++) {
            const float t = crush_tick(d), pl = d->xp[0], pr = d->xp[1];
            dry += step;
            l[i] = crush(d, 0, l[i], t);
            r[i] = crush(d, 1, r[i], t);
            l[i] += dry * (pl - l[i]);
            r[i] += dry * (pr - r[i]);
        }
        return;
    }
    for (int k = 0; k < n; k += DIST_CHUNK) {
        const int c = n - k < DIST_CHUNK ? n - k : DIST_CHUNK;
        dry = d->dry;
        const float step = dry_step(d, c);
        if (dry == 0.0f && step == 0.0f) {          // all distorted
            oversampled(d, 0, l + k, c);
            oversampled(d, 1, r + k, c);
        } else {
            oversampled_mix(d, 0, l + k, c, dry, step);
            oversampled_mix(d, 1, r + k, c, dry, step);
        }
    }
}

void IRAM_ATTR dist_block_mono(dist_t *d, float *x, int n)
{
    float dry = d->dry;
    if (d->type == DIST_CRUSH) {
        const float step = dry_step(d, n);
        for (int i = 0; i < n; i++) {
            const float p = d->xp[0];
            dry += step;
            x[i] = crush(d, 0, x[i], crush_tick(d));
            x[i] += dry * (p - x[i]);
        }
        return;
    }
    for (int k = 0; k < n; k += DIST_CHUNK) {
        const int c = n - k < DIST_CHUNK ? n - k : DIST_CHUNK;
        dry = d->dry;
        const float step = dry_step(d, c);
        if (dry == 0.0f && step == 0.0f) oversampled(d, 0, x + k, c);
        else oversampled_mix(d, 0, x + k, c, dry, step);
    }
}

float dist_run_mono(dist_t *d, float x)
{
    dist_block_mono(d, &x, 1);
    return x;
}
