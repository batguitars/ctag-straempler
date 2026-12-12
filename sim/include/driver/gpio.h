/* Simulator: GPIO. Outputs do nothing; the trigger inputs read the simulated trigger
 * state (src/audio_sim.c), other inputs read 1. */
#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef int gpio_num_t;
#define GPIO_NUM_NC (-1)
static inline esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level) { (void)pin; (void)level; return ESP_OK; }
int gpio_get_level(gpio_num_t pin);
