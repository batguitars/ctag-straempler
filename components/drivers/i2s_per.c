#include "esp_attr.h"
#include "sdkconfig.h"
#include "i2s_per.h"
#include "freertos/FreeRTOS.h"
#include "driver/i2s.h"
#include "pin_defs.h"
#include "hal/i2s_ll.h"

static QueueHandle_t i2s_events;
IRAM_ATTR QueueHandle_t i2sPerEvents(void) { return i2s_events; }   // (the audio task, each block)

void init_i2s(){
    static const i2s_config_t i2s_config = {
        .mode = I2S_MODE_SLAVE | I2S_MODE_TX | I2S_MODE_RX,
        .sample_rate = 44100,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
        .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
        .communication_format = I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_MSB,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1, // default interrupt priority would be 0
        .dma_buf_count = 4,
        .dma_buf_len = 32,
#if CONFIG_STRAEMPLER_QEMU
        .use_apll = false   // QEMU does not emulate the audio PLL (sdkconfig.qemu)
#else
        .use_apll = true
#endif
    };

    static const i2s_pin_config_t pin_config = {
        .bck_io_num = I2S_BCLK_PIN,
        .ws_io_num = I2S_LRCLK_PIN,
        .data_out_num = I2S_DACDAT_PIN,
        .data_in_num = I2S_ADCDAT_PIN
    };


    i2s_driver_install(I2S_NUM_0, &i2s_config, 16, &i2s_events);   // install and start; events: underruns

    i2s_set_pin(I2S_NUM_0, &pin_config);


    //i2s_set_clk(I2S_NUM_0, 44100, I2S_BITS_PER_SAMPLE_16BIT, I2S_BITS_PER_SAMPLE_16BIT);

    //i2s_driver_uninstall(i2s_num); //stop & destroy i2s driver
}

// The four format bits in which ESP-IDF v5.5's legacy driver differs from v4.1, which the
// original firmware used (for the same i2s_config): v4.1 set msb_right 0 and, for
// I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_MSB (then two flags), msb_shift 0; v5.5 sets
// msb_right 1 and msb_shift 1 (Philips), for receive and transmit. Which is right on the
// chip is measured on the module (test harness "i2s:", tools/testharness/module_session.py
// i2s; measured 2026-12-14: v5.5's values are right, v4.1's msb_shift 0 reads garbage);
// -1 keeps a bit. bits[6]: rx_msb_right, rx_msb_shift, tx_msb_right, tx_msb_shift,
// and the slot order, rx_right_first, tx_right_first (0 in both versions; measured on the
// module, the codec's right channel is the first word of each pair either way: these
// bits change nothing in this mode; audio.c swaps the pairs, i2s_per.h).
void i2sPerSetFormatBits(const int bits[6])
{
    i2s_dev_t *hw = I2S_LL_GET_HW(0);
    if (bits[0] >= 0) i2s_ll_rx_enable_msb_right(hw, bits[0] != 0);
    if (bits[1] >= 0) i2s_ll_rx_enable_msb_shift(hw, bits[1] != 0);
    if (bits[2] >= 0) i2s_ll_tx_enable_msb_right(hw, bits[2] != 0);
    if (bits[3] >= 0) i2s_ll_tx_enable_msb_shift(hw, bits[3] != 0);
    if (bits[4] >= 0) i2s_ll_rx_enable_right_first(hw, bits[4] != 0);
    if (bits[5] >= 0) i2s_ll_tx_enable_right_first(hw, bits[5] != 0);
}

void i2sPerGetFormatBits(int bits[6])
{
    i2s_dev_t *hw = I2S_LL_GET_HW(0);
    bits[0] = hw->conf.rx_msb_right;
    bits[1] = hw->conf.rx_msb_shift;
    bits[2] = hw->conf.tx_msb_right;
    bits[3] = hw->conf.tx_msb_shift;
    bits[4] = hw->conf.rx_right_first;
    bits[5] = hw->conf.tx_right_first;
}