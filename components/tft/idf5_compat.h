/*
 * Compatibility shim for building the (unmodified) ESP32_TFT_library submodule
 * against ESP-IDF v5.x. Force-included via components/tft/CMakeLists.txt.
 */
#pragma once

#include "freertos/FreeRTOS.h"
#include "soc/io_mux_reg.h"      // PIN_FUNC_SELECT, PIN_FUNC_GPIO
#include "soc/gpio_periph.h"     // GPIO_PIN_MUX_REG
#include "esp_rom_gpio.h"

#ifndef portTICK_RATE_MS
#define portTICK_RATE_MS portTICK_PERIOD_MS
#endif

// ROM GPIO matrix helpers were renamed in v5
#define gpio_matrix_out(gpio, sig, out_inv, oen_inv) esp_rom_gpio_connect_out_signal((gpio), (sig), (out_inv), (oen_inv))
#define gpio_matrix_in(gpio, sig, inv)               esp_rom_gpio_connect_in_signal((gpio), (sig), (inv))
#define gpio_pad_select_gpio(gpio)                   esp_rom_gpio_pad_select_gpio(gpio)

// The library's drawing code goes to flash, not IRAM: it runs in the UI's tasks (no
// interrupt handlers: the SPI is polled), and the IRAM is better spent on the audio task,
// whose per-block code otherwise waits on the flash cache while the Macro Osc keeps it busy
// except the drawing path (TFT_IRAM below: the pixel loops, DMA sends, window, select; but
// not the select's register setup, only needed when another device had the bus),
// which slowed by 40 % from flash: the UI shares core 0 and its cache with the Macro Osc
#include "esp_attr.h"
#undef IRAM_ATTR
#define IRAM_ATTR
// (for size: what takes the time is the bus, a pixel is converted while the ones before are sent)
#define TFT_IRAM __attribute__((section(".iram1.tft"), optimize("Os")))
