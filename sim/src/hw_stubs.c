/*
 * Simulator, step 1: stand-ins for the parts that are not simulated yet. They keep the
 * firmware's behaviour where the menu depends on it (e.g. the audio task must keep
 * receiving parameter changes, or the menu would block) and report "not simulated"
 * where a feature needs the network or the audio engine.
 */
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "ui_events.h"
#include "audio.h"
#include "wifi.h"
#include "sysinfo.h"
#include "rest-api.h"
#include "freesound.h"
#include "storage.h"
#include "fileio.h"
#include "sdcard_sim.h"
#include "sim_input.h"
#include "testharness.h"


/* ------------------------------------------------------------------ SD card (drivers/storage.c) */

void mountSDStorage(void)
{
    ESP_LOGI("SD", "Initializing SD card");
    if (!sim_sd_is_mounted()) {
        ESP_LOGE("SD", "No SD card image mounted");
        return;
    }
    checkSDStructure();
}

void unmountSDStorage(void) {}

/* ------------------------------------------------------------------ encoder (drivers/gpio.c) */

static QueueHandle_t input_queue;

/* the test harness's reboot: the simulator cannot restart the firmware in place */
void th_platform_reboot(void) { }

void initGPIO(QueueHandle_t q)
{
    input_queue = q;
    th_init(q);   /* the test harness's encoder commands (components/testharness) */
}

void sim_input_post(ui_ev_t event)
{
    if (!input_queue) return;
    ui_ev_ts_t ev = { .event = event, .event_data = (void *)(uintptr_t)(uint32_t)esp_timer_get_time() };
    xQueueSend(input_queue, &ev, 0);
}

/* audio: components/audio is compiled as it is; its hardware is in audio_sim.c */

/* ------------------------------------------------------------------ WiFi (components/wifi) */

/* The menus need WiFi to be up (e.g. Sample opens only when connected), so by default the
 * simulated WiFi is connected, to the desktop's network: freesound requests go out through
 * curl (src/http_client_sim.c); --no-wifi tests the offline behaviour. */
int sim_wifi_connected = 1;

void initWifi(void)
{
    ESP_LOGI("WIFI", sim_wifi_connected ? "Simulated WiFi: connected (the desktop's network)"
                                        : "Simulated WiFi: offline (--no-wifi)");
}

void wifiWaitForConnected(void)
{
    while (!sim_wifi_connected) vTaskDelay(pdMS_TO_TICKS(1000));
}

bool wifiWaitForConnectedTimeout(uint32_t timeout_ms)
{
    if (!sim_wifi_connected) vTaskDelay(pdMS_TO_TICKS(timeout_ms));
    return sim_wifi_connected;
}

int isWiFiConnected(void) { return sim_wifi_connected; }
/* More > About (sysinfo.h): fixed figures, the build's own date */
bool sysinfoRSSI(int *dbm) { *dbm = -55; return sim_wifi_connected; }
bool sysinfoSSID(char *buf, size_t n)
{
    snprintf(buf, n, "%s", sim_wifi_connected ? "SimNet" : "");
    return sim_wifi_connected;
}
bool sysinfoMAC(uint8_t mac[6])
{
    static const uint8_t m[6] = {0x02, 0x00, 0x00, 0x5e, 0x00, 0x01};   /* locally administered */
    memcpy(mac, m, 6);
    return true;
}
void sysinfoMemory(size_t *int_free, size_t *int_min, size_t *psram_free)
{
    *int_free = 90 * 1024; *int_min = 80 * 1024; *psram_free = 3500 * 1024;
}
const char *sysinfoResetReason(void) { return "power on"; }
const char *sysinfoBuildDate(void) { return __DATE__ " " __TIME__; }

bool wifiGetIP(char *buf, size_t n)
{
    snprintf(buf, n, "%s", sim_wifi_connected ? "127.0.0.1" : "");
    return sim_wifi_connected;
}
void wifiTestRestart(void) {}             /* no radio in the simulator */
void wifiTestOff(bool off) { (void)off; }
void wifiTestUnreachableOnce(void) {}   /* the simulator cannot reboot; --no-wifi instead */
/* Settings > SSID: a fixed list after a moment; offline: nothing found */
static int64_t scan_at;
bool wifiScanStart(void) { scan_at = esp_timer_get_time(); return true; }
void wifiScanStop(void) {}
int wifiScanResults(wifi_network_t *out, int max)
{
    static const wifi_network_t nets[] = {
        {"SimNet", -48, true}, {"Cafe (guests)", -63, false}, {"A network name of 32 characters.", -82, true}};
    if (esp_timer_get_time() - scan_at < 1000 * 1000) return -1;
    if (!sim_wifi_connected) return 0;
    int n = sizeof(nets) / sizeof(nets[0]);
    if (n > max) n = max;
    memcpy(out, nets, n * sizeof(nets[0]));
    return n;
}
void restartWifi(wifi_config_t *cfg) { (void)cfg; ESP_LOGI("WIFI", "restartWifi (not simulated)"); }

bool wifiConfigFromStrings(wifi_config_t *cfg, const char *ssid, const char *passwd)
{
    if (!ssid || !passwd || strlen(ssid) > sizeof(cfg->sta.ssid) || strlen(passwd) >= sizeof(cfg->sta.password))
        return false;
    memset(cfg, 0, sizeof(*cfg));
    memcpy(cfg->sta.ssid, ssid, strlen(ssid));
    memcpy(cfg->sta.password, passwd, strlen(passwd));
    return true;
}

