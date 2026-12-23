#include <time.h>
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include "esp_system.h"
#include "esp_event.h"
#include "esp_attr.h"
#include <unistd.h>
#include "esp_sntp.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "mdns.h"
#include "esp_log.h"
#include "wifi.h"
#include "sysinfo.h"
#include "esp_app_desc.h"
#include "fileio.h"

/* FreeRTOS event group to signal when we are connected & ready to make a request */
static EventGroupHandle_t wifi_event_group;
/* The event group allows multiple bits for each event,
   but we only care about one event - are we connected
   to the AP with an IP? */
const int CONNECTED_BIT = BIT0;
static const char *TAG = "WIFI";
static char ip_str[16];     // the address while connected, "" otherwise (More > About)

static struct tm* tm_info;
static time_t time_now;

static void initialize_sntp(void)
{
    ESP_LOGI(TAG, "Initializing SNTP");
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
}

static int obtain_time(void)
{
	int res = 1;
    xEventGroupWaitBits(wifi_event_group, CONNECTED_BIT, false, true, portMAX_DELAY);

    initialize_sntp();

    // wait for time to be set
    int retry = 0;
    const int retry_count = 20;

    time(&time_now);
	tm_info = localtime(&time_now);

    while(tm_info->tm_year < (2016 - 1900) && ++retry < retry_count) {
        ESP_LOGI(TAG, "Waiting for system time to be set... (%d/%d)", retry, retry_count);
		vTaskDelay(500 / portTICK_PERIOD_MS);
        time(&time_now);
    	tm_info = localtime(&time_now);
    }
    if (tm_info->tm_year < (2016 - 1900)) {
    	ESP_LOGI(TAG, "System time NOT set.");
    	res = 0;
    }
    else {
    	ESP_LOGI(TAG, "System time is set.");
    }

    // TZ is set by the Timezone setting (menu_config.c)

    //ESP_ERROR_CHECK( esp_wifi_stop() );
    return res;
}

static const char *wifi_reason_str(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:               return "auth expired";
    case WIFI_REASON_AUTH_LEAVE:                return "deauthenticated by AP";
    case WIFI_REASON_ASSOC_LEAVE:               return "disassociated";
    case WIFI_REASON_ASSOC_TOOMANY:             return "AP has too many clients";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:    return "4-way handshake timeout (wrong password?)";
    case WIFI_REASON_HANDSHAKE_TIMEOUT:         return "handshake timeout (wrong password?)";
    case WIFI_REASON_802_1X_AUTH_FAILED:        return "802.1X auth failed";
    case WIFI_REASON_BEACON_TIMEOUT:            return "beacon timeout (lost AP)";
    case WIFI_REASON_NO_AP_FOUND:               return "no AP found with this SSID";
    case WIFI_REASON_AUTH_FAIL:                 return "authentication failed (wrong password?)";
    case WIFI_REASON_ASSOC_FAIL:                return "association failed";
    case WIFI_REASON_CONNECTION_FAIL:           return "connection failed";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY: return "AP found, but its security mode is not supported";
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD: return "AP found, but its auth mode is below the threshold";
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:     return "AP found, but signal is too weak";
    default:                                    return "see wifi_err_reason_t";
    }
}

// Reconnect handling. Retrying only from the disconnect event is fragile: if a single
// esp_wifi_connect() call fails, no further disconnect event arrives and retries stop for
// good. So a failed call, and every attempt after the first few, goes through a timer.
#define WIFI_FAST_RETRIES      10        // immediate retries before backing off
#define WIFI_RETRY_DELAY_US    (10 * 1000 * 1000)

static esp_timer_handle_t reconnect_timer = NULL;
static int attempts = 0;
static uint8_t last_reason = 0;
static bool wifi_test_off;      // test builds: "wifi:off", the radio off and no retries

static volatile bool scanning;  // no attempts to connect meanwhile

