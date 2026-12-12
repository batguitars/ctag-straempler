#pragma once
#include <stdbool.h>
#include "esp_wifi.h"

void initWifi(void);
void wifiWaitForConnected();
int isWiFiConnected();
void restartWifi(wifi_config_t *cfg);
// fills cfg from ssid/passwd; false if either is missing or too long for the driver
bool wifiConfigFromStrings(wifi_config_t *cfg, const char *ssid, const char *passwd);