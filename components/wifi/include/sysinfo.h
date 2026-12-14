#pragma once
// Figures for More > About (firmware: wifi.c; simulator: sim/src/hw_stubs.c)
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool sysinfoRSSI(int *dbm);                 // WiFi signal while connected
bool sysinfoSSID(char *buf, size_t n);      // the network's name while connected (display only: never logged)
bool sysinfoMAC(uint8_t mac[6]);            // the WiFi station's MAC address
// internal RAM free now and lowest since boot, PSRAM free (bytes)
void sysinfoMemory(size_t *int_free, size_t *int_min, size_t *psram_free);
const char *sysinfoResetReason(void);       // why the module last started, e.g. "power on"
const char *sysinfoBuildDate(void);         // the firmware's build date and time
