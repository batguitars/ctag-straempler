#include <stdint.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include "delay.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_attr.h"


// The delay line: one buffer of interleaved L/R frames (PSRAM). The read tap is tapOffset frames
// ahead of the write position (so the delay is bufLen - tapOffset frames). Per frame one read and
// one write of the buffer, no division (2026-12: it was three '%' per frame, two buffers each
// written twice, and double-precision compares: the noise threshold was a double).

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
    delay->buf = heap_caps_calloc(delay->bufLen, 2 * sizeof(float), MALLOC_CAP_SPIRAM);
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
// 529 KB takes far longer than a block has, so delay_process clears what it is about to read
// until everything old has been written over.
void delay_restart(delay_t *delay){
    delay->filled = 0;
}

IRAM_ATTR void delay_process(delay_t *delay, const float* bufIn, float* bufOut, uint32_t bufLen){
    float *const buf = delay->buf;
    if (buf == NULL) return;
    const uint32_t len = delay->bufLen;
    const float fb = delay->feedback, vol = delay->volume;
    const float pan = 2.0f * delay->pan, negPan = 2.0f * (1.0f - delay->pan);
    const bool pingpong = delay->mode == DELAY_PINGPONG;
    const float th = DELAY_NOISE_THRESHOLD;
    uint32_t wr = delay->pos;
    uint32_t rd = wr + delay->tapOffset;        // (tapOffset <= len, wr < len)
    if (rd >= len) rd -= len;
    if (delay->filled < len) {
        // the frames to be read were written dist frames ago (0: a whole line ago)
        const uint32_t dist = delay->tapOffset < len ? len - delay->tapOffset : len;
        for (uint32_t i = 0; i < bufLen / 2 && delay->filled + i < dist; i++) {
            const uint32_t k = rd + i < len ? rd + i : rd + i - len;
            buf[2 * k] = buf[2 * k + 1] = 0.0f;
        }
        delay->filled += bufLen / 2;
    }
    for(uint32_t i = 0; i < bufLen / 2; i++){
        const float tempL = buf[2 * rd], tempR = buf[2 * rd + 1];
        const float in = bufIn[2 * i] + bufIn[2 * i + 1];
        float l = (pingpong ? tempR : tempL) * fb + in * negPan;
        float r = (pingpong ? tempL : tempR) * fb + in * pan;
#ifdef DELAY_REDUCE_NOISE
        if (l > -th && l < th) l = 0.0f;       // remove noise
        if (r > -th && r < th) r = 0.0f;
#endif
        buf[2 * wr] = l;
        buf[2 * wr + 1] = r;
        if (++wr == len) wr = 0;
        if (++rd == len) rd = 0;
        bufOut[2 * i] += tempL * vol;
        bufOut[2 * i + 1] += tempR * vol;
    }
    delay->pos = wr;
}
