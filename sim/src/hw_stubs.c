/*
 * Simulator, step 1: stand-ins for the parts that are not simulated yet. They keep the
 * firmware's behaviour where the menu depends on it (e.g. the audio task must keep
 * receiving parameter changes, or the menu would block) and report "not simulated"
 * where a feature needs the network or the audio engine.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "ui_events.h"
#include "audio.h"
#include "wifi.h"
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
    ui_ev_ts_t ev = { .event = event, .event_data = NULL };
    xQueueSend(input_queue, &ev, 0);
}

/* audio: components/audio is compiled as it is; its hardware is in audio_sim.c */

/* ------------------------------------------------------------------ WiFi (components/wifi) */

/* The menus need WiFi to be up (e.g. Sample opens only when connected), so by default the
 * simulated WiFi is connected; --no-wifi tests the offline behaviour. There is no network
 * behind it yet (step 3): freesound requests report that they are not simulated. */
int sim_wifi_connected = 1;

void initWifi(void)
{
    ESP_LOGI("WIFI", sim_wifi_connected ? "Simulated WiFi: connected (no network behind it yet)"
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

/* ------------------------------------------------------------------ web server (components/rest-api) */

void startRestAPI(QueueHandle_t q) { (void)q; ESP_LOGW("REST-API", "Web server is not simulated yet (step 3)"); }
void stopRestAPI(void) {}
void setRestAPIUserReceiveOn(void) {}
void setRestAPIUserReceiveOff(void) {}
void restAPIGetUploadStatus(int *state, int *progress) { *state = UPLOAD_IDLE; *progress = 0; }

/* ------------------------------------------------------------------ freesound (components/freesound) */

static QueueHandle_t fs_ui_queue;
static const char *const NOT_SIMULATED = "not in the simulator yet";
static freesound_dl_status_t dl_status;

void freesoundInit(QueueHandle_t q) { fs_ui_queue = q; }
void freesoundSetToken(const char *token) { (void)token; }

static void send_ui(ui_ev_t event, int data)
{
    ui_ev_ts_t ev = { .event = event, .event_data = (void *)(intptr_t)data };
    if (fs_ui_queue) xQueueSend(fs_ui_queue, &ev, portMAX_DELAY);
}

void freesoundGetInstance(const char *id)
{
    ESP_LOGW("FREESOUND", "Download of sound %s: %s", id ? id : "", NOT_SIMULATED);
    dl_status.state = FS_DL_FAILED;
    snprintf(dl_status.message, sizeof(dl_status.message), "%s", NOT_SIMULATED);
    send_ui(EV_FREESND_NOT_FOUND, 0);
}

esp_err_t freesoundDownloadFromWeb(const char *id) { (void)id; return ESP_ERR_NOT_SUPPORTED; }
void freesoundGetDownloadStatus(freesound_dl_status_t *out) { *out = dl_status; }

cJSON *freesoundSearchBlocking(const char *query, bool by_tag, int max_results, char *err, size_t err_sz)
{
    (void)query; (void)by_tag; (void)max_results;
    snprintf(err, err_sz, "%s", NOT_SIMULATED);
    return NULL;
}

void freesoundStartSearch(const char *query, bool by_tag)
{
    ESP_LOGW("FREESOUND", "Search by %s '%s': %s", by_tag ? "tag" : "text", query ? query : "", NOT_SIMULATED);
    send_ui(EV_FREESND_SEARCH_DONE, -1);
}

list_t *freesoundTakeSearchResults(void) { return NULL; }
const char *freesoundSearchError(void) { return NOT_SIMULATED; }
