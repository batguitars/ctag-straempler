#include "menu_config.h"
#include "display.h"
#include "ui_events.h"
#include "cv_cal.h"
#include "string.h"
#include "fileio.h"
#include "esp_log.h"
#include <stdio.h>

#include <stdlib.h>
#include <time.h>

// Timezones offered in Settings. Named zones first; "UK GMT/BST" switches to summer time
// automatically (last Sunday of March 01:00 UTC to last Sunday of October 02:00 BST).
// POSIX TZ strings count hours west of UTC, so UTC+1 is "UTC-1".
#define TZ_UTC_FIRST 4          // index of UTC-12; UTC+n is at TZ_UTC_FIRST + 12 + n
static const struct { const char *label; const char *posix; int std_offset; } timezones[] = {
    {"UK GMT/BST", "GMT0BST,M3.5.0/1,M10.5.0",      0},
    {"GMT",        "GMT0",                           0},
    {"BST",        "BST-1",                          1},
    {"CET/CEST",   "CET-1CEST,M3.5.0,M10.5.0/3",     1},
};
static char utc_label[8], utc_posix[8];

int timezoneCount(void){
    return TZ_UTC_FIRST + 25;
}

const char *timezoneLabel(int idx){
    if(idx < 0 || idx >= timezoneCount()) idx = 0;
    if(idx < TZ_UTC_FIRST) return timezones[idx].label;
    int off = idx - TZ_UTC_FIRST - 12;
    if(off == 0) snprintf(utc_label, sizeof(utc_label), "UTC");
    else snprintf(utc_label, sizeof(utc_label), "UTC%+d", off);
    return utc_label;
}

static int timezone_std_offset(int idx){
    if(idx < TZ_UTC_FIRST) return timezones[idx].std_offset;
    return idx - TZ_UTC_FIRST - 12;
}

void applyTimezone(int idx){
    if(idx < 0 || idx >= timezoneCount()) idx = 0;
    const char *posix;
    if(idx < TZ_UTC_FIRST){
        posix = timezones[idx].posix;
    }else{
        snprintf(utc_posix, sizeof(utc_posix), "UTC%+d", -(idx - TZ_UTC_FIRST - 12));
        posix = utc_posix;
    }
    setenv("TZ", posix, 1);
    tzset();
    ESP_LOGI("MENU", "Timezone %s (TZ=%s)", timezoneLabel(idx), posix);
}

int initTimezone(void){
    int idx = TZ_UTC_FIRST + 12;    // UTC
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    cJSON *tz = cJSON_GetObjectItemCaseSensitive(settings, "timezone");
    cJSON *shift = cJSON_GetObjectItemCaseSensitive(settings, "tz_shift");
    int found = 0;
    if(cJSON_IsString(tz)){
        for(int i = 0; i < timezoneCount(); i++){
            if(strcmp(tz->valuestring, timezoneLabel(i)) == 0){ idx = i; found = 1; break; }
        }
    }
    // older configs only have tz_shift, an offset added to UTC
    if(!found && cJSON_IsNumber(shift) && abs(shift->valueint) <= 12)
        idx = TZ_UTC_FIRST + 12 + shift->valueint;
    if(root == NULL) ESP_LOGE("MENU", "Error loading timezone from config");
    cJSON_Delete(root);
    applyTimezone(idx);
    return idx;
}

// Screensaver timeouts offered in Settings, in minutes (0: off); stored in CONFIG.JSN as
// settings.screensaver. Without it in the file: SCREENSAVER_DEFAULT.
static const int screensaver_minutes[] = {0, 1, 2, 5, 10, 15, 30, 60};
#define SCREENSAVER_DEFAULT 4   // 10 min

int screensaverOptionCount(void){
    return sizeof(screensaver_minutes) / sizeof(screensaver_minutes[0]);
}

const char *screensaverLabel(int idx){
    static const char *const labels[] = {"Off", "1 min", "2 min", "5 min", "10 min", "15 min", "30 min", "60 min"};
    _Static_assert(sizeof(labels) / sizeof(labels[0]) == sizeof(screensaver_minutes) / sizeof(screensaver_minutes[0]),
                   "a label for every screensaver timeout");
    if(idx < 0 || idx >= screensaverOptionCount()) idx = SCREENSAVER_DEFAULT;
    return labels[idx];
}

void applyScreensaver(int idx){
    if(idx < 0 || idx >= screensaverOptionCount()) idx = SCREENSAVER_DEFAULT;
    screensaverSetTimeout(screensaver_minutes[idx]);
    ESP_LOGI("MENU", "Screensaver %s", screensaverLabel(idx));
}

