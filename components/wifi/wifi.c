#include <time.h>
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
#include "mdns.h"
#include "esp_log.h"
#include "wifi.h"
#include "fileio.h"

/* FreeRTOS event group to signal when we are connected & ready to make a request */
static EventGroupHandle_t wifi_event_group;
/* The event group allows multiple bits for each event,
   but we only care about one event - are we connected
   to the AP with an IP? */
const int CONNECTED_BIT = BIT0;
static const char *TAG = "WIFI";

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

    setenv("TZ", "CET", 1);
    tzset();

    //ESP_ERROR_CHECK( esp_wifi_stop() );
    return res;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        /* reconnect after losing the AP */
        xEventGroupClearBits(wifi_event_group, CONNECTED_BIT);
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(wifi_event_group, CONNECTED_BIT);
    }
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


static void start_mdns_service()
{
    // initialize mDNS
    ESP_ERROR_CHECK(mdns_init());
    // set mDNS hostname (required if you want to advertise services)
    ESP_ERROR_CHECK(mdns_hostname_set("ctag-modular"));
    // set default mDNS instance name
    ESP_ERROR_CHECK(mdns_instance_name_set("CTAG Strämpler"));

    // structure with TXT records
    mdns_txt_item_t serviceTxtData[3] = {
        {"board", "esp32"}, {"u", "user"}, {"p", "password"}};

    // initialize service
    ESP_LOGI("MDNS", "Initialize service...");
    ESP_ERROR_CHECK(mdns_service_add("CTAG-Webserver", "_http", "_tcp", 80,
                                    serviceTxtData, 3));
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
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK( esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL) );
    ESP_ERROR_CHECK( esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL) );
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK( esp_wifi_init(&cfg) );
    ESP_ERROR_CHECK( esp_wifi_set_storage(WIFI_STORAGE_RAM) );

    wifi_config_t wifi_config = buildWifiConfig();
    ESP_LOGI(TAG, "Setting WiFi configuration SSID %.32s", (const char*)wifi_config.sta.ssid);
    ESP_ERROR_CHECK( esp_wifi_set_mode(WIFI_MODE_STA) );
    ESP_ERROR_CHECK( esp_wifi_set_config(WIFI_IF_STA, &wifi_config) );
    ESP_ERROR_CHECK( esp_wifi_start() );

    obtain_time();

    start_mdns_service();
}

void restartWifi(wifi_config_t *cfg){
    ESP_ERROR_CHECK( esp_wifi_disconnect() );
    ESP_ERROR_CHECK( esp_wifi_stop() );
    ESP_ERROR_CHECK( esp_wifi_set_config(WIFI_IF_STA, cfg));
    ESP_ERROR_CHECK( esp_wifi_start());
}