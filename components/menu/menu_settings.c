// Settings: WiFi, the API key, time zone and the module's own ones (kept in CONFIG.JSN)
#include <string.h>
#include <stdio.h>
#include "menu_priv.h"
#include "audio.h"
#include "cv_cal.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "fileio.h"
#include "freesound.h"
#include "menu_config.h"
#include "menu_items.h"
#include "preset.h"
#include "string_tools.h"
#include "testharness.h"
#include "textentry.h"
#include "ui_events.h"
#include "wifi.h"

// CONFIG.JSN as an open menu holds it (Settings) to write it back
// later, or NULL: a change made meanwhile must go in here too, or it would be undone
cJSON *cfg_open = NULL;

static void set_api_key(cJSON *cfg, const char *key){
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(cfg, "settings");
    if(settings == NULL) return;
    cJSON *val = cJSON_CreateString(key);
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "apikey", val))
        cJSON_AddItemToObject(settings, "apikey", val);
}

bool menuStoreApiKey(const char *key){
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    if(cfg != NULL){
        set_api_key(cfg, key);
        writeJSONObject("/sdcard/CONFIG.JSN", cfg);
        cJSON_Delete(cfg);
    }
    // read back: did it reach the card?
    cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    const cJSON *val = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cfg, "settings"), "apikey");
    bool ok = cJSON_IsString(val) && strcmp(val->valuestring, key) == 0;
    cJSON_Delete(cfg);
    if(ok){
        set_api_key(cfg_open, key);
        freesoundSetToken(key);
    }
    ESP_LOGI("SETTINGS", "Freesound API key from the web page %s", ok ? "saved" : "NOT saved (write failed?)");
    return ok;
}

int tz_index = 0;   // see timezoneLabel()
int ss_index = 0;   // see screensaverLabel()
int lp_index = 0;   // see longPressLabel()
bool preview_on;    // Settings > Preview
bool voice_start = true;     // Settings > Voice Start
bool swap_cv67;     // Settings > Swap CV 6/7

// a voice that no envelope closes (Macro Osc, WORM, a looped sample): sounds on its own, or from its first trigger
static const char *voiceStartLabel(void){ return voice_start ? "By itself" : "On trigger"; }