int initScreensaver(void){
    int idx = SCREENSAVER_DEFAULT;
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    cJSON *ss = cJSON_GetObjectItemCaseSensitive(settings, "screensaver");
    if(cJSON_IsNumber(ss)){
        for(int i = 0; i < screensaverOptionCount(); i++){
            if(screensaver_minutes[i] == ss->valueint){ idx = i; break; }
        }
    }
    cJSON_Delete(root);
    applyScreensaver(idx);
    return idx;
}

void storeScreensaver(cJSON *settings, int idx){
    if(settings == NULL) return;
    if(idx < 0 || idx >= screensaverOptionCount()) idx = SCREENSAVER_DEFAULT;
    cJSON *minutes = cJSON_CreateNumber(screensaver_minutes[idx]);
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "screensaver", minutes))
        cJSON_AddItemToObject(settings, "screensaver", minutes);
}

// How long a long press takes, as offered in Settings, in ms; stored in CONFIG.JSN as
// settings.long_press. Without it in the file, or another value: UI_LONG_PRESS_MS.
static const int long_press_times[] = {250, 300, UI_LONG_PRESS_MS, 500, 600, 800, 1000};
#define LONG_PRESS_DEFAULT 2
static volatile int long_press_ms = UI_LONG_PRESS_MS;

int longPressMs(void){ return long_press_ms; }

int longPressOptionCount(void){
    return sizeof(long_press_times) / sizeof(long_press_times[0]);
}

const char *longPressLabel(int idx){
    static const char *const labels[] = {"0.25 s", "0.3 s", "0.4 s", "0.5 s", "0.6 s", "0.8 s", "1 s"};
    _Static_assert(sizeof(labels) / sizeof(labels[0]) == sizeof(long_press_times) / sizeof(long_press_times[0]),
                   "a label for every long press time");
    if(idx < 0 || idx >= longPressOptionCount()) idx = LONG_PRESS_DEFAULT;
    return labels[idx];
}

void applyLongPress(int idx){
    if(idx < 0 || idx >= longPressOptionCount()) idx = LONG_PRESS_DEFAULT;
    long_press_ms = long_press_times[idx];
}

int initLongPress(void){
    int idx = LONG_PRESS_DEFAULT;
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "long_press");
    for(int i = 0; cJSON_IsNumber(v) && i < longPressOptionCount(); i++)
        if(long_press_times[i] == v->valueint) idx = i;
    cJSON_Delete(root);
    applyLongPress(idx);
    return idx;
}

void storeLongPress(cJSON *settings, int idx){
    if(settings == NULL) return;
    if(idx < 0 || idx >= longPressOptionCount()) idx = LONG_PRESS_DEFAULT;
    cJSON *ms = cJSON_CreateNumber(long_press_times[idx]);
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "long_press", ms))
        cJSON_AddItemToObject(settings, "long_press", ms);
}

// Settings > Swap CV 6/7, for Antumbra's version of the module (settings.swap_cv67 in
// CONFIG.JSN, off when missing)
bool initSwapCV67(void){
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    bool on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "swap_cv67"));
    cJSON_Delete(root);
    audioCVSwap67(on);
    return on;
}

void storeSwapCV67(cJSON *settings, bool on){
    if(settings == NULL) return;
    cJSON *v = cJSON_CreateBool(on);
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "swap_cv67", v))
        cJSON_AddItemToObject(settings, "swap_cv67", v);
}

// Play > Tempo > Pulses a Beat: settings.clock_pulses in CONFIG.JSN (the clock's jack is in the CV Matrix)
void initLink(bool *on, char *from, size_t size, int *delay){
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    const cJSON *l = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "link");
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(l, "from"), *d = cJSON_GetObjectItemCaseSensitive(l, "delay");
    *on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(l, "on"));
    snprintf(from, size, "%s", cJSON_IsString(f) ? f->valuestring : "");
    *delay = cJSON_IsNumber(d) ? d->valueint : -1;
    cJSON_Delete(root);
}

bool storeLink(bool on, const char *from, int delay){
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    cJSON_DeleteItemFromObjectCaseSensitive(settings, "link");
    cJSON *l = settings != NULL ? cJSON_AddObjectToObject(settings, "link") : NULL;
    if(l != NULL){
        cJSON_AddBoolToObject(l, "on", on);
        cJSON_AddStringToObject(l, "from", from);
        cJSON_AddNumberToObject(l, "delay", delay);
    }
    const bool ok = l != NULL && writeJSONObject("/sdcard/CONFIG.JSN", root);
    cJSON_Delete(root);
    return ok;
}

