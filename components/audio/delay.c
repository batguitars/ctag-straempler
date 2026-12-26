#include <stdbool.h>
#include <stdint.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include "delay.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_attr.h"


// The delay line: one buffer of L/R frames (PSRAM), 16 bits a side (until 2026-12-26 floats, 529 KB). The read tap is tapOffset frames
// ahead of the write position (so the delay is bufLen - tapOffset frames). Per frame one read and
// one write of the buffer, no division (2026-12: it was three '%' per frame, two buffers each
// written twice, and double-precision compares: the noise threshold was a double).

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

static uint32_t tap_offset(const delay_t *delay, float f)
{
    if (!(f > 0.0f)) return 0;
    uint32_t t = (uint32_t)f;
    return t > delay->bufLen ? delay->bufLen : t;
}

void delay_create(delay_t *delay, float sampleRate, float msMaxLength, delay_cfg_t cfg){
    delay->msMaxLength = msMaxLength;
    delay->msLength = cfg.msLength;
    delay->sampleRate = sampleRate;
    delay->feedback = cfg.feedback;
    delay->pan = cfg.pan;
    delay->volume = cfg.volume;
    delay->pos = 0;
    delay->filled = 0;
    delay->mode = cfg.mode;

    delay->bufLen = ceilf(sampleRate * msMaxLength / 1000.0f);
    delay->fTapOffset = sampleRate * (msMaxLength - cfg.msLength) / 1000.0f;
    delay->tapOffset = tap_offset(delay, delay->fTapOffset);
    delay->buf = heap_caps_calloc(delay->bufLen, sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    if(delay->buf == NULL){
        ESP_LOGE("DELAY", "Could not allocate memory --> delay buffer!");
    }
}

void delay_free(delay_t *delay){
    free(delay->buf);
    delay->buf = NULL;
}

IRAM_ATTR void delay_set_params_smooth(delay_t *delay, delay_cfg_t cfg){
    delay->msLength = cfg.msLength;
    delay->fTapOffset = 0.995f * delay->fTapOffset + 0.005f * (delay->msMaxLength - delay->msLength) * delay->sampleRate * 0.001f;
    delay->tapOffset = tap_offset(delay, delay->fTapOffset);
    delay->feedback = 0.8f * delay->feedback + 0.2f * cfg.feedback;
    delay->pan = 0.8f * delay->pan + 0.2f * cfg.pan;
    delay->volume = 0.8f * delay->volume + 0.2f * cfg.volume;
    delay->mode = cfg.mode;
}

void delay_set_params(delay_t *delay, delay_cfg_t cfg){
    delay->msLength = cfg.msLength;
    delay->fTapOffset = (delay->msMaxLength - delay->msLength) * delay->sampleRate * 0.001f;
    delay->tapOffset = tap_offset(delay, delay->fTapOffset);
    delay->feedback = cfg.feedback;
    delay->pan = cfg.pan;
    delay->volume = cfg.volume;
    delay->mode = cfg.mode;
}

// The line empty again, for the delay switched on: what is in it counts as old. Clearing its
// 265 KB takes far longer than a block has, so delay_process clears what it is about to read
// until everything old has been written over.
void delay_restart(delay_t *delay){
    delay->filled = 0;
}

IRAM_ATTR void delay_process(delay_t *delay, const float* bufIn, float* bufOut, uint32_t bufLen){
    uint32_t *const buf = delay->buf;
    if (buf == NULL) return;
    const uint32_t len = delay->bufLen;
    const float fb = delay->feedback, vol = delay->volume;
    const float pan = 2.0f * delay->pan, negPan = 2.0f * (1.0f - delay->pan);
    const bool pingpong = delay->mode == DELAY_PINGPONG;
    uint32_t wr = delay->pos;
    uint32_t rd = wr + delay->tapOffset;        // (tapOffset <= len, wr < len)
    if (rd >= len) rd -= len;
    if (delay->filled < len) {
        // the frames to be read were written dist frames ago (0: a whole line ago)
        const uint32_t dist = delay->tapOffset < len ? len - delay->tapOffset : len;
        for (uint32_t i = 0; i < bufLen / 2 && delay->filled + i < dist; i++) {
            const uint32_t k = rd + i < len ? rd + i : rd + i - len;
            buf[k] = 0;
        }
        delay->filled += bufLen / 2;
    }
    for(uint32_t i = 0; i < bufLen / 2; i++){
        const uint32_t frame = buf[rd];
        const float tempL = unpack(frame & 0xffff), tempR = unpack(frame >> 16);
        const float in = bufIn[2 * i] + bufIn[2 * i + 1];
        float l = (pingpong ? tempR : tempL) * fb + in * negPan;
        float r = (pingpong ? tempL : tempR) * fb + in * pan;
        buf[wr] = pack(l) | pack(r) << 16;     // (noise below its least is gone)
        if (++wr == len) wr = 0;
        if (++rd == len) rd = 0;
        bufOut[2 * i] += tempL * vol;
        bufOut[2 * i + 1] += tempR * vol;
    }
    delay->pos = wr;
}
