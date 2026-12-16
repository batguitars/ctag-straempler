/* Simulator: the I2S calls the audio engine makes; implemented in src/audio_sim.c. */
#pragma once
#include <stddef.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef int i2s_port_t;
/* the driver's events (the simulator sends none) */
typedef enum { I2S_EVENT_DMA_ERROR, I2S_EVENT_TX_DONE, I2S_EVENT_RX_DONE, I2S_EVENT_TX_Q_OVF,
               I2S_EVENT_RX_Q_OVF } i2s_event_type_t;
typedef struct { i2s_event_type_t type; size_t size; } i2s_event_t;
#define I2S_NUM_0 0

/* stereo frames of two int32_t samples (24 bit, left-justified), 44.1 kHz;
 * blocks like the DMA does, which paces the audio task to real time */
esp_err_t i2s_write(i2s_port_t port, const void *src, size_t size, size_t *bytes_written, TickType_t ticks);
/* the codec's audio input: the --audio-in WAV file in a loop, or silence */
esp_err_t i2s_read(i2s_port_t port, void *dest, size_t size, size_t *bytes_read, TickType_t ticks);
/* the stall recovery's calls (audio.c i2s_recover): nothing to restart in the simulator */
static inline esp_err_t i2s_stop(i2s_port_t port) { (void)port; return ESP_OK; }
static inline esp_err_t i2s_start(i2s_port_t port) { (void)port; return ESP_OK; }
static inline esp_err_t i2s_zero_dma_buffer(i2s_port_t port) { (void)port; return ESP_OK; }
