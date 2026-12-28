#include <stdbool.h>
#include <stdint.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include "delay.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_attr.h"


// The delay line: one buffer of L/R frames (PSRAM), 16 bits a side. It is read `at` frames behind where it is written.
//
// Another time (by hand, a CV, the tempo) is gone to as a tape would: the reading moves there, faster than the sound (its
// pitch up by an octave at the most) or slower (down by an octave), and rests on whole frames once it is there: then
// the echoes are what they were, to the bit. (Until 2026-12-28 the reading jumped: by hand at once, else in steps a block.)

// A small float: sign, 4 bits of exponent, 11 of mantissa: 2^-13 (0.00012, about the noise threshold;
// what is less is 0) to 8. Its error follows the sound's level, 75 dB or so below it, where 16 bit
// integers would grow coarse in an echo's quiet tail. Rounded: at 100 % feedback nothing changes.
#define PACK_BASE ((127u - 13) << 23)

static inline uint32_t pack(float f)
{
    union { float f; uint32_t u; } v = {f};
    uint32_t a = v.u & 0x7fffffff;
    if (a < PACK_BASE + 0x800) return 0;
    a = (a - PACK_BASE + 0x800) >> 12;
    if (a > 0x7fff) a = 0x7fff;
    return a | (v.u >> 16 & 0x8000);
}

static inline float unpack(uint32_t c)
{
    if ((c & 0x7fff) == 0) return 0.0f;
    const union { uint32_t u; float f; } v = {(((c & 0x7fff) << 12) + PACK_BASE) | (c & 0x8000) << 16};
    return v.f;
}

#define RUN 32          // frames: a block
#define ONE (1u << 15)  // a frame, in `at` and `target`
#define EDGE 8          // frames the line has more than the longest time: for reading between frames
#define LEAST 40        // frames: nothing is read that the same run writes
#define NEAR 0.01f      // of the way that is left, a run: 72 ms
#define UP -1.0f        // frames a frame: the time grows shorter, the pitch up to an octave higher
#define DOWN 0.5f       // and longer, up to an octave lower

static inline float toward(float is, float to)
{
    const float d = to - is;
    return fabsf(d) < 0.0005f ? to : is + 0.2f * d;
}

IRAM_ATTR void delay_set(delay_t *delay, const delay_cfg_t *cfg)
{
    float f = delay->sampleRate * 0.001f * cfg->msLength + 0.5f;
    const float most = delay->bufLen - EDGE;
    if (!(f > LEAST)) f = LEAST;
    if (f > most) f = most;
    delay->target = (uint32_t)f * ONE;
    delay->cfg = *cfg;
}

// there at once: nothing is sounding
IRAM_ATTR static void delay_jump(delay_t *delay)
{
    delay->at = delay->target;
    delay->step = 0.0f;
    delay->feedback = delay->cfg.feedback;
    delay->pan = delay->cfg.pan;
    delay->volume = delay->cfg.volume;
}

