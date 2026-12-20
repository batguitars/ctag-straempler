#pragma once
#include <stdbool.h>
#include "esp_wifi.h"

void initWifi(void);
void wifiWaitForConnected();
// true once connected, false if WiFi didn't connect within timeout_ms
bool wifiWaitForConnectedTimeout(uint32_t timeout_ms);
int isWiFiConnected();
// the module's IP address as text while connected (false and "" otherwise)
bool wifiGetIP(char *buf, size_t n);
void restartWifi(wifi_config_t *cfg);

// A search for networks (Settings > SSID). It pauses the attempts to connect, which the
// driver does not allow at the same time; they go on at its end or with wifiScanStop().
typedef struct { char ssid[33]; int8_t rssi; bool locked; } wifi_network_t;
bool wifiScanStart(void);                               // false: not possible
int wifiScanResults(wifi_network_t *out, int max);      // -1 still searching, -2 failed, or how many: strongest first
void wifiScanStop(void);                                // must follow, also after results
// fills cfg from ssid/passwd; false if either is missing or too long for the driver
bool wifiConfigFromStrings(wifi_config_t *cfg, const char *ssid, const char *passwd);
// test builds only (the harness's reboot:nowifi): the next start uses a network that
// cannot exist, once; the card's settings are not touched
void wifiTestUnreachableOnce(void);
// test builds only (the harness's wifistress): the radio stopped and started again
void wifiTestRestart(void);
// test builds only (the harness's wifi:off / wifi:on): the radio off, no retries; or on again
void wifiTestOff(bool off);