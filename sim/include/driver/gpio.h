/* Simulator: GPIO calls do nothing (the display and inputs are simulated above GPIO level). */
#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef int gpio_num_t;
#define GPIO_NUM_NC (-1)
static inline esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level) { (void)pin; (void)level; return ESP_OK; }
static inline int gpio_get_level(gpio_num_t pin) { (void)pin; return 0; }