void initClock(int *pulses){
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "clock_pulses");
    *pulses = cJSON_IsNumber(p) && (p->valueint == 1 || p->valueint == 2 || p->valueint == 24) ? p->valueint : 4;
    cJSON_Delete(root);
}

bool storeClock(int pulses){                // false: not saved
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    cJSON_DeleteItemFromObjectCaseSensitive(settings, "clock_cv");      // (its place for a day)
    cJSON_DeleteItemFromObjectCaseSensitive(settings, "clock_pulses");
    if(settings != NULL) cJSON_AddNumberToObject(settings, "clock_pulses", pulses);
    const bool ok = settings != NULL && writeJSONObject("/sdcard/CONFIG.JSN", root);
    cJSON_Delete(root);
    return ok;
}

// Settings > Preview (settings.preview in CONFIG.JSN, off when missing)
bool initPreview(void){
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    bool on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "preview"));
    cJSON_Delete(root);
    return on;
}

void storePreview(cJSON *settings, bool on){
    if(settings == NULL) return;
    cJSON *v = cJSON_CreateBool(on);
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "preview", v))
        cJSON_AddItemToObject(settings, "preview", v);
}

// Settings > Voice Start (settings.voice_start in CONFIG.JSN): what no envelope closes sounds by itself, or
// waits for a trigger (false)
bool initVoiceStart(void){
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    const bool on = !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "voice_start"));
    cJSON_Delete(root);
    return on;
}

void storeVoiceStart(cJSON *settings, bool on){
    if(settings == NULL) return;
    cJSON *v = cJSON_CreateBool(on);
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "voice_start", v))
        cJSON_AddItemToObject(settings, "voice_start", v);
}

void storeTimezone(cJSON *settings, int idx){
    if(settings == NULL) return;
    // tz_shift is still written: validateConfig() requires it
    cJSON *shift = cJSON_CreateNumber(timezone_std_offset(idx));
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "tz_shift", shift))
        cJSON_AddItemToObject(settings, "tz_shift", shift);
    cJSON *label = cJSON_CreateString(timezoneLabel(idx));
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "timezone", label))
        cJSON_AddItemToObject(settings, "timezone", label);
}

// returns 1 if ssid or passwd in curSettings differ from what is stored in CONFIG.JSN
int wifiSettingsChanged(cJSON* curSettings){
    const char *keys[] = {"ssid", "passwd"};
    int changed = 0;
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    for(int i = 0; i < 2 && !changed; i++){
        cJSON *stored = cJSON_GetObjectItemCaseSensitive(settings, keys[i]);
        cJSON *current = cJSON_GetObjectItemCaseSensitive(curSettings, keys[i]);
        const char *a = cJSON_IsString(stored) ? stored->valuestring : "";
        const char *b = cJSON_IsString(current) ? current->valuestring : "";
        if(strcmp(a, b) != 0) changed = 1;
    }
    cJSON_Delete(root);
    return changed;
}

bool savePresetConfig(const char* preset, const char* bank){       // false: not saved
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    bool ok = settings != NULL;
    if(ok){
        cJSON_ReplaceItemInObjectCaseSensitive(settings, "preset", cJSON_CreateString(preset));
        cJSON_ReplaceItemInObjectCaseSensitive(settings, "bank", cJSON_CreateString(bank));
        ok = writeJSONObject("/sdcard/CONFIG.JSN", root);
    }
    cJSON_Delete(root);
    return ok;
}

void loadPresetConfig(char* presetName, size_t presetNameSz, char* bankName, size_t bankNameSz){
    cJSON *cfgRoot = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(cfgRoot, "settings");
    if(settings != NULL){
        cJSON *preset = cJSON_GetObjectItemCaseSensitive(settings, "preset");
        cJSON *bank = cJSON_GetObjectItemCaseSensitive(settings, "bank");
        if(cJSON_IsString(preset)) snprintf(presetName, presetNameSz, "%s", preset->valuestring);
        if(cJSON_IsString(bank)) snprintf(bankName, bankNameSz, "%s", bank->valuestring);
    }
    cJSON_Delete(cfgRoot);
}


