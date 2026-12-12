/* Simulator: just the WiFi config type the firmware's headers use. */
#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef struct { uint8_t ssid[32]; uint8_t password[64]; } wifi_sta_config_t;
typedef union { wifi_sta_config_t sta; } wifi_config_t;