int settings_def_handler(int it_id, int event, void* event_data){
    const int menu_items[] = {SID_WIFI_SSID, SID_WIFI_PASSWD, SID_APIKEY, SID_TIMEZONE, SID_SCREENSAVER, SID_LONG_PRESS, SID_PREVIEW, SID_SWAP_CV67, SID_VOICE_START};
    const int items = sizeof(menu_items)/sizeof(int);
    static int menu_pos = 0, selected = 0;
    static cJSON *cfgData = NULL, *settings = NULL;
    if(event != EV_ENTERED_MENU && settings == NULL){       // (the message below: nothing to set)
        if(event != EV_SHORT_PRESS && event != EV_LONG_PRESS) return 0;
        menuTFTFlushMenuDataRect();
        return M_MORE;
    }
    switch(event){
        case EV_ENTERED_MENU:
            selected = 0;
            cfgData = _state_json != NULL ? (cJSON*) _state_json : readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
            settings = cJSON_GetObjectItemCaseSensitive(cfgData, "settings");
            if(settings == NULL && cfgData != NULL) settings = cJSON_AddObjectToObject(cfgData, "settings");
            cfg_open = cfgData;
            if(settings == NULL){
                ESP_LOGE("SETTINGS", "CONFIG.JSN cannot be read");
                menuTFTPrintMessage("The settings cannot be read", "Check the card, then try again", "press: back");
                break;
            }
            menuTFTPrintMenu(settings_menus, &n_settings_menus);
            menuTFTSelectMenuItem(&menu_pos, 0, settings_menus, &n_settings_menus);
            ESP_LOGI("SETTINGS", "Settings menu entered (%s)", _state_json != NULL ? "returning from input, edits kept" : "loaded CONFIG.JSN");
            menuTFTPrintSettings(settings);
            menuTFTPrintTimezone(settings_menus, &n_settings_menus, timezoneLabel(tz_index));
            menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Screensaver", screensaverLabel(ss_index));
            menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Long Press", longPressLabel(lp_index));
            menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Preview", preview_on ? "On" : "Off");
            menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Swap CV 6/7", swap_cv67 ? "On" : "Off");
            menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Voice Start", voiceStartLabel());
            break;
        case EV_FWD:
            if(!selected){
                menu_pos++;
                if(menu_pos >= items) menu_pos = 0;
                menuTFTSelectMenuItem(&menu_pos, 0, settings_menus, &n_settings_menus);
            }else if(menu_items[menu_pos] == SID_SCREENSAVER){
                incSettingsItem(&ss_index, SID_SCREENSAVER);
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Screensaver", screensaverLabel(ss_index));
            }else if(menu_items[menu_pos] == SID_LONG_PRESS){
                incSettingsItem(&lp_index, SID_LONG_PRESS);
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Long Press", longPressLabel(lp_index));
            }else if(menu_items[menu_pos] == SID_PREVIEW){
                preview_on = !preview_on;
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Preview", preview_on ? "On" : "Off");
            }else if(menu_items[menu_pos] == SID_SWAP_CV67){
                swap_cv67 = !swap_cv67;
                audioCVSwap67(swap_cv67);
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Swap CV 6/7", swap_cv67 ? "On" : "Off");
            }else if(menu_items[menu_pos] == SID_VOICE_START){
                voice_start = !voice_start;
                audioSelfStart(voice_start);
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Voice Start", voiceStartLabel());
            }else{
                incSettingsItem(&tz_index, menu_items[menu_pos]);
                menuTFTPrintTimezone(settings_menus, &n_settings_menus, timezoneLabel(tz_index));
            }
            break;
        case EV_BWD:
            if(!selected){
                menu_pos--;
                if(menu_pos < 0) menu_pos = items - 1;
                menuTFTSelectMenuItem(&menu_pos, 0, settings_menus, &n_settings_menus);
            }else if(menu_items[menu_pos] == SID_SCREENSAVER){
                decSettingsItem(&ss_index, SID_SCREENSAVER);
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Screensaver", screensaverLabel(ss_index));
            }else if(menu_items[menu_pos] == SID_LONG_PRESS){
                decSettingsItem(&lp_index, SID_LONG_PRESS);
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Long Press", longPressLabel(lp_index));
            }else if(menu_items[menu_pos] == SID_PREVIEW){
                preview_on = !preview_on;
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Preview", preview_on ? "On" : "Off");
            }else if(menu_items[menu_pos] == SID_SWAP_CV67){
                swap_cv67 = !swap_cv67;
                audioCVSwap67(swap_cv67);
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Swap CV 6/7", swap_cv67 ? "On" : "Off");
            }else if(menu_items[menu_pos] == SID_VOICE_START){
                voice_start = !voice_start;
                audioSelfStart(voice_start);
                menuTFTPrintSettingValue(settings_menus, &n_settings_menus, "Voice Start", voiceStartLabel());
            }else{
                decSettingsItem(&tz_index, menu_items[menu_pos]);
                menuTFTPrintTimezone(settings_menus, &n_settings_menus, timezoneLabel(tz_index));
            }
            break;
        case EV_SHORT_PRESS:
            if(menu_items[menu_pos] != SID_TIMEZONE && menu_items[menu_pos] != SID_SCREENSAVER
               && menu_items[menu_pos] != SID_LONG_PRESS && menu_items[menu_pos] != SID_PREVIEW
               && menu_items[menu_pos] != SID_SWAP_CV67 && menu_items[menu_pos] != SID_VOICE_START){
                ESP_LOGI("SETTINGS", "Opening input for %s", settings_menus[menu_pos]);
                _state_json = (void*) cfgData;
                _state_data = (void*) &menu_pos;
                return menu_items[menu_pos] == SID_WIFI_SSID ? M_SETTINGS_WIFI : M_SETTINGS_INPUT;
            }else{
                selected = !selected;
                menuTFTSelectMenuItem(&menu_pos, selected, settings_menus, &n_settings_menus);
            }
            break;
        case EV_LONG_PRESS: ;
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, settings_menus, &n_settings_menus);
                break;
            }
            int wifiChanged = wifiSettingsChanged(settings);
            ESP_LOGI("SETTINGS", "Leaving settings: saving CONFIG.JSN, WiFi settings %s", wifiChanged ? "changed" : "unchanged");
            storeTimezone(settings, tz_index);
            storeScreensaver(settings, ss_index);
            storeLongPress(settings, lp_index);
            storePreview(settings, preview_on);
            storeSwapCV67(settings, swap_cv67);
            storeVoiceStart(settings, voice_start);
            //save current settings on menu exit
            const bool saved = writeJSONObject("/sdcard/CONFIG.JSN", cfgData);
            ESP_LOGI("SETTINGS", "CONFIG.JSN %s", saved ? "written" : "NOT updated");
            //set token 
            cJSON *token = cJSON_GetObjectItemCaseSensitive(settings, "apikey");
            if(cJSON_IsString(token)) freesoundSetToken(token->valuestring);
            //if wifi settings changed reconnect wifi with new config
            if(wifiChanged){
                ESP_LOGI("UI", "Wifi settings have changed. Reconnecting...");
                cJSON *ssidObj = cJSON_GetObjectItemCaseSensitive(settings, "ssid");
                cJSON *passwdObj = cJSON_GetObjectItemCaseSensitive(settings, "passwd");
                const char *ssid = cJSON_IsString(ssidObj) ? ssidObj->valuestring : NULL;
                const char *passwd = cJSON_IsString(passwdObj) ? passwdObj->valuestring : NULL;
                wifi_config_t wifi_config;
                if(wifiConfigFromStrings(&wifi_config, ssid, passwd)){
                    restartWifi(&wifi_config);
                }
            }
            menuTFTFlushMenuDataRect();
            _state_data = NULL;
            _state_json = NULL;
            menu_pos = 0;
            cfg_open = NULL;
            cJSON_Delete(cfgData);
            cfgData = settings = NULL;
            if(!saved){         // (in use all the same, until the module is switched off)
                menuTFTPrintMessage("The settings are not saved", "The card cannot be written", "press: back");
                return 0;
            }
            return M_MORE;
            break;
        default:
            break;
    }

    return 0; // remain in current menu
}