static void wifi_try_connect(void)
{
    if (wifi_test_off || scanning) return;
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_connect failed: %s, retrying in %d s", esp_err_to_name(err), WIFI_RETRY_DELAY_US / 1000000);
        esp_timer_stop(reconnect_timer);   // harmless if not running
        esp_timer_start_once(reconnect_timer, WIFI_RETRY_DELAY_US);
    }
}

static void reconnect_timer_cb(void *arg)
{
    wifi_try_connect();
}

/* ---- the search for networks (wifi.h). The UI task starts, polls and stops it, the event
 * task collects what was found. */
#define SCAN_MAX 24
#define SCAN_TIMEOUT_US (15 * 1000 * 1000)
EXT_RAM_BSS_ATTR static wifi_network_t scan_found[SCAN_MAX];
static volatile int scan_count;         // -1: not yet, -2: failed
static bool scan_running;               // the driver took the start
static int64_t scan_since;

static void scan_collect(uint32_t status)
{
    if (!scanning || scan_count != -1) return;
    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    if (n > 2 * SCAN_MAX) n = 2 * SCAN_MAX;
    wifi_ap_record_t *ap = n ? heap_caps_malloc(n * sizeof(*ap), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    if (status != 0 || (n && (ap == NULL || esp_wifi_scan_get_ap_records(&n, ap) != ESP_OK))) {
        free(ap);
        esp_wifi_clear_ap_list();
        scan_count = -2;
        return;
    }
    int found = 0;
    for (int i = 0; i < n; i++) {           // the driver's order: strongest first
        bool known = ap[i].ssid[0] == 0;    // (hidden: has no name to choose)
        for (int k = 0; k < found && !known; k++)
            known = strncmp(scan_found[k].ssid, (const char *)ap[i].ssid, 32) == 0;
        if (known || found == SCAN_MAX) continue;
        snprintf(scan_found[found].ssid, sizeof(scan_found[found].ssid), "%.32s", (const char *)ap[i].ssid);
        scan_found[found].rssi = ap[i].rssi;
        scan_found[found].locked = ap[i].authmode != WIFI_AUTH_OPEN;
        found++;
    }
    if (n == 0) esp_wifi_clear_ap_list();
    free(ap);
    __sync_synchronize();
    scan_count = found;
}

static void scan_try_start(void)
{
    // refused while an attempt to connect is still ending: the next poll tries again
    scan_running = esp_wifi_scan_start(NULL, false) == ESP_OK;
}

bool wifiScanStart(void)
{
#if CONFIG_STRAEMPLER_QEMU
    return false;
#endif
    if (wifi_test_off || reconnect_timer == NULL) return false;
    scan_count = -1;
    scan_since = esp_timer_get_time();
    scanning = true;
    esp_timer_stop(reconnect_timer);
    if (!isWiFiConnected()) esp_wifi_disconnect();
    scan_try_start();
    return true;
}

int wifiScanResults(wifi_network_t *out, int max)
{
    if (scan_count == -1) {
        if (esp_timer_get_time() - scan_since > SCAN_TIMEOUT_US) scan_count = -2;
        else if (!scan_running) scan_try_start();
    }
    const int n = scan_count;
    for (int i = 0; i < n && i < max; i++) out[i] = scan_found[i];
    return n > max ? max : n;
}

void wifiScanStop(void)
{
    if (!scanning) return;
    scanning = false;
    if (scan_count == -1 && scan_running) esp_wifi_scan_stop();
    if (!isWiFiConnected()) {               // a moment later: the driver may still be ending it
        esp_timer_stop(reconnect_timer);
        esp_timer_start_once(reconnect_timer, 500 * 1000);
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        wifi_try_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
        scan_collect(event_data ? ((wifi_event_sta_scan_done_t *)event_data)->status : 1);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {
        wifi_event_sta_connected_t *ev = (wifi_event_sta_connected_t *)event_data;
        ESP_LOGI(TAG, "Associated with %.*s (channel %d), waiting for IP", ev->ssid_len, (const char *)ev->ssid, ev->channel);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *ev = (wifi_event_sta_disconnected_t *)event_data;
        attempts++;
        // log when the reason changes and every 10th attempt, with free heap to spot leaks
        if (ev->reason != last_reason || attempts % 10 == 1) {
            ESP_LOGW(TAG, "Disconnected from %.*s: reason %d (%s), rssi %d, attempt %d, free heap %u (internal %u)",
                     ev->ssid_len, (const char *)ev->ssid, ev->reason, wifi_reason_str(ev->reason), ev->rssi, attempts,
                     (unsigned)esp_get_free_heap_size(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        }
        last_reason = ev->reason;
        xEventGroupClearBits(wifi_event_group, CONNECTED_BIT);
        ip_str[0] = 0;
        if (attempts <= WIFI_FAST_RETRIES) {
            wifi_try_connect();
        } else {
            if (attempts == WIFI_FAST_RETRIES + 1)
                ESP_LOGW(TAG, "Still not connected, retrying every %d s", WIFI_RETRY_DELAY_US / 1000000);
            esp_timer_stop(reconnect_timer);
            esp_timer_start_once(reconnect_timer, WIFI_RETRY_DELAY_US);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Got IP " IPSTR " after %d failed attempt(s)", IP2STR(&ev->ip_info.ip), attempts);
        esp_timer_stop(reconnect_timer);
        attempts = 0;
        last_reason = 0;
        snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ev->ip_info.ip));
        xEventGroupSetBits(wifi_event_group, CONNECTED_BIT);
    }
}

bool wifiGetIP(char *buf, size_t n)
{
    snprintf(buf, n, "%s", ip_str);
    return buf[0] != 0;
}

// returns true once connected, false if not connected within timeout_ms
bool wifiWaitForConnectedTimeout(uint32_t timeout_ms){
    if (wifi_event_group == NULL) return false;     // WiFi not started
    EventBits_t bits = xEventGroupWaitBits(wifi_event_group, CONNECTED_BIT, false, true, pdMS_TO_TICKS(timeout_ms));
    return (bits & CONNECTED_BIT) != 0;
}

void wifiWaitForConnected(){
    xEventGroupWaitBits(wifi_event_group, CONNECTED_BIT, false, true, portMAX_DELAY);
}

// returns true
int isWiFiConnected(){
    EventBits_t bits;
    bits = xEventGroupGetBits( wifi_event_group );
    if(bits & CONNECTED_BIT) 
        return 1;
    return 0;
}


static void start_mdns_service();

// the network time and mDNS need the connection: a task of their own waits for it, so that
// the start-up goes on without WiFi (the web server, freesound and decoding start at once)
static void network_services_task(void *arg)
{
    obtain_time();
    start_mdns_service();
    vTaskDelete(NULL);
}

#if CONFIG_STRAEMPLER_TEST_HARNESS
// test builds: "reboot:nowifi" makes the next start use a network that cannot exist, once
// (kept in RTC memory across the restart; the card's settings are not touched)
#define TH_NOWIFI_MAGIC 0x4e4f5749u
static RTC_NOINIT_ATTR uint32_t th_nowifi;
void wifiTestUnreachableOnce(void) { th_nowifi = TH_NOWIFI_MAGIC; }

// test builds: the radio stopped and started again (a fresh calibration and connect attempt;
// the harness's "wifistress", looking for disturbances WiFi causes elsewhere). Nothing
// logged here: the network's name stays out of the console.
void wifiTestRestart(void)
{
    esp_wifi_stop();
    esp_wifi_start();
}

// test builds: the radio off with no retries ("wifi:off"), or on again ("wifi:on")
void wifiTestOff(bool off)
{
    wifi_test_off = off;
    if (off) {
        esp_timer_stop(reconnect_timer);
        esp_wifi_stop();
    } else {
        esp_wifi_start();       // STA_START: a connect attempt
    }
}
#endif

// Without memory for it the module goes on without the name: its address still works.
static void start_mdns_service()
{
    esp_err_t err = mdns_init();
    // the hostname is required to advertise services
    if(err == ESP_OK) err = mdns_hostname_set("ctag-modular");
    if(err == ESP_OK) err = mdns_instance_name_set("CTAG Strämpler");

    // structure with TXT records
    mdns_txt_item_t serviceTxtData[3] = {
        {"board", "esp32"}, {"u", "user"}, {"p", "password"}};

    // initialize service
    if(err == ESP_OK) err = mdns_service_add("CTAG-Webserver", "_http", "_tcp", 80, serviceTxtData, 3);
    if(err == ESP_OK) ESP_LOGI("MDNS", "ctag-modular.local is announced");
    else ESP_LOGE("MDNS", "Not announced: %s", esp_err_to_name(err));
}

// copies a string into a fixed-size WiFi config field; returns false (and leaves the
// field empty) if it doesn't fit. ssid/password need not be NUL-terminated when full.
static bool copyWifiField(uint8_t *dst, size_t dst_sz, const char *src){
    memset(dst, 0, dst_sz);
    if(src == NULL) return false;
    size_t len = strlen(src);
    if(len > dst_sz) return false;
    memcpy(dst, src, len);
    return true;
}

bool wifiConfigFromStrings(wifi_config_t *cfg, const char *ssid, const char *passwd){
    memset(cfg, 0, sizeof(*cfg));
    if(!copyWifiField(cfg->sta.ssid, sizeof(cfg->sta.ssid), ssid)){
        ESP_LOGE(TAG, "SSID missing or longer than %d characters", (int)sizeof(cfg->sta.ssid));
        return false;
    }
    if(!copyWifiField(cfg->sta.password, sizeof(cfg->sta.password), passwd)){
        ESP_LOGE(TAG, "WiFi password missing or longer than %d characters", (int)sizeof(cfg->sta.password));
        return false;
    }
    return true;
}

static wifi_config_t buildWifiConfig(){
    wifi_config_t wifi_config;
    memset(&wifi_config, 0, sizeof(wifi_config));
    cJSON* root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    if(settings != NULL){
        cJSON *ssid = cJSON_GetObjectItemCaseSensitive(settings, "ssid");
        cJSON *passwd = cJSON_GetObjectItemCaseSensitive(settings, "passwd");
        wifiConfigFromStrings(&wifi_config,
                              cJSON_IsString(ssid) ? ssid->valuestring : NULL,
                              cJSON_IsString(passwd) ? passwd->valuestring : NULL);
    }else ESP_LOGE(TAG, "No settings in config");
    cJSON_Delete(root);
    return wifi_config;
}

void initWifi(void)
{
    ESP_ERROR_CHECK( nvs_flash_init() );
    ESP_ERROR_CHECK( esp_netif_init() );
    wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK( esp_event_loop_create_default() );
#if CONFIG_STRAEMPLER_QEMU
    // QEMU has no WiFi radio (its PHY start-up asserts): offline, but with the network
    // stack running, so that the rest of the start-up (web server, ...) runs as on a module
    // (the services task below waits for a connection that never comes, as on a module
    // without a network: the boot test checks that the start-up goes on regardless)
    ESP_LOGW(TAG, "QEMU build: no WiFi radio, staying offline");
    xTaskCreatePinnedToCore(network_services_task, "net_services", 4096, NULL, 5, NULL, 0);
    return;
#endif
    esp_netif_create_default_wifi_sta();
    const esp_timer_create_args_t timer_args = { .callback = reconnect_timer_cb, .name = "wifi_reconnect" };
    ESP_ERROR_CHECK( esp_timer_create(&timer_args, &reconnect_timer) );
    ESP_ERROR_CHECK( esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL) );
    ESP_ERROR_CHECK( esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL) );
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK( esp_wifi_init(&cfg) );
    ESP_ERROR_CHECK( esp_wifi_set_storage(WIFI_STORAGE_RAM) );

    wifi_config_t wifi_config = buildWifiConfig();
#if CONFIG_STRAEMPLER_TEST_HARNESS
    if (th_nowifi == TH_NOWIFI_MAGIC) {
        th_nowifi = 0;
        ESP_LOGW(TAG, "Test harness (reboot:nowifi): this start uses a network that does not exist");
        wifiConfigFromStrings(&wifi_config, "th-no-such-network", "th-no-such-network");
    }
#endif
    ESP_LOGI(TAG, "Setting WiFi configuration SSID %.32s", (const char*)wifi_config.sta.ssid);
    ESP_ERROR_CHECK( esp_wifi_set_mode(WIFI_MODE_STA) );
    ESP_ERROR_CHECK( esp_wifi_set_config(WIFI_IF_STA, &wifi_config) );
    ESP_ERROR_CHECK( esp_wifi_start() );

    xTaskCreatePinnedToCore(network_services_task, "net_services", 4096, NULL, 5, NULL, 0);
}

void restartWifi(wifi_config_t *cfg){
#if CONFIG_STRAEMPLER_QEMU
    (void)cfg;
    return;
#endif
    ESP_LOGI(TAG, "Applying new WiFi settings, SSID %.32s", (const char*)cfg->sta.ssid);
    esp_timer_stop(reconnect_timer);   // STA_START below triggers a fresh connect
    attempts = 0;
    last_reason = 0;
    // log, don't abort: disconnect fails harmlessly e.g. while a connection attempt is in progress
    ESP_ERROR_CHECK_WITHOUT_ABORT( esp_wifi_disconnect() );
    ESP_ERROR_CHECK_WITHOUT_ABORT( esp_wifi_stop() );
    xEventGroupClearBits(wifi_event_group, CONNECTED_BIT);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, cfg);
    if(err != ESP_OK) ESP_LOGE(TAG, "Setting WiFi config failed: %s", esp_err_to_name(err));
    ESP_ERROR_CHECK_WITHOUT_ABORT( esp_wifi_start() );
}

