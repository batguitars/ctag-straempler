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
