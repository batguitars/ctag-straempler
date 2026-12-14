#include "sdkconfig.h"
#include "i2s_per.h"
#include "freertos/FreeRTOS.h"
#include "driver/i2s.h"
#include "pin_defs.h"
#include "hal/i2s_ll.h"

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


    i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);   //install and start i2s driver

    i2s_set_pin(I2S_NUM_0, &pin_config);

    //i2s_set_clk(I2S_NUM_0, 44100, I2S_BITS_PER_SAMPLE_16BIT, I2S_BITS_PER_SAMPLE_16BIT);

    //i2s_driver_uninstall(i2s_num); //stop & destroy i2s driver
}

// The receive FIFO's rx_msb_right bit: ESP-IDF v4.1 (the original firmware) left it 0; v5's
// legacy driver sets it to 1 for every width, while v5's own default for 32 bit data on the
// ESP32 is 0. For the input measurements (test harness "rxmsb:N"); not kept.
void i2sPerSetRxMsbRight(int on)
{
    i2s_ll_rx_enable_msb_right(I2S_LL_GET_HW(0), on != 0);
}