// settings edited by the text input menu, indexed like settings_menus[] (SSID, Password, Api Key).
// Look them up by key: CONFIG.JSN may be hand-edited, so the key order isn't guaranteed.
static const char *settings_keys[] = {"ssid", "passwd", "apikey"};
// maximum lengths: 802.11 SSID 32, WPA2 passphrase 63, freesound_token buffer 47
static const int settings_max_len[] = {32, 63, 47};
#define N_SETTINGS_KEYS (sizeof(settings_keys) / sizeof(settings_keys[0]))

static bool input_empty = false;        // the text input starts empty, not with the old value

static void set_setting(cJSON *settings, const char *key, const char *value){
    if(cJSON_GetObjectItemCaseSensitive(settings, key) != NULL)
        cJSON_ReplaceItemInObjectCaseSensitive(settings, key, cJSON_CreateString(value));
    else
        cJSON_AddStringToObject(settings, key, value);
}

// Settings > SSID: the networks in reach, strongest first; or type the name. A network with
// a password goes on to its input. Like the rest of Settings, applied on leaving Settings.
#define WIFI_LIST_MAX 20
int settings_wifi_def_handler(int it_id, int event, void* event_data){
    EXT_RAM_BSS_ATTR static wifi_network_t nets[WIFI_LIST_MAX];
    static int count = 0, sel = 0;          // count: -1 searching, -2 failed
    static int passwd_pos = 1;              // the password's row in Settings
    cJSON *settings = cJSON_GetObjectItemCaseSensitive((cJSON *)_state_json, "settings");
    bool draw = false;

    switch(event){
        case EV_ENTERED_MENU:
            sel = 0;
            count = wifiScanStart() ? -1 : -2;
            draw = true;
            break;
        case EV_FWD:
        case EV_BWD: {
            const int n = 1 + (count > 0 ? count : 0);
            sel = (sel + (event == EV_FWD ? 1 : n - 1)) % n;
            draw = true;
            break;
        }
        case EV_TIMER_REPEATING_FAST:
            if(count != -1) break;
            count = wifiScanResults(nets, WIFI_LIST_MAX);
            draw = count != -1;
            break;
        case EV_SHORT_PRESS:
            wifiScanStop();
            menuTFTFlushMenuDataRect();
            TH_BROWSER("", 0, 0);
            if(sel == 0 || settings == NULL) return M_SETTINGS_INPUT;   // (_state_data: the SSID's row, as Settings left it)
            set_setting(settings, "ssid", nets[sel - 1].ssid);
            if(!nets[sel - 1].locked){
                set_setting(settings, "passwd", "");
                _state_data = NULL;
                return M_SETTINGS;
            }
            _state_data = (void *)&passwd_pos;
            input_empty = true;
            return M_SETTINGS_INPUT;
        case EV_LONG_PRESS:
            wifiScanStop();
            menuTFTFlushMenuDataRect();
            TH_BROWSER("", 0, 0);
            _state_data = NULL;
            return M_SETTINGS;
        default:
            break;
    }
    if(draw){
        const char *names[WIFI_LIST_MAX + 1] = {"Type the name"};
        EXT_RAM_BSS_ATTR static char text[WIFI_LIST_MAX][64];
        const int n = count > 0 ? count : 0;
        for(int i = 0; i < n; i++){
            const int db = nets[i].rssi;
            snprintf(text[i], sizeof(text[i]), "%.32s  (%s%s)", nets[i].ssid,
                     db >= -60 ? "strong" : db >= -75 ? "good" : "weak", nets[i].locked ? "" : ", open");
            cleanString(text[i]);
            names[i + 1] = text[i];
        }
        menuTFTPrintNameList(count == -1 ? "WiFi: searching..." : count == -2 ? "WiFi: the search failed" :
                             count == 0 ? "WiFi: no networks found" : "WiFi: choose your network", names, n + 1, sel);
        TH_BROWSER(sel ? nets[sel - 1].ssid : names[0], sel, n + 1);
    }
    return 0;
}