/* ---- figures for More > About (sysinfo.h; the simulator: sim/src/hw_stubs.c). Here, not in
 * a file of their own: only the menu uses them, and the linker reads this library first. */

bool sysinfoRSSI(int *dbm)
{
    wifi_ap_record_t ap;
    if (!isWiFiConnected() || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
    *dbm = ap.rssi;
    return true;
}

bool sysinfoSSID(char *buf, size_t n)
{
    wifi_ap_record_t ap;
    buf[0] = 0;
    if (!isWiFiConnected() || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
    snprintf(buf, n, "%.32s", (const char *)ap.ssid);
    return buf[0] != 0;
}

bool sysinfoMAC(uint8_t mac[6])
{
    return esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK;
}

void sysinfoMemory(size_t *int_free, size_t *int_min, size_t *psram_free)
{
    *int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    *int_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    *psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
}

const char *sysinfoResetReason(void)
{
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:   return "power on";
        case ESP_RST_EXT:       return "reset pin";
        case ESP_RST_SW:        return "restart";
        case ESP_RST_PANIC:     return "crash";
        case ESP_RST_INT_WDT:   return "watchdog (interrupt)";
        case ESP_RST_TASK_WDT:  return "watchdog (task)";
        case ESP_RST_WDT:       return "watchdog";
        case ESP_RST_DEEPSLEEP: return "deep sleep";
        case ESP_RST_BROWNOUT:  return "brownout";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "unknown";
    }
}

const char *sysinfoBuildDate(void)
{
    static char s[32];
    const esp_app_desc_t *d = esp_app_get_description();
    snprintf(s, sizeof(s), "%s %.5s", d->date, d->time);
    return s;
}