void delay_create(delay_t *delay, float sampleRate, float msMaxLength, delay_cfg_t cfg){
    delay->sampleRate = sampleRate;
    delay->pos = 0;
    delay->filled = delay->empty = 0;
    delay->bufLen = ceilf(sampleRate * msMaxLength / 1000.0f) + EDGE;
    delay_set(delay, &cfg);
    delay_jump(delay);
    delay->buf = heap_caps_calloc(delay->bufLen, sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    if(delay->buf == NULL){
        ESP_LOGE("DELAY", "Could not allocate memory --> delay buffer!");
    }
}

void delay_free(delay_t *delay){
    free(delay->buf);
    delay->buf = NULL;
}

// The line empty again, for the delay switched on: what is in it counts as old. Clearing its
// 265 KB takes far longer than a block has, so delay_process takes what is older than that for silence.
void delay_restart(delay_t *delay){
    delay->filled = delay->empty = 0;
}

// n frames read at p, p + by, ... in raw: a cubic through the middle two of four frames (Hermite)
IRAM_ATTR static __attribute__((noinline)) void between(uint32_t *to, const uint32_t *raw, uint32_t n, uint32_t p, uint32_t by)
{
    float l0 = 0, l1 = 0, l2 = 0, l3 = 0, r0 = 0, r1 = 0, r2 = 0, r3 = 0;       // the four, each unpacked once
    const uint32_t *next = raw + p / ONE - 1;
    for (; n > 0; n--, p += by) {
        for (const uint32_t *const end = raw + p / ONE + 3; next < end; next++) {
            l0 = l1, l1 = l2, l2 = l3, l3 = unpack(*next & 0xffff);
            r0 = r1, r1 = r2, r2 = r3, r3 = unpack(*next >> 16);
        }
        const float t = (p % ONE) * (1.0f / ONE);
        const float c0 = t * (-0.5f + t * (1.0f - 0.5f * t)), c2 = t * (0.5f + t * (2.0f - 1.5f * t));
        const float c3 = t * t * (0.5f * t - 0.5f), c1 = 1.0f - c0 - c2 - c3;
        *to++ = pack(c0 * l0 + c1 * l1 + c2 * l2 + c3 * l3) | pack(c0 * r0 + c1 * r1 + c2 * r2 + c3 * r3) << 16;
    }
}

typedef uint32_t __attribute__((may_alias)) bits_t;

IRAM_ATTR void delay_process(delay_t *delay, const float* bufIn, float* bufOut, uint32_t bufLen){
    uint32_t *const buf = delay->buf;
    if (buf == NULL) return;
    const uint32_t len = delay->bufLen;
    if (delay->filled == 0) delay_jump(delay);
    if (delay->empty >= len) {                  // nothing in the whole line: it rests until something comes
        uint32_t any = 0;
        const bits_t *const in = (const bits_t *)bufIn;
        delay_jump(delay);
        for (uint32_t i = 0; i < bufLen; i++) any |= in[i] << 1;     // (-0 is nothing, too)
        if (any == 0) return;
        delay->empty = 0;
    }
    const bool pingpong = delay->cfg.mode == DELAY_PINGPONG;
    uint32_t wr = delay->pos, any = 0;
    // in runs: read, reckoned, written (sample by sample the cache went to and fro between two places in PSRAM)
    for (uint32_t left = bufLen / 2; left > 0;) {
        uint32_t n = left < RUN ? left : RUN;
        if (n > len - wr) n = len - wr;
        const float fb = delay->feedback = toward(delay->feedback, delay->cfg.feedback);
        const float vol = delay->volume = toward(delay->volume, delay->cfg.volume);
        delay->pan = toward(delay->pan, delay->cfg.pan);
        const float pan = 2.0f * delay->pan, negPan = 2.0f * (1.0f - delay->pan);

        // where it reads: frame i at i - at, `at` changing by inc a frame
        const bool moves = delay->at != delay->target;
        uint32_t at = delay->at;
        int32_t inc = 0;
        if (moves) {
            const float way = ((float)delay->target - (float)delay->at) * (1.0f / ONE);
            float v = way * (NEAR / RUN);
            v = v < UP ? UP : v > DOWN ? DOWN : v;
            v = delay->step += (v - delay->step) * 0.1f;        // (it gathers speed, as a tape)
            if (fabsf(way) < 0.3f && fabsf(v) < 0.01f) {        // the rest of the way in this run
                inc = (int32_t)(delay->target - delay->at) / (int32_t)n;
                delay->at = delay->target;
                delay->step = 0.0f;
            } else {
                inc = (int32_t)(v * ONE);
                delay->at += inc * (int32_t)n;
            }
        }
        // the frames it needs, the oldest `age` frames ago; between frames one before and two after as well
        uint32_t raw[2 * RUN + 6], run[RUN], age = at / ONE, m = n;
        if (moves) {
            age += 2;
            m = age + n + 2 - (at + inc * (int32_t)(n - 1)) / ONE;
        }
        uint32_t *const from = moves ? raw : run;
        const uint32_t rd = wr >= age ? wr - age : wr + len - age;
        const uint32_t m1 = m < len - rd ? m : len - rd;
        memcpy(from, buf + rd, m1 * sizeof(uint32_t));
        if (m1 < m) memcpy(from + m1, buf, (m - m1) * sizeof(uint32_t));
        for (uint32_t i = 0; i < m && age - i > delay->filled; i++) from[i] = 0;    // (from before it was switched on)
        if (moves) between(run, raw, n, age * ONE - at, ONE - inc);

        for (uint32_t i = 0; i < n; i++, bufIn += 2, bufOut += 2) {
            const uint32_t frame = run[i];
            const float tempL = unpack(frame & 0xffff), tempR = unpack(frame >> 16);
            const float in = bufIn[0] + bufIn[1];
            const float l = (pingpong ? tempR : tempL) * fb + in * negPan;
            const float r = (pingpong ? tempL : tempR) * fb + in * pan;
            run[i] = pack(l) | pack(r) << 16;       // (noise below its least is gone)
            any |= run[i];
            bufOut[0] += tempL * vol;
            bufOut[1] += tempR * vol;
        }
        memcpy(buf + wr, run, n * sizeof(uint32_t));
        if ((wr += n) == len) wr = 0;
        if (delay->filled < len) delay->filled += n;
        left -= n;
    }
    delay->empty = any ? 0 : delay->empty + bufLen / 2;
    delay->pos = wr;
}