static bool config_complete(const cJSON *root){
    const cJSON *slots = cJSON_GetObjectItem(root, "slots");
    if(!cJSON_IsArray(slots)) return false;
    for(int i = 0; i < 2; i++){
        const cJSON *slot = cJSON_GetArrayItem(slots, i);
        if(!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(slot, "name")) ||
           !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(slot, "file"))) return false;
    }
    const cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    static const char *const strings[] = {"ssid", "passwd", "apikey", "preset", "bank"};
    for(size_t i = 0; i < sizeof(strings) / sizeof(strings[0]); i++)
        if(!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(settings, strings[i]))) return false;
    return cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(settings, "tz_shift"));
}

// 1: CONFIG.JSN has all it needs, else -1
int validateConfig(){
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    const bool ok = config_complete(root);
    cJSON_Delete(root);
    return ok ? 1 : -1;
}
// Record settings. Max length: one of these (s); threshold: -60..-6 dBFS in 6 dB steps.
static const int rec_max_lengths[] = {5, 10, 20, 30, 60, 120, 180, 300};
static const char *const rec_start_keys[] = {"press", "gate0", "gate1", "threshold", "play"};

int recordMaxLengthCount(void){
    return sizeof(rec_max_lengths) / sizeof(rec_max_lengths[0]);
}

int recordMaxLength(int idx){
    if(idx < 0) idx = 0;
    if(idx >= recordMaxLengthCount()) idx = recordMaxLengthCount() - 1;
    return rec_max_lengths[idx];
}

int recordMaxLengthIndex(int seconds){
    int best = 0;
    for(int i = 0; i < recordMaxLengthCount(); i++)
        if(abs(rec_max_lengths[i] - seconds) < abs(rec_max_lengths[best] - seconds)) best = i;
    return best;
}

void initRecordSettings(rec_cfg_t *cfg){
    cfg->source = REC_SRC_INPUT;
    cfg->start = REC_START_PRESS;
    cfg->threshold_db = -30;
    cfg->mono = false;
    cfg->max_s = 60;
    cfg->monitor = false;
    cfg->then_slot = 0;
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(root, "settings");
    cJSON *rec = cJSON_GetObjectItemCaseSensitive(settings, "record");
    if(cJSON_IsObject(rec)){
        cJSON *v = cJSON_GetObjectItemCaseSensitive(rec, "source");
        if(cJSON_IsString(v))
            for(int i = 0; i < REC_SRC_COUNT; i++)
                if(strcmp(v->valuestring, recorder_source_name((rec_source_t)i)) == 0) cfg->source = (rec_source_t)i;
        v = cJSON_GetObjectItemCaseSensitive(rec, "start");
        if(cJSON_IsString(v)){
            for(int i = 0; i < REC_START_COUNT; i++)
                if(strcmp(v->valuestring, rec_start_keys[i]) == 0) cfg->start = (rec_start_t)i;
        }
        v = cJSON_GetObjectItemCaseSensitive(rec, "threshold_db");
        if(cJSON_IsNumber(v) && v->valueint >= -60 && v->valueint <= -6) cfg->threshold_db = v->valueint / 6 * 6;
        v = cJSON_GetObjectItemCaseSensitive(rec, "mono");
        if(cJSON_IsBool(v)) cfg->mono = cJSON_IsTrue(v);
        v = cJSON_GetObjectItemCaseSensitive(rec, "max_s");
        if(cJSON_IsNumber(v)) cfg->max_s = recordMaxLength(recordMaxLengthIndex(v->valueint));
        v = cJSON_GetObjectItemCaseSensitive(rec, "monitor");
        if(cJSON_IsBool(v)) cfg->monitor = cJSON_IsTrue(v);
        v = cJSON_GetObjectItemCaseSensitive(rec, "then_slot");
        if(cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint <= 2) cfg->then_slot = v->valueint;
    }
    cJSON_Delete(root);
}

void storeRecordSettings(cJSON *settings, const rec_cfg_t *cfg){
    if(settings == NULL) return;
    cJSON *rec = cJSON_CreateObject();
    cJSON_AddStringToObject(rec, "source", recorder_source_name(cfg->source));
    cJSON_AddStringToObject(rec, "start", rec_start_keys[(unsigned)cfg->start < REC_START_COUNT ? cfg->start : 0]);
    cJSON_AddNumberToObject(rec, "threshold_db", cfg->threshold_db);
    cJSON_AddBoolToObject(rec, "mono", cfg->mono);
    cJSON_AddNumberToObject(rec, "max_s", cfg->max_s);
    cJSON_AddBoolToObject(rec, "monitor", cfg->monitor);
    cJSON_AddNumberToObject(rec, "then_slot", cfg->then_slot);
    if(!cJSON_ReplaceItemInObjectCaseSensitive(settings, "record", rec))
        cJSON_AddItemToObject(settings, "record", rec);
}
