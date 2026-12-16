#pragma once

void init_i2s();
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
// the driver's events (i2s_event_t): I2S_EVENT_TX_Q_OVF = the output ran dry and the DMA
// sent a buffer again (NULL before init_i2s and in the simulator)
QueueHandle_t i2sPerEvents(void);
// the format bits v4.1 and v5.5 set differently (i2s_per.c); -1: keep
void i2sPerSetFormatBits(const int bits[6]);
void i2sPerGetFormatBits(int bits[6]);

#include <stdint.h>
// The ESP32 puts the codec's right channel first in each pair of words, in both directions
// (measured on the module, 2026-12-14: right input -> word 0, word 0 -> right output; the
// slot-order bits rx/tx_right_first have no effect in this mode; the codec's LRP bit flips
// only the DAC). The firmware takes word 0 as left, so it swaps each pair after i2s_read
// and before i2s_write.
static inline void i2sPerSwapPairs(int32_t *buf, int n_words)
{
    for (int i = 0; i + 1 < n_words; i += 2) {
        int32_t t = buf[i];
        buf[i] = buf[i + 1];
        buf[i + 1] = t;
    }
}