// every printable ASCII character: WiFi names and passwords may have any of them
static const char te_ascii[] = " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~";

int settings_input_def_handler(int it_id, int event, void* event_data){
    static int menu_pos = 0, max_len = 32;
    static char input[65];
    char title[40];
    static cJSON *root = NULL, *settings = NULL;

    switch(event){
        case EV_ENTERED_MENU:
            bzero(input, sizeof(input));
            menu_pos = 0;
            settings = NULL;
            //Get settings object from _state_json & menu_pos from _state_data
            if(_state_json != NULL && _state_data != NULL){
                root = (cJSON*) _state_json;
                settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
                menu_pos = *((int*) _state_data);
                if(menu_pos < 0 || menu_pos >= (int)N_SETTINGS_KEYS) menu_pos = 0;
                max_len = settings_max_len[menu_pos];
                cJSON *val = cJSON_GetObjectItemCaseSensitive(settings, settings_keys[menu_pos]);
                // starts from the current value
                if(cJSON_IsString(val) && !input_empty)
                    snprintf(input, sizeof(input), "%.*s", max_len, val->valuestring);
                input_empty = false;
                ESP_LOGI("SETTINGS", "Input for '%s': current length %d, max %d%s", settings_keys[menu_pos],
                         (int)strlen(input), max_len, cJSON_IsString(val) ? "" : " (key missing in CONFIG.JSN)");
            }else ESP_LOGE("SETTINGS", "_state_json is NULL");
            snprintf(title, sizeof(title), "Enter %s:", settings_menus[menu_pos]);
            te_begin(title, te_ascii, input, max_len);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    ESP_LOGI("SETTINGS", "Input for '%s' cancelled, value unchanged", settings_keys[menu_pos]);
                    _state_data = NULL;
                    menuTFTFlushMenuDataRect();
                    return M_SETTINGS;
                case TE_SAVE:
                    if(input[0] == 0){
                        te_message("Empty: type something, or Cancel", 1);
                        break;
                    }
                    ESP_LOGI("SETTINGS", "Accepted new value for '%s' (length %d)%s", settings_keys[menu_pos],
                             (int)strlen(input), settings != NULL ? "" : " but settings object is NULL, NOT stored");
                    if(settings != NULL) set_setting(settings, settings_keys[menu_pos], input);
                    _state_data = NULL;
                    return M_SETTINGS;
                default:
                    break;
            }
            break;
        case EV_LONG_PRESS:
            // back: cancel, the value unchanged (Save saves)
            ESP_LOGI("SETTINGS", "Input for '%s' cancelled, value unchanged", settings_keys[menu_pos]);
            _state_data = NULL;
            menuTFTFlushMenuDataRect();
            return M_SETTINGS;
        default:
            break;
    }

    return 0;
}
