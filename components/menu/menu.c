#include <time.h>
#include <sys/time.h>
#include <unistd.h>
#include <string.h>
#include "esp_attr.h"
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "menu.h"
#include "vfilter.h"
#include "distortion.h"
#include "tft.h"
#include "freesound.h"
#include "list.h"
#include "mp3.h"
#include "menusys.h"
#include "fileio.h"
#include "storage.h"
#include "ui_events.h"
#include "esp_log.h"
#include "audio.h"
#include "menutft.h"
#include "menu_playview.h"
#include "tempo.h"
#include "menu_utils.h"
#include "menu_types.h"
#include "audio_luts.h"
#include "menu_items.h"
#include "macro_osc.h"
#include "worm.h"
#include "menutft_utils.h"
#include "gpio.h"
#include "audio.h"
#include "preset.h"
#include "wifi.h"
#include "esp_wifi.h"
#include "testharness.h"
#include "timer_utils.h"
#include "rest-api.h"
#include "cv_cal.h"
#include "string_tools.h"
#include "menu_config.h"
#include "recorder.h"
#include "textentry.h"
#include "wave.h"
#include "menu_cvcal.h"
#include "preview.h"
#include "mp3.h"
#include "esp_timer.h"
#include "game.h"
#include "menu_tape.h"
#include "tape_deck.h"
#include <stdlib.h>

#define N_MAIN_MENUS 6

// CONFIG.JSN as an open menu holds it (Settings) to write it back
// later, or NULL: a change made meanwhile must go in here too, or it would be undone
static cJSON *cfg_open = NULL;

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


// slot (0, 1) = sound in an open CONFIG.JSN; false if it has no such slot
static bool slot_put(cJSON *cfg, int slot, bool fs, const char *id){
    char file[96];
    cJSON *s = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cfg, "slots"), slot);
    if(s == NULL) return false;
    snprintf(file, sizeof(file), fs ? "/RAW/%s.RAW" : "/USR/%s.RAW", id);
    cJSON_DeleteItemFromObjectCaseSensitive(s, "name");
    cJSON_DeleteItemFromObjectCaseSensitive(s, "file");
    cJSON_AddStringToObject(s, "name", id);
    cJSON_AddStringToObject(s, "file", file);
    return true;
}

// The voices' sounds by a number made from their files' names (0: none known): the ones in the
// slots now, and the ones of the preset in use (for its *)
static uint32_t slot_sound[2], saved_sound[2];

static uint32_t hash_more(uint32_t h, const void *p, size_t n){     // FNV-1a
    for(const uint8_t *b = p; n--; b++) h = (h ^ *b) * 16777619u;
    return h;
}

static uint32_t sound_hash(const char *file){       // (the card's names have no case)
    uint32_t h = 2166136261u;
    for(; *file; file++){
        const uint8_t c = *file >= 'a' && *file <= 'z' ? *file - 32 : *file;
        h = hash_more(h, &c, 1);
    }
    return h ? h : 1;
}

static void slot_sounds_read(const cJSON *cfg){
    for(int i = 0; i < 2; i++){
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cfg, "slots"), i), "file");
        slot_sound[i] = cJSON_IsString(f) ? sound_hash(f->valuestring) : 0;
    }
}

// the same on the card; false if it did not get there
static bool slot_store(int slot, bool fs, const char *id){
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    bool ok = slot_put(cfg, slot, fs, id);
    if(ok){
        char *text = cJSON_Print(cfg);
        ok = text != NULL && writeJSONFile("/sdcard/CONFIG.JSN", text);
        free(text);
    }
    if(ok) slot_sounds_read(cfg);
    cJSON_Delete(cfg);
    if(ok && cfg_open != NULL) slot_put(cfg_open, slot, fs, id);
    return ok;
}

// a slot set from the web page whose sound is being decoded
static set_slot_t web_slot;
static bool web_decoding = false;

static param_data_t data [2]; //data that gets displayed
EXT_RAM_BSS_ATTR static worm_extras_t worm_extras[2];   // the WORM's text and values (their number is in data)
static effect_data_t effectData;
static bool pbs_state_v0, pbs_state_v1;
static matrix_ui_row_t matrix[MTX_ROWS];
static QueueHandle_t m_event_queue = NULL;
// bank names are entered with up to 8 characters, preset names with up to 12 (see the
// *_new_def_handler input menus); names read from the SD card are truncated to fit
#define BANK_NAME_SZ   16
#define PRESET_NAME_SZ 13
static char current_bank[BANK_NAME_SZ] =  {"DEFAULT"};
static char current_preset_name[PRESET_NAME_SZ] = {"Init"};
// the settings as last loaded or saved: while they differ, the preset's name carries a *
EXT_RAM_BSS_ATTR static struct { param_data_t data[2]; effect_data_t effects; matrix_ui_row_t matrix[MTX_ROWS]; } saved_settings;

#define MATRIX_EVENT_WAIT pdMS_TO_TICKS(100)

// a matrix row to the audio task; all of them
static void send_matrix_row(int row){
    const matrix_event_t ev = {.row = row, .set = matrix[row]};
    xQueueSend(m_event_queue, &ev, MATRIX_EVENT_WAIT);
}

static void send_matrix(void){ for(int i = 2; i < MTX_ROWS; i++) send_matrix_row(i); }      // (0 and 1: only for show)

static void matrix_clear(void){
    memset(matrix, 0, sizeof(matrix));
    for(int i = 0; i < MTX_SOURCES; i++) matrix[i].src = i;
    matrix[0].dst = MTX_V0_PITCH;
    matrix[1].dst = MTX_V1_PITCH;
}

static void settings_saved(void){
    memcpy(saved_settings.data, data, sizeof(data));
    memcpy(&saved_settings.effects, &effectData, sizeof(effectData));
    memcpy(saved_settings.matrix, matrix, sizeof(matrix));
    memcpy(saved_sound, slot_sound, sizeof(saved_sound));
}

// a number for all that a preset holds, as it is now
static uint32_t settings_hash(void){
    uint32_t h = hash_more(2166136261u, data, sizeof(data));
    h = hash_more(h, &effectData, sizeof(effectData));
    h = hash_more(h, matrix, sizeof(matrix));
    return hash_more(h, slot_sound, sizeof(slot_sound));
}
static uint32_t reset_hash;     // right after a Reset: nothing to lose, Load does not ask

int menuPresetUnsaved(void){
    return memcmp(saved_sound, slot_sound, sizeof(slot_sound)) != 0 ||
           memcmp(saved_settings.data, data, sizeof(data)) != 0 ||
           memcmp(&saved_settings.effects, &effectData, sizeof(effectData)) != 0 ||
           memcmp(saved_settings.matrix, matrix, sizeof(matrix)) != 0;
}

const char *menuPresetName(void){ return current_preset_name; }
const param_data_t *menuVoiceSettings(int vid){ return &data[vid ? 1 : 0]; }
const matrix_ui_row_t *menuMatrix(void){ return matrix; }

static void print_current_preset(void){
    char s[PRESET_NAME_SZ + 2];
    snprintf(s, sizeof(s), "%s%s", current_preset_name, menuPresetUnsaved() ? "*" : "");
    menuTFTPrintCurrentPresetSettings("Current preset: ", s);
}
static int current_fb_pos = 0;
static int tz_index = 0;   // see timezoneLabel()
static int ss_index = 0;   // see screensaverLabel()
static int lp_index = 0;   // see longPressLabel()
static bool preview_on;    // Settings > Preview
static bool voice_start = true;     // Settings > Voice Start
static bool swap_cv67;     // Settings > Swap CV 6/7
static menu_fb_state_t fb_state;

menusys_t *_ms = NULL;
static QueueHandle_t v0_queue = NULL;
static QueueHandle_t v1_queue = NULL;
static QueueHandle_t eff_queue = NULL;
static QueueHandle_t playbackspeed_state_queue_v0 = NULL;
static QueueHandle_t playbackspeed_state_queue_v1 = NULL;
static QueueHandle_t mode_queue_v0 = NULL;
static QueueHandle_t mode_queue_v1 = NULL;
static QueueHandle_t ui_ev_queue = NULL;
static voice_play_state_t play_state_v0 = SINGLE, play_state_v1 = SINGLE;

// data which needs to be passed from one menu state to another
// should be only used to pass data between defined state transitions
void *_state_data = NULL;
// The voices', effects' and play states' queues hold one message, a full snapshot: the menus
// overwrite it (xQueueOverwrite), so the screen never waits on the audio task. (It waited
// without a limit: with the audio stalled, the next setting froze the screen.) The matrix's
// queue is waited on for at most MATRIX_EVENT_WAIT.

void *_state_voice = NULL;
void *_state_json = NULL;
void *_fb_state = NULL;

// handler has format caller_id, caller_name, caller_item data, event, event data
static int about_page;           // More > About: 0 the module, 1 the system, 2 the web page's QR code
// the Sample tab without WiFi: its message stays until this time (esp_timer us), 0: none
static int64_t browse_nowifi_until;

static void recordThen(void);

static bool main_shown;
static bool tape_told;           // the play screen says that the triggers are the tape's
static void print_play_preset(void){
    tape_told = menuTapeHasTriggers();
    menuTFTPrintPlayPreset(current_preset_name, menuPresetUnsaved(), tape_told);
}

static int timer_handler(int it_id, int event, void* event_data){
    if (it_id != M_GAME) menuTFTPrintTime();
    recordThen();
    menuTapeTick();
    if (it_id == M_MAIN && main_shown && menuTapeHasTriggers() != tape_told) print_play_preset();
    if (it_id == M_BROWSE && browse_nowifi_until && esp_timer_get_time() >= browse_nowifi_until) {
        browse_nowifi_until = 0;        // the No WiFi message has been read: back to the main menu
        menuTFTFlushMenuDataRect();
        return M_MAIN;
    }
    if (it_id == M_ABOUT) menuTFTPrintAbout(about_page, false);   // uptime, memory, signal
    return 0; // remain in current menu
}

static int main_tab = 0;        // the main menu's selected tab (it stays between visits)
static bool main_shown;         // menuShowMain has run: the boot logo is gone
int menuMainTab(void){ return main_tab; }

// a page keeps its cursor row while the menus stay in one main tab (Voice 1 and 2 and their
// pages share theirs, for comparing a setting); back at the main menu they start at the top
static unsigned place_gen = 1;

static bool place_forgotten(unsigned *seen){
    const bool f = *seen != place_gen;
    *seen = place_gen;
    return f;
}

static int main_menu_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_PLAY, M_BROWSE, M_RECORD, M_TAPE, M_PRESET, M_MORE};
    const int states = sizeof(menu_states)/sizeof(int);

    switch(event){
        case EV_ENTERED_MENU:
            place_gen++;                            // the pages start at their top again
            if(!main_shown) break;                  // initMenu: the boot logo stays (menuShowMain)
            menuTFTSelectMainMenu(main_tab, 0);
            menuTFTPrintCurrentSettings(data);      // the waveforms with the playheads
            print_play_preset();
            playViewRefresh();                      // a slot may have changed
            break;
        case EV_WAVE_READY:
            if(!main_shown) break;
            menuTFTUpdateSampleLabel((int)(intptr_t)event_data, &data[(int)(intptr_t)event_data]);
            playViewDraw((int)(intptr_t)event_data);
            break;
        case EV_FWD:
            main_tab++;
            if(main_tab >= states) main_tab = 0;
            menuTFTSelectMainMenu(main_tab, 0);
            break;
        case EV_BWD:
            main_tab--;
            if(main_tab < 0) main_tab = states - 1;
            menuTFTSelectMainMenu(main_tab, 0);
            break;
        case EV_SHORT_PRESS:
            menuTFTSelectMainMenu(main_tab, 1);
            return menu_states[main_tab];
            break;
        case EV_LONG_PRESS:
            if(main_shown) return M_LIVE;
            break;
        case EV_UPDATE_V0_POS:
            menuTFTUpdatePlayState(0, (int) event_data);
            break;
        case EV_UPDATE_V1_POS:
            menuTFTUpdatePlayState(1, (int) event_data);
            break;
        case EV_SCOPE_READY:
            menuTFTUpdateMacroModel((int)(intptr_t)event_data);
            playViewScope((int)(intptr_t)event_data, 1);    // a Macro Osc voice's live waveform
            break;
        default:
            break;
    }
    
    return 0; // remain in current menu
}

// ---- Record ----
// Rows: Record (press: start/arm, or stop/cancel), Source, Start, Threshold, Format, Max
// length; below them a level meter of the source and a status line. Long press leaves (a
// recording goes on; the top bar shows it). Settings are saved to CONFIG.JSN on leaving.
static rec_cfg_t rec_cfg;
static const char *const rec_start_labels[] = {"Press", "Gate 1", "Gate 2", "Threshold", "Play"};
static const char *const rec_source_labels[] = {"Input", "Output", "Voice 1", "Voice 2", "Voice 1 raw", "Voice 2 raw"};
static const char *const rec_then_labels[] = {"Nothing", "Voice 1", "Voice 2"};
enum { REC_ROW_RECORD, REC_ROW_SOURCE, REC_ROW_START, REC_ROW_THRESHOLD, REC_ROW_FORMAT, REC_ROW_MAXLEN, REC_ROW_THEN,
       REC_ROW_MONITOR, REC_ROW_EDIT };

static void recordPrintValue(int row){
    char buf[24];
    rec_status_t st;
    switch(row){
        case REC_ROW_RECORD:
            recorder_get_status(&st);
            snprintf(buf, sizeof(buf), "%s",
                     st.state == REC_ARMED ? "Press: cancel" :
                     st.state == REC_RECORDING ? "Press: stop" :
                     st.state == REC_SAVING ? "Saving" :
                     rec_cfg.start == REC_START_PRESS ? "Press: start" :
                     rec_cfg.start == REC_START_PLAY ? "Press: play" : "Press: arm");
            break;
        case REC_ROW_SOURCE:    snprintf(buf, sizeof(buf), "%s", rec_source_labels[rec_cfg.source % REC_SRC_COUNT]); break;
        case REC_ROW_START:     snprintf(buf, sizeof(buf), "%s", rec_start_labels[rec_cfg.start % REC_START_COUNT]); break;
        case REC_ROW_THEN:      snprintf(buf, sizeof(buf), "%s", rec_then_labels[rec_cfg.then_slot % 3]); break;
        case REC_ROW_THRESHOLD: snprintf(buf, sizeof(buf), "%d dB", rec_cfg.threshold_db); break;
        case REC_ROW_FORMAT:    snprintf(buf, sizeof(buf), "%s", rec_cfg.mono ? "Mono" : "Stereo"); break;
        case REC_ROW_MAXLEN:    snprintf(buf, sizeof(buf), "%d s", rec_cfg.max_s); break;
        case REC_ROW_MONITOR:   snprintf(buf, sizeof(buf), "%s", !rec_cfg.monitor ? "Off" :
                                         rec_cfg.source == REC_SRC_INPUT ? "On" : "On (Input only)"); break;
        case REC_ROW_EDIT:      snprintf(buf, sizeof(buf), "Press: open"); break;
        default: return;
    }
    menuTFTPrintSettingValue(record_menus, &n_record_menus, record_menus[row], buf);
}

// Threshold has an effect only with Start: Threshold, Monitor only with Source: Input
static void recordDim(void){
    menuTFTSetDimRows(record_menus, (rec_cfg.start == REC_START_THRESHOLD ? 0 : 1u << REC_ROW_THRESHOLD) |
                                    (rec_cfg.source == REC_SRC_INPUT ? 0 : 1u << REC_ROW_MONITOR));
}

static void recordChangeValue(int row, int dir){
    switch(row){
        case REC_ROW_SOURCE:
            rec_cfg.source = (rec_source_t)((rec_cfg.source + REC_SRC_COUNT + dir) % REC_SRC_COUNT);
            recorder_set_monitor(true, rec_cfg.source);
            recordDim();
            menuTFTPrintRowLabel(record_menus, REC_ROW_MONITOR);
            recordPrintValue(REC_ROW_MONITOR);
            break;
        case REC_ROW_THEN:
            rec_cfg.then_slot = (rec_cfg.then_slot + 3 + dir) % 3;
            break;
        case REC_ROW_MONITOR:
            rec_cfg.monitor = !rec_cfg.monitor;
            recorder_set_listen(rec_cfg.monitor);
            break;
        case REC_ROW_START:
            rec_cfg.start = (rec_start_t)((rec_cfg.start + REC_START_COUNT + dir) % REC_START_COUNT);
            recordPrintValue(REC_ROW_RECORD);
            recordDim();
            menuTFTPrintRowLabel(record_menus, REC_ROW_THRESHOLD);
            recordPrintValue(REC_ROW_THRESHOLD);
            break;
        case REC_ROW_THRESHOLD:
            rec_cfg.threshold_db += 6 * dir;
            if(rec_cfg.threshold_db < -60) rec_cfg.threshold_db = -60;
            if(rec_cfg.threshold_db > -6) rec_cfg.threshold_db = -6;
            break;
        case REC_ROW_FORMAT:
            rec_cfg.mono = !rec_cfg.mono;
            break;
        case REC_ROW_MAXLEN: {
            int i = recordMaxLengthIndex(rec_cfg.max_s) + dir;
            if(i >= 0 && i < recordMaxLengthCount()) rec_cfg.max_s = recordMaxLength(i);
            break;
        }
        default:
            return;
    }
    recordPrintValue(row);
}

const rec_cfg_t *menuRecordSettings(void){ return &rec_cfg; }
const effect_data_t *menuEffectSettings(void){ return &effectData; }

static void slot_changed(void);
static int rec_then_done;   // the slot (1, 2) the last recording went into, 0: none

// Rec > Then: a finished recording goes into that slot (once; from the 1 s timer, on any page)
static void recordThen(void){
    static char handled[16];
    rec_status_t st;
    recorder_get_status(&st);
    if(st.state != REC_DONE){
        if(st.state == REC_RECORDING || st.state == REC_ARMED) rec_then_done = 0;
        if(st.state == REC_IDLE) handled[0] = 0;
        return;
    }
    if(strcmp(handled, st.name) == 0) return;
    snprintf(handled, sizeof(handled), "%s", st.name);
    if(rec_cfg.then_slot < 1 || rec_cfg.then_slot > 2) return;
    if(slot_store(rec_cfg.then_slot - 1, false, st.name)){
        rec_then_done = rec_cfg.then_slot;
        slot_changed();
        ESP_LOGI("REC", "%s is now in slot %d", st.name, rec_cfg.then_slot);
    }else ESP_LOGE("REC", "%s could not go into slot %d: the card was not written", st.name, rec_cfg.then_slot);
}

// the status line; redrawn only when its text changes
static void recordPrintStatus(int force){
    static char last[48];
    char buf[48];
    rec_status_t st;
    recorder_get_status(&st);
    int error = 0;
    switch(st.state){
        case REC_ARMED:
            if(rec_cfg.start == REC_START_THRESHOLD) snprintf(buf, sizeof(buf), "Waiting for %d dB", rec_cfg.threshold_db);
            else snprintf(buf, sizeof(buf), "Waiting for %s", rec_start_labels[rec_cfg.start % REC_START_COUNT]);
            break;
        case REC_RECORDING:
            snprintf(buf, sizeof(buf), "Recording %.1f of %lu s", st.frames / (float)REC_SAMPLE_RATE,
                     (unsigned long)(st.max_frames / REC_SAMPLE_RATE));
            break;
        case REC_SAVING:
            snprintf(buf, sizeof(buf), "Saving...");
            break;
        case REC_DONE:
            snprintf(buf, sizeof(buf), "Saved %s, %.1f s%s%s", st.name, st.frames / (float)REC_SAMPLE_RATE,
                     st.cut_short ? " (cut)" : "", rec_then_done ? (rec_then_done == 1 ? ", in slot 1" : ", in slot 2") : "");
            error = st.cut_short;
            break;
        case REC_ERROR:
            snprintf(buf, sizeof(buf), "%s", st.error ? st.error : "error");
            error = 1;
            break;
        default:
            snprintf(buf, sizeof(buf), "Ready");
            break;
    }
    if(!force && strcmp(buf, last) == 0) return;
    snprintf(last, sizeof(last), "%s", buf);
    menuTFTPrintRecordStatus(n_record_menus, buf, error);
}

static int rec_dirty = 0;    // Rec settings changed since they were saved

static void recordSaveSettings(void){
    if(!rec_dirty) return;
    cJSON *cfgData = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *settings = cJSON_GetObjectItemCaseSensitive(cfgData, "settings");
    if(settings){
        storeRecordSettings(settings, &rec_cfg);
        if(writeJSONObject("/sdcard/CONFIG.JSN", cfgData)) rec_dirty = 0;      // (else again the next time)
    }
    cJSON_Delete(cfgData);
}


static int record_def_handler(int it_id, int event, void* event_data){
    static int menu_pos = 0, selected = 0, loaded = 0;
    static rec_state_t shown_state = REC_IDLE;
    rec_status_t st;
    float pl, pr;

    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            if(!loaded){
                initRecordSettings(&rec_cfg);
                loaded = 1;
            }
            recordDim();
            menuTFTPrintMenu(record_menus, &n_record_menus);
            menuTFTSelectMenuItem(&menu_pos, selected, record_menus, &n_record_menus);
            for(int i = 0; i < n_record_menus; i++) recordPrintValue(i);
            recorder_set_monitor(true, rec_cfg.source);
            recorder_set_listen(rec_cfg.monitor);
            recorder_get_peaks(&pl, &pr);
            menuTFTPrintRecordMeter(n_record_menus, pl, pr, 1);
            recordPrintStatus(1);
            recorder_get_status(&st);
            shown_state = st.state;
            break;
        case EV_FWD:
        case EV_BWD:
            if(!selected){
                menu_pos += event == EV_FWD ? 1 : -1;
                if(menu_pos >= n_record_menus) menu_pos = 0;
                if(menu_pos < 0) menu_pos = n_record_menus - 1;
                menuTFTSelectMenuItem(&menu_pos, selected, record_menus, &n_record_menus);
            }else{
                recordChangeValue(menu_pos, event == EV_FWD ? 1 : -1);
                rec_dirty = 1;
            }
            break;
        case EV_SHORT_PRESS:
            if(menu_pos == REC_ROW_RECORD){
                recorder_get_status(&st);
                if(st.state == REC_ARMED || st.state == REC_RECORDING) recorder_stop();
                else if(st.state != REC_SAVING && recorder_arm(&rec_cfg) != 0) ESP_LOGE("MENU", "Recorder not available");
                recordPrintValue(REC_ROW_RECORD);
                recordPrintStatus(0);
            }else if(menu_pos == REC_ROW_EDIT){
                recorder_set_monitor(false, rec_cfg.source);
                recorder_set_listen(false);
                recordSaveSettings();
                return M_REC_FILES;
            }else{
                selected = !selected;
                menuTFTSelectMenuItem(&menu_pos, selected, record_menus, &n_record_menus);
            }
            break;
        case EV_TIMER_REPEATING_FAST:
            recorder_get_peaks(&pl, &pr);
            menuTFTPrintRecordMeter(n_record_menus, pl, pr, 0);
            recordPrintStatus(0);
            recorder_get_status(&st);
            if(st.state != shown_state){
                shown_state = st.state;
                recordPrintValue(REC_ROW_RECORD);
            }
            break;
        case EV_LONG_PRESS:
            selected = 0;
            recorder_set_monitor(false, rec_cfg.source);
            recorder_set_listen(false);
            recordSaveSettings();
            menuTFTFlushMenuDataRect();
            return M_MAIN;
        default:
            break;
    }
    return 0;
}

// ---- Rec > Edit: the USR files, copying sounds in, the waveform view ----

static char edit_name[72];          // the file the list shows selected / the view shows
static char edit_seen_rec[16];      // the last recording the list has jumped to

typedef struct { char **items; int count; } names_t;       // in PSRAM

static void namesFree(names_t *n){
    for(int i = 0; i < n->count; i++) free(n->items[i]);
    free(n->items);
    n->items = NULL;
    n->count = 0;
}

static void namesAdd(names_t *n, const char *s){
    if(n->count % 32 == 0){         // room for 32 more
        char **it = ext_realloc(n->items, (n->count + 32) * sizeof(char *));
        if(it == NULL) return;
        n->items = it;
    }
    n->items[n->count] = ext_strdup(s);
    if(n->items[n->count]) n->count++;
}

static int namesCmp(const void *a, const void *b){
    return strcasecmp(*(char *const *)a, *(char *const *)b);
}

// the .RAW files in a directory (VFS path), without the extension, sorted
static void namesFromDir(names_t *n, const char *dir){
    list_t *l = list_create();
    getFilesInDir(l, dir, ".RAW");
    int first = n->count;
    for(list_item_t *li = list_get_item(l, 0); li != NULL; li = li->next) namesAdd(n, li->value);
    list_free(l);
    if(n->count > first) qsort(n->items + first, n->count - first, sizeof(char *), namesCmp);
}

#define EDIT_COPY_ITEM "+ Copy a sound"
#define EDIT_KIT_ITEM "+ Make a kit"
#define EDIT_FIRST_FILE 2       // the list's first file, after the two + rows

static int rec_files_def_handler(int it_id, int event, void* event_data){
    static names_t files;   // [0]: EDIT_COPY_ITEM, [1]: EDIT_KIT_ITEM
    static int sel = 0;
    rec_status_t st;

    switch(event){
        case EV_ENTERED_MENU:
            namesFree(&files);
            namesAdd(&files, EDIT_COPY_ITEM);
            namesAdd(&files, EDIT_KIT_ITEM);
            namesFromDir(&files, "/sdcard/usr");
            // a new recording: start on it
            recorder_get_status(&st);
            if(st.state == REC_DONE && strcmp(st.name, edit_seen_rec) != 0){
                snprintf(edit_seen_rec, sizeof(edit_seen_rec), "%s", st.name);
                snprintf(edit_name, sizeof(edit_name), "%s", st.name);
            }
            sel = files.count > EDIT_FIRST_FILE ? EDIT_FIRST_FILE : 0;
            for(int i = EDIT_FIRST_FILE; i < files.count; i++)
                if(strcasecmp(files.items[i], edit_name) == 0) sel = i;
            menuTFTPrintNameList("Edit: choose a sound", (const char *const *)files.items, files.count, sel);
            TH_BROWSER(files.items[sel], sel, files.count);
            break;
        case EV_FWD:
        case EV_BWD:
            sel += event == EV_FWD ? 1 : -1;
            if(sel >= files.count) sel = 0;
            if(sel < 0) sel = files.count - 1;
            menuTFTPrintNameList("Edit: choose a sound", (const char *const *)files.items, files.count, sel);
            TH_BROWSER(files.items[sel], sel, files.count);
            break;
        case EV_SHORT_PRESS:
            if(sel == 0) return M_REC_COPY;
            if(sel == 1) return M_REC_KIT;
            snprintf(edit_name, sizeof(edit_name), "%s", files.items[sel]);
            return M_WAVE;
        case EV_LONG_PRESS:
            namesFree(&files);
            return M_RECORD;
        default:
            break;
    }
    return 0;
}

static void copyProgress(int pct){
    char buf[32];
    snprintf(buf, sizeof(buf), "Copying... %d %%", pct);
    menuTFTPrintLine(0, buf, 0);
}

// a copy of a Freesound sound (its RAW in /RAW, its information in /POOL) or of a USR file
static int rec_copy_def_handler(int it_id, int event, void* event_data){
    static names_t labels, ids;     // ids: "F<id>" for Freesound, "U<name>" for USR
    static int sel = 0;
    char src[96], jsn[96], pks[96], base[80], out[72];

    switch(event){
        case EV_ENTERED_MENU: {
            namesFree(&labels);
            namesFree(&ids);
            names_t fs = {0}, usr = {0};
            namesFromDir(&fs, "/sdcard/RAW");
            namesFromDir(&usr, "/sdcard/usr");
            for(int i = 0; i < fs.count; i++){
                char lab[96];
                char title[80];
                poolTitle(fs.items[i], title, sizeof(title));
                snprintf(lab, sizeof(lab), "%.14s %s", fs.items[i], title);
                namesAdd(&labels, lab);
                snprintf(lab, sizeof(lab), "F%s", fs.items[i]);
                namesAdd(&ids, lab);
            }
            for(int i = 0; i < usr.count; i++){
                char lab[96];
                snprintf(lab, sizeof(lab), "User: %s", usr.items[i]);
                namesAdd(&labels, lab);
                snprintf(lab, sizeof(lab), "U%s", usr.items[i]);
                namesAdd(&ids, lab);
            }
            namesFree(&fs);
            namesFree(&usr);
            if(labels.count != ids.count){      // (no memory: they would not belong together)
                namesFree(&labels);
                namesFree(&ids);
            }
            if(sel >= labels.count) sel = 0;
            menuTFTPrintNameList("Copy which sound?", (const char *const *)labels.items, labels.count, sel);
            if(labels.count) TH_BROWSER(ids.items[sel] + 1, sel, labels.count);
            break;
        }
        case EV_FWD:
        case EV_BWD:
            if(labels.count == 0) break;
            sel += event == EV_FWD ? 1 : -1;
            if(sel >= labels.count) sel = 0;
            if(sel < 0) sel = labels.count - 1;
            menuTFTPrintNameList("Copy which sound?", (const char *const *)labels.items, labels.count, sel);
            TH_BROWSER(ids.items[sel] + 1, sel, labels.count);
            break;
        case EV_SHORT_PRESS: {
            if(labels.count == 0) break;
            const char *id = ids.items[sel] + 1;
            int fs = ids.items[sel][0] == 'F', r;
            if(fs && mp3NeedsConversion(id)){
                // decoded before sample rate conversion existed: its RAW plays at the wrong speed
                menuTFTPrintLine(0, "Choose it for a voice first", 1);
                break;
            }
            if(fs){
                snprintf(src, sizeof(src), "/RAW/%s.RAW", id);
                snprintf(jsn, sizeof(jsn), "/sdcard/POOL/%s.JSN", id);
                snprintf(base, sizeof(base), "FS_%s", id);
            }else{
                snprintf(src, sizeof(src), "/USR/%s.RAW", id);
                snprintf(jsn, sizeof(jsn), "/sdcard/USR/%s.JSN", id);
                snprintf(pks, sizeof(pks), "/USR/%s.PKS", id);
                snprintf(base, sizeof(base), "%s", id);
            }
            copyProgress(0);
            r = wave_copy(src, jsn, fs ? NULL : pks, base, !fs, out, sizeof(out), copyProgress);
            if(r != 0){
                menuTFTPrintLine(0, "Copy failed", 1);
                break;
            }
            snprintf(edit_name, sizeof(edit_name), "%s", out);
            namesFree(&labels);
            namesFree(&ids);
            return M_REC_FILES;
        }
        case EV_LONG_PRESS:
            namesFree(&labels);
            namesFree(&ids);
            return M_REC_FILES;
        default:
            break;
    }
    return 0;
}

static void kitProgress(int pct){
    char buf[32];
    snprintf(buf, sizeof(buf), "Making the kit... %d %%", pct);
    menuTFTPrintLine(0, buf, 0);
}

// A kit: up to WAVE_KIT_MAX sounds joined into one file with a slice at each joint (Slice
// play mode: slice N is sound N). The list: make it, take the last one out, then the USR
// sounds; a press on a sound adds it (the same one may come more than once).
static int rec_kit_def_handler(int it_id, int event, void* event_data){
    static names_t items;           // [0] make, [1] remove the last, then the sounds
    EXT_RAM_BSS_ATTR static char kit[WAVE_KIT_MAX][USR_NAME_MAX + 1];
    static int n = 0, sel = 0;
    char title[64], make[40];

    switch(event){
        case EV_ENTERED_MENU:
            n = 0;
            sel = 2;
            // fall through
        case EV_FWD:
        case EV_BWD:
        case EV_TIMER_COMPLETE:
            if(event == EV_ENTERED_MENU){
                namesFree(&items);
                namesAdd(&items, "= Make the kit");
                namesAdd(&items, "< Take the last one out");
                namesFromDir(&items, "/sdcard/usr");
                if(sel >= items.count) sel = 0;
            }else if(event != EV_TIMER_COMPLETE){
                sel += event == EV_FWD ? 1 : -1;
                if(sel >= items.count) sel = 0;
                if(sel < 0) sel = items.count - 1;
            }
            break;
        case EV_SHORT_PRESS:
            if(sel == 0){
                if(n < 2){
                    menuTFTPrintLine(0, "Add two sounds or more first", 1);
                    return 0;
                }
                const char *list[WAVE_KIT_MAX];
                for(int i = 0; i < n; i++) list[i] = kit[i];
                char out[16];
                kitProgress(0);
                if(wave_kit(list, n, out, sizeof(out), kitProgress) != 0){
                    menuTFTPrintLine(0, "Making the kit failed", 1);
                    return 0;
                }
                snprintf(edit_name, sizeof(edit_name), "%s", out);
                namesFree(&items);
                return M_WAVE;
            }
            if(sel == 1){
                if(n > 0) n--;
            }else if(n < WAVE_KIT_MAX){
                snprintf(kit[n++], sizeof(kit[0]), "%s", items.items[sel]);
            }else{
                menuTFTPrintLine(0, "A kit holds 16 sounds", 1);
                return 0;
            }
            break;
        case EV_LONG_PRESS:
            namesFree(&items);
            return M_REC_FILES;
        default:
            return 0;
    }
    // the title: how many, and the last ones added
    snprintf(title, sizeof(title), "Kit %d/%d%s", n, WAVE_KIT_MAX, n ? ":" : ": add sounds");
    for(int i = n > 3 ? n - 3 : 0; i < n; i++){
        size_t used = strlen(title);
        snprintf(title + used, sizeof(title) - used, "%s%.12s", i == (n > 3 ? n - 3 : 0) ? " " : ", ", kit[i]);
    }
    snprintf(make, sizeof(make), "= Make the kit (%d sounds)", n);
    char *m = strdup(make);
    if(m){
        free(items.items[0]);
        items.items[0] = m;
    }
    menuTFTPrintNameList(title, (const char *const *)items.items, items.count, sel);
    TH_BROWSER(items.items[sel], sel, items.count);
    return 0;
}

// The waveform: turning moves the cursor (two columns a step; at an edge the view moves
// by half a screen) or zooms around it. A press opens the action list in the three rows
// below the waveform; it opens on the last action used, so repeating one is two presses.
// The markers (start, end, slices) are kept in the sound's JSN and saved on every change.
static wave_peaks_t wave_pk;
static wave_marks_t wave_mk;
EXT_RAM_BSS_ATTR static int16_t wave_min[WAVE_COLS], wave_max[WAVE_COLS];
EXT_RAM_BSS_ATTR static uint8_t wave_kind[WAVE_COLS];
static uint32_t wave_start, wave_len;
static int wave_cursor, wave_zoom_mode, wave_play_col = -1;
static int wave_list_open, wave_action;
static char wave_msg[48];

enum { WA_BACK, WA_TURN, WA_PLAY, WA_ADD, WA_DELETE, WA_START, WA_END, WA_GRID4, WA_GRID8, WA_GRID16,
       WA_AUTO_FEW, WA_AUTO_MORE, WA_AUTO_MANY, WA_CLEAR, WA_RESET, WA_TRIM, WA_RENAME, WA_REMOVE,
       WA_COUNT };
static const char *const wave_action_id[WA_COUNT] = {
    "back", "turn", "play", "add", "delete", "start", "end", "grid4", "grid8", "grid16",
    "auto_few", "auto_more", "auto_many", "clear", "reset", "trim", "rename", "remove"};
static int wave_confirm;        // the delete question is open: 0 No, 1 Yes selected

static const char *waveActionLabel(int a){
    switch(a){
        case WA_BACK: return "Back to the waveform";
        case WA_TURN: return wave_zoom_mode ? "Turning: zoom > cursor" : "Turning: cursor > zoom";
        case WA_PLAY: return preview_status(NULL) ? "Stop playing" : "Play the slice";
        case WA_ADD: return "Add a slice here";
        case WA_DELETE: return "Delete the nearest slice";
        case WA_START: return "Set the start here";
        case WA_END: return "Set the end here";
        case WA_GRID4: return "Grid: 4 slices";
        case WA_GRID8: return "Grid: 8 slices";
        case WA_GRID16: return "Grid: 16 slices";
        case WA_AUTO_FEW: return "Auto slices: few";
        case WA_AUTO_MORE: return "Auto slices: more";
        case WA_AUTO_MANY: return "Auto slices: many";
        case WA_CLEAR: return "Clear the slices";
        case WA_RESET: return "Reset start and end";
        case WA_TRIM: return "Trim to a new file";
        case WA_RENAME: return "Rename the file";
        case WA_REMOVE: return "Delete the file";
        default: return "";
    }
}

static uint32_t waveCursorFrame(void){
    return wave_start + (uint32_t)((uint64_t)wave_cursor * wave_len / WAVE_COLS);
}

// the column showing frame f, or -1 when it is out of view
static int waveColOf(uint32_t f){
    if(f < wave_start || f >= wave_start + wave_len) return -1;
    return (int)((uint64_t)(f - wave_start) * WAVE_COLS / wave_len);
}

static void waveKinds(void){
    for(int c = 0; c < WAVE_COLS; c++){
        uint32_t a = wave_start + (uint32_t)((uint64_t)c * wave_len / WAVE_COLS);
        uint32_t b = wave_start + (uint32_t)((uint64_t)(c + 1) * wave_len / WAVE_COLS);
        if(b <= a) b = a + 1;
        wave_kind[c] = b <= wave_mk.start || a >= wave_mk.end ? WAVE_K_OUT : WAVE_K_IN;
    }
    for(int i = 0; i < wave_mk.n; i++){
        int c = waveColOf(wave_mk.slices[i]);
        if(c >= 0) wave_kind[c] = WAVE_K_SLICE;
    }
    int c = wave_mk.start > 0 ? waveColOf(wave_mk.start) : -1;
    if(c >= 0) wave_kind[c] = WAVE_K_EDGE;
    c = wave_mk.end < wave_pk.frames ? waveColOf(wave_mk.end) : -1;
    if(c >= 0) wave_kind[c] = WAVE_K_EDGE;
    menuTFTWaveMarks(wave_kind, wave_play_col);
}

static void waveReportEdit(void){
    TH_WAVE_EDIT(wave_list_open ? wave_action_id[wave_action] : NULL, wave_mk.start, wave_mk.end, wave_mk.n,
                 wave_mk.slices);
}

// all: the three lines; else only the cursor's (what a cursor move changes)
static void waveInfo(int all){
    char buf[56];
    float sr = (float)REC_SAMPLE_RATE;
    uint32_t cf = waveCursorFrame(), from, to;
    int sl = wave_marks_slice_at(&wave_mk, cf, &from, &to);
    if(sl < 0) snprintf(buf, sizeof(buf), "Cursor %.3f s   (cut off)", cf / sr);
    else snprintf(buf, sizeof(buf), "Cursor %.3f s   slice %d of %d", cf / sr, sl + 1, wave_mk.n + 1);
    menuTFTPrintLine(WAVE_INFO_ROW, buf, 0);
    if(!all) return;
    snprintf(buf, sizeof(buf), "View %.2f-%.2f of %.2f s", wave_start / sr,
             (wave_start + wave_len < wave_pk.frames ? wave_start + wave_len : wave_pk.frames) / sr, wave_pk.frames / sr);
    menuTFTPrintLine(WAVE_INFO_ROW + 1, buf, 0);
    menuTFTPrintLine(WAVE_INFO_ROW + 2, wave_msg[0] ? wave_msg :
                     wave_zoom_mode ? "Turn: zoom   Press: actions" : "Turn: cursor   Press: actions", 0);
}

static void waveList(void){
    for(int r = -1; r <= 1; r++){
        int a = wave_action + r;
        if(a < 0 || a >= WA_COUNT) menuTFTPrintLine(WAVE_INFO_ROW + 1 + r, "", 0);
        else menuTFTPrintChoice(WAVE_INFO_ROW + 1 + r, waveActionLabel(a), r == 0);
    }
    waveReportEdit();
}

static void waveReport(int draw_ms){
    TH_WAVE(edit_name, wave_pk.frames, wave_start, wave_len, waveCursorFrame(), wave_zoom_mode, draw_ms);
}

static void waveRedraw(int full){
    int64_t t0 = esp_timer_get_time();
    if(wave_columns(edit_name, &wave_pk, wave_start, wave_len, WAVE_COLS, wave_min, wave_max) != 0)
        ESP_LOGE("MENU", "Waveform of %s: card read failed", edit_name);
    waveKinds();
    int64_t t1 = esp_timer_get_time();
    menuTFTPrintWave(edit_name, wave_min, wave_max, wave_cursor, full);
    int64_t t2 = esp_timer_get_time();
    if(wave_list_open) waveList();
    else waveInfo(1);
    int64_t t3 = esp_timer_get_time();
    int ms = (int)((t3 - t0) / 1000);
    ESP_LOGI("MENU", "Waveform drawn in %d ms (view %lu frames: data %d, wave %d, text %d ms)", ms,
             (unsigned long)wave_len, (int)((t1 - t0) / 1000), (int)((t2 - t1) / 1000), (int)((t3 - t2) / 1000));
    waveReport(ms);
}

// the markers changed: saved, and the waveform redrawn with them (no card read)
static void waveMarksChanged(void){
    if(wave_marks_save(edit_name, &wave_mk) != 0) snprintf(wave_msg, sizeof(wave_msg), "Cannot save the markers");
    audioSlicesChanged(edit_name);      // a voice playing it in Slice mode follows
    waveKinds();
    menuTFTPrintWave(edit_name, wave_min, wave_max, wave_cursor, 0);
    waveReportEdit();
}

// the whole file in view, or WAVE_COLS frames for a shorter one
static uint32_t waveFullLen(void){
    return wave_pk.frames > WAVE_COLS ? wave_pk.frames : WAVE_COLS;
}

static void peaksProgress(int pct){
    char buf[40];
    snprintf(buf, sizeof(buf), "Reading the sound... %d %%", pct);
    menuTFTPrintLine(1, buf, 0);
}

static void trimProgress(int pct){
    char buf[40];
    snprintf(buf, sizeof(buf), "Trimming... %d %%", pct);
    menuTFTPrintLine(WAVE_INFO_ROW + 2, buf, 0);
}

// opens edit_name: 0, or -1 when it cannot be read
static int waveOpen(void){
    wave_peaks_free(&wave_pk);
    if(wave_peaks_load(edit_name, &wave_pk) != 0){
        menuTFTFlushMenuDataRect();
        menuTFTPrintLine(0, edit_name, 0);
        peaksProgress(0);
        if(wave_peaks_build(edit_name, peaksProgress) != 0 || wave_peaks_load(edit_name, &wave_pk) != 0){
            menuTFTPrintLine(1, "Cannot read this sound", 1);
            vTaskDelay(pdMS_TO_TICKS(1500));
            return -1;
        }
    }
    wave_marks_load(edit_name, wave_pk.frames, &wave_mk);
    wave_start = 0;
    wave_len = waveFullLen();
    wave_cursor = 0;
    wave_play_col = -1;
    waveRedraw(1);
    waveReportEdit();
    return 0;
}

static void waveClose(void){
    preview_release();
    wave_peaks_free(&wave_pk);
    menuTFTWaveMarks(NULL, -1);
    TH_WAVE(NULL, 0, 0, 0, 0, 0, -1);
    TH_WAVE_EDIT(NULL, 0, 0, 0, NULL);
}

// the playhead follows the preview (every 300 ms)
static void wavePlayhead(void){
    uint32_t pos;
    int col = preview_status(&pos) ? waveColOf(pos) : -1;
    if(col == wave_play_col) return;
    int old = wave_play_col;
    wave_play_col = col;
    menuTFTWaveMarks(wave_kind, wave_play_col);
    menuTFTWaveColumn(old, wave_min, wave_max, wave_cursor);
    menuTFTWaveColumn(col, wave_min, wave_max, wave_cursor);
}

// the slot (0, 1) holding /USR/<name>.RAW, or -1
static int slotHolding(const char *name){
    char path[96];
    int found = -1;
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    const cJSON *slots = cJSON_GetObjectItemCaseSensitive(cfg, "slots"), *slot;
    int i = 0;
    cJSON_ArrayForEach(slot, slots){
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(slot, "file");
        if(found < 0 && cJSON_IsString(f) && strcasecmp(f->valuestring, path) == 0) found = i;
        i++;
    }
    cJSON_Delete(cfg);
    return found;
}

static list_t *read_banks(void);

// the presets of all banks that hold a renamed sound follow it
static void presets_rename_sound(const char *old_path, const char *new_path, const char *name){
    list_t *banks = read_banks();
    for(list_item_t *b = list_get_item(banks, 0); b != NULL; b = b->next){
        cJSON *root = getBankRoot(b->value), *preset, *sound;
        bool changed = false;
        cJSON_ArrayForEach(preset, cJSON_GetObjectItemCaseSensitive(root, "bank")){
            cJSON_ArrayForEach(sound, cJSON_GetObjectItemCaseSensitive(preset, "sounds")){
                const cJSON *f = cJSON_GetObjectItemCaseSensitive(sound, "file");
                if(!cJSON_IsString(f) || strcasecmp(f->valuestring, old_path) != 0) continue;
                cJSON_ReplaceItemInObjectCaseSensitive(sound, "file", cJSON_CreateString(new_path));
                cJSON_ReplaceItemInObjectCaseSensitive(sound, "name", cJSON_CreateString(name));
                changed = true;
            }
        }
        if(changed && !saveBank(root, b->value, NO_ACTION)) ESP_LOGE("PRESET", "Bank %s not written: its presets keep the old name", (char *)b->value);
        cJSON_Delete(root);
    }
    list_free(banks);
    const uint32_t was = sound_hash(old_path);
    for(int i = 0; i < 2; i++) if(saved_sound[i] == was) saved_sound[i] = sound_hash(new_path);
}

// renames a USR sound; a slot and the presets holding it follow. 0, -2 name taken, -1 failed
static int renameSound(const char *from, const char *to){
    char old_path[96], new_path[96];
    snprintf(old_path, sizeof(old_path), "/USR/%s.RAW", from);
    snprintf(new_path, sizeof(new_path), "/USR/%s.RAW", to);
    preview_release();
    releaseAudioFile(old_path);         // FatFS does not rename an open file
    int r = wave_rename(from, to);
    if(r == 0){
        cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
        cJSON *slots = cJSON_GetObjectItemCaseSensitive(cfg, "slots"), *slot;
        int changed = 0, i = 0;
        cJSON_ArrayForEach(slot, slots){
            const cJSON *f = cJSON_GetObjectItemCaseSensitive(slot, "file");
            if(cJSON_IsString(f) && strcasecmp(f->valuestring, old_path) == 0){
                cJSON_ReplaceItemInObjectCaseSensitive(slot, "file", cJSON_CreateString(new_path));
                cJSON_ReplaceItemInObjectCaseSensitive(slot, "name", cJSON_CreateString(to));
                if(cfg_open != NULL) slot_put(cfg_open, i, false, to);     // an open Settings page writes its copy
                changed = 1;
            }
            i++;
        }
        if(changed){
            writeJSONObject("/sdcard/CONFIG.JSN", cfg);
            slot_sounds_read(cfg);
        }
        cJSON_Delete(cfg);
        presets_rename_sound(old_path, new_path, to);
    }
    assignAudioFiles();                 // the slots' files, under their new name
    return r;
}

static void waveConfirmShow(void){
    char buf[96];
    snprintf(buf, sizeof(buf), "Delete %.60s?", edit_name);
    menuTFTPrintLine(WAVE_INFO_ROW, buf, 1);
    menuTFTPrintChoice(WAVE_INFO_ROW + 1, "No, keep it", wave_confirm == 0);
    menuTFTPrintChoice(WAVE_INFO_ROW + 2, "Yes, delete it", wave_confirm == 1);
    TH_WAVE_EDIT(wave_confirm ? "confirm_yes" : "confirm_no", wave_mk.start, wave_mk.end, wave_mk.n, wave_mk.slices);
}

// does the selected action; returns a menu to go to, or 0
static int waveDo(int a){
    uint32_t cf = waveCursorFrame(), from, to;
    wave_msg[0] = 0;
    switch(a){
        case WA_TURN:
            wave_zoom_mode = !wave_zoom_mode;
            break;
        case WA_PLAY:
            if(preview_status(NULL)){
                preview_stop();
                break;
            }
            if(wave_marks_slice_at(&wave_mk, cf, &from, &to) < 0){
                snprintf(wave_msg, sizeof(wave_msg), "The cursor is in a cut-off part");
                break;
            }
            if(preview_play(edit_name, from, to - from) != 0) snprintf(wave_msg, sizeof(wave_msg), "Cannot play it");
            break;
        case WA_ADD:
            if(wave_marks_add(&wave_mk, wave_snap(edit_name, cf, WAVE_SNAP_FRAMES)) != 0)
                snprintf(wave_msg, sizeof(wave_msg), wave_mk.n >= WAVE_MAX_SLICES ? "No more slices (%d)" :
                         "No slice here", WAVE_MAX_SLICES);
            else waveMarksChanged();
            break;
        case WA_DELETE:
            if(wave_marks_delete_nearest(&wave_mk, cf) == 0) waveMarksChanged();
            break;
        case WA_START:
        case WA_END: {
            uint32_t f = cf ? wave_snap(edit_name, cf, WAVE_SNAP_FRAMES) : 0;
            if(f > wave_pk.frames) f = wave_pk.frames;
            if(a == WA_START ? f >= wave_mk.end : f <= wave_mk.start){
                snprintf(wave_msg, sizeof(wave_msg), a == WA_START ? "The start must be before the end" :
                         "The end must be after the start");
                break;
            }
            if(a == WA_START) wave_mk.start = f;
            else wave_mk.end = f;
            wave_marks_clip(&wave_mk);
            waveMarksChanged();
            break;
        }
        case WA_GRID4:
        case WA_GRID8:
        case WA_GRID16:
            wave_grid(edit_name, &wave_mk, a == WA_GRID4 ? 4 : a == WA_GRID8 ? 8 : 16);
            waveMarksChanged();
            break;
        case WA_AUTO_FEW:
        case WA_AUTO_MORE:
        case WA_AUTO_MANY: {
            int n = wave_auto_slices(edit_name, &wave_pk, &wave_mk, a - WA_AUTO_FEW);
            snprintf(wave_msg, sizeof(wave_msg), "Found %d slice%s", n + 1, n ? "s" : "");
            waveMarksChanged();
            break;
        }
        case WA_CLEAR:
            wave_mk.n = 0;
            waveMarksChanged();
            break;
        case WA_RESET:
            wave_mk.start = 0;
            wave_mk.end = wave_pk.frames;
            waveMarksChanged();
            break;
        case WA_RENAME:
            preview_stop();
            return M_REC_RENAME;
        case WA_REMOVE: {
            int slot = slotHolding(edit_name);
            if(slot >= 0){
                snprintf(wave_msg, sizeof(wave_msg), "In slot %d: give it another sound first", slot + 1);
                break;
            }
            wave_confirm = 0;
            wave_list_open = 1;         // keeps the info rows for the question
            waveConfirmShow();
            return -1;
        }
        case WA_TRIM: {
            char out[72];
            if(wave_mk.start == 0 && wave_mk.end == wave_pk.frames){
                snprintf(wave_msg, sizeof(wave_msg), "Set a start or an end first");
                break;
            }
            preview_stop();
            if(wave_trim(edit_name, &wave_mk, out, sizeof(out), trimProgress) != 0){
                snprintf(wave_msg, sizeof(wave_msg), "Trimming failed");
                break;
            }
            snprintf(edit_name, sizeof(edit_name), "%s", out);
            wave_list_open = 0;
            if(waveOpen() != 0){
                waveClose();
                return M_REC_FILES;
            }
            return 0;
        }
        default:
            break;
    }
    return 0;
}

static int wave_def_handler(int it_id, int event, void* event_data){
    int old;
    switch(event){
        case EV_ENTERED_MENU:
            wave_zoom_mode = 0;
            wave_list_open = 0;
            wave_action = WA_PLAY;
            wave_msg[0] = 0;
            if(waveOpen() != 0){
                waveClose();
                return M_REC_FILES;
            }
            break;
        case EV_TIMER_REPEATING_FAST:
            if(wave_pk.minmax) wavePlayhead();
            break;
        case EV_FWD:
        case EV_BWD: {
            int dir = event == EV_FWD ? 1 : -1;
            if(wave_list_open == 2){
                wave_confirm = dir > 0;
                waveConfirmShow();
                break;
            }
            if(wave_list_open){
                int a = wave_action + dir;
                if(a < 0 || a >= WA_COUNT) break;
                wave_action = a;
                waveList();
                break;
            }
            if(wave_zoom_mode){
                uint32_t cf = waveCursorFrame(), full = waveFullLen();
                uint32_t len = dir > 0 ? wave_len / 2 : wave_len * 2;
                if(len < WAVE_COLS) len = WAVE_COLS;
                if(len >= full){
                    len = full;
                }
                if(len == wave_len) break;
                // keep the cursor's frame under the cursor
                int64_t start = (int64_t)cf - (int64_t)wave_cursor * len / WAVE_COLS;
                if(start + len > full) start = (int64_t)full - len;
                if(start < 0) start = 0;
                wave_start = (uint32_t)start;
                wave_len = len;
                wave_cursor = (int)((uint64_t)(cf - wave_start) * WAVE_COLS / wave_len);
                if(wave_cursor >= WAVE_COLS) wave_cursor = WAVE_COLS - 1;
                wave_play_col = -1;
                waveRedraw(0);
                break;
            }
            old = wave_cursor;
            wave_cursor += 2 * dir;
            uint32_t full = waveFullLen();
            if(wave_cursor < 0 || wave_cursor >= WAVE_COLS){
                // at an edge: move the view by half a screen, if there is more
                int64_t shift = (int64_t)wave_len / 2 * dir, start = (int64_t)wave_start + shift;
                if(start + wave_len > full) start = (int64_t)full - wave_len;
                if(start < 0) start = 0;
                int moved = (int)(((int64_t)start - wave_start) * WAVE_COLS / (int64_t)wave_len);
                wave_start = (uint32_t)start;
                wave_cursor -= moved;
                if(wave_cursor < 0) wave_cursor = 0;
                if(wave_cursor >= WAVE_COLS) wave_cursor = WAVE_COLS - 1;
                if(moved != 0){
                    wave_play_col = -1;
                    waveRedraw(0);
                    break;
                }
            }
            if(wave_cursor != old){
                menuTFTWaveColumn(old, wave_min, wave_max, -1);
                menuTFTWaveColumn(wave_cursor, wave_min, wave_max, wave_cursor);
                waveInfo(0);
                waveReport(-1);
            }
            break;
        }
        case EV_SHORT_PRESS:
            if(!wave_list_open){
                wave_list_open = 1;
                wave_msg[0] = 0;
                waveList();
                break;
            }
            if(wave_confirm >= 0 && wave_list_open == 2){
                // the delete question: Yes deletes, No goes back to the waveform
                wave_list_open = 0;
                if(wave_confirm == 1){
                    char gone[72];
                    snprintf(gone, sizeof(gone), "%s", edit_name);
                    waveClose();
                    if(wave_delete(gone) == 0){
                        edit_name[0] = 0;
                        menuTFTPrintLine(WAVE_INFO_ROW + 2, "Deleted", 0);
                        vTaskDelay(pdMS_TO_TICKS(600));
                    }else{
                        menuTFTPrintLine(WAVE_INFO_ROW + 2, "Deleting failed", 1);
                        vTaskDelay(pdMS_TO_TICKS(1500));
                    }
                    return M_REC_FILES;
                }
                wave_confirm = 0;
                waveInfo(1);
                waveReportEdit();
                break;
            }
            wave_list_open = 0;
            {
                int r = waveDo(wave_action);
                if(r == -1){
                    wave_list_open = 2;     // the delete question is shown
                    break;
                }
                if(r) return r;
            }
            if(!wave_list_open && wave_pk.minmax){
                waveInfo(1);
                waveReport(-1);
                waveReportEdit();
            }
            break;
        case EV_LONG_PRESS:
            if(wave_list_open){
                wave_list_open = 0;
                wave_confirm = 0;
                waveInfo(1);
                waveReportEdit();
                break;
            }
            waveClose();
            return M_REC_FILES;
        default:
            break;
    }
    return 0;
}

// Rename (from the waveform's actions): letters, digits, - and _ (a file name's characters)
static int rec_rename_def_handler(int it_id, int event, void* event_data){
    static char input[USR_NAME_MAX + 1];
    switch(event){
        case EV_ENTERED_MENU:
            snprintf(input, sizeof(input), "%.*s", USR_NAME_MAX, edit_name);
            te_begin("New name:", "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_",
                     input, USR_NAME_MAX);
            TH_BROWSER(input, strlen(input), USR_NAME_MAX);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    return M_WAVE;
                case TE_SAVE: {
                    if(strcmp(input, edit_name) == 0) return M_WAVE;
                    if(!wave_name_ok(input)){
                        te_message(input[0] ? "Letters, digits, - and _ only" : "Empty: type a name, or Cancel", 1);
                        break;
                    }
                    int r = renameSound(edit_name, input);
                    if(r == -2){
                        te_message("That name is taken", 1);
                        break;
                    }
                    if(r != 0){
                        te_message("Renaming failed", 1);
                        vTaskDelay(pdMS_TO_TICKS(1500));
                        return M_WAVE;
                    }
                    snprintf(edit_name, sizeof(edit_name), "%s", input);
                    return M_WAVE;
                }
                default:
                    break;
            }
            TH_BROWSER(input, strlen(input), USR_NAME_MAX);
            break;
        case EV_LONG_PRESS:
            return M_WAVE;      // back: cancel, the name unchanged
        default:
            break;
    }
    return 0;
}

// The easter egg: 5 presses within 3 s on About's first page. Not while a recording is
// waiting, running or being saved (the game takes the triggers and the sound).
#define GAME_PRESSES 5
#define GAME_PRESSES_US 3000000
static bool game_wanted(bool forget){
    static int64_t at[GAME_PRESSES];
    if(forget){
        memset(at, 0, sizeof(at));
        return false;
    }
    const int64_t now = esp_timer_get_time();
    memmove(at, at + 1, sizeof(at) - sizeof(at[0]));
    at[GAME_PRESSES - 1] = now;
    if(at[0] == 0 || now - at[0] > GAME_PRESSES_US) return false;
    rec_status_t rec;
    recorder_get_status(&rec);
    return rec.state != REC_ARMED && rec.state != REC_RECORDING && rec.state != REC_SAVING;
}

static int game_def_handler(int it_id, int event, void* event_data){
    switch(event){
        case EV_ENTERED_MENU:
            deck_play(false);
            if(gameStart()) break;
            ESP_LOGE("MENU", "No memory for the game");
            menuTFTFlushMenuDataRect();
            return M_ABOUT;
        case EV_GAME_LEAVE:
            gameStop();
            TFT_fillScreen(TFT_BLACK);
            menuTFTPrintMainMenus();
            menuTFTPrintTime();
            return M_MAIN;
        default:
            break;
    }
    return 0;
}

static int about_def_handler(int it_id, int event, void* event_data){
    switch(event){
        case EV_SHORT_PRESS:
            if(about_page == 0 && game_wanted(false)) return M_GAME;
            break;
        case EV_ENTERED_MENU:
            game_wanted(true);
            about_page = 0;
            menuTFTPrintAbout(about_page, true);
            break;
        case EV_FWD:
        case EV_BWD:
            about_page = (about_page + (event == EV_FWD ? 1 : 2)) % 3;
            menuTFTPrintAbout(about_page, true);
            //unmountSDStorage();
            break;
        case EV_LONG_PRESS:
            //mountSDStorage();
            menuTFTFlushMenuDataRect();
            return M_MORE;
            break;
        default:
            break;
    }

    return 0; // remain in current menu
}

static int more_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_SETTINGS, M_CV_CAL, M_ABOUT};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0;

    switch(event){
        case EV_ENTERED_MENU:
            menuTFTPrintMenu(more_menus, &n_more_menus);
            menuTFTSelectMenuItem(&menu_state_current, 0, more_menus, &n_more_menus);
            break;
        case EV_FWD:
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItem(&menu_state_current, 0, more_menus, &n_more_menus);
            break;
        case EV_BWD:
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItem(&menu_state_current, 0, more_menus, &n_more_menus);
            break;
        case EV_SHORT_PRESS:
            return menu_states[menu_state_current];
            break;
        case EV_LONG_PRESS:
            menuTFTFlushMenuDataRect();
            return M_MAIN;
            break;
        default:
            break;
    }
    
    return 0; // remain in current menu
}

// a voice that no envelope closes (Macro Osc, WORM, a looped sample): sounds on its own, or from its first trigger
static const char *voiceStartLabel(void){ return voice_start ? "By itself" : "On trigger"; }

static int settings_def_handler(int it_id, int event, void* event_data){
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
static int settings_wifi_def_handler(int it_id, int event, void* event_data){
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

static int settings_input_def_handler(int it_id, int event, void* event_data){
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

static int browse_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_BROWSE_TAG, M_BROWSE_ID, M_BROWSE_SEARCH, M_BROWSE_USER};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0;

    if(browse_nowifi_until && event != EV_ENTERED_MENU &&
       (event == EV_FWD || event == EV_BWD || event == EV_SHORT_PRESS || event == EV_LONG_PRESS)){
        browse_nowifi_until = 0;        // the No WiFi message: any encoder input goes back
        menuTFTFlushMenuDataRect();
        return M_MAIN;
    }
    
    switch(event){
        case EV_ENTERED_MENU:
            if(!isWiFiConnected()){
                // all of Sample needs the network (Freesound, uploads from the web page): say
                // so for a few seconds, or until the encoder is used, then the main menu
                menuTFTFlushMenuDataRect();
                menuTFTPrintLine(0, "No WiFi", 1);
                menuTFTPrintLine(1, "Get needs a network connection", 0);
                browse_nowifi_until = esp_timer_get_time() + 2500 * 1000LL;
                break;
            }
            browse_nowifi_until = 0;
            menuTFTPrintMenuH(browse_menus, &n_browse_menus);
            menuTFTSelectMenuItemH(&menu_state_current, 0, browse_menus, &n_browse_menus);
            break;
        case EV_FWD:
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItemH(&menu_state_current, 0, browse_menus, &n_browse_menus);
            break;
        case EV_BWD:
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItemH(&menu_state_current, 0, browse_menus, &n_browse_menus);
            break;
        case EV_SHORT_PRESS:
            return menu_states[menu_state_current];
            break;
        case EV_LONG_PRESS:
            menu_state_current = 0;
            menuTFTFlushMenuDataRect();
            return M_MAIN;
            break;
        default:
            break;
    }

    return 0; // remain in current menu
}

static int play_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_VOICE0, M_VOICE1, M_EFFECTS, M_TEMPO, M_LFOS, M_ENVS, M_CV_MATRIX};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0;

    switch(event){
        case EV_ENTERED_MENU:
            menuTFTPrintMenu(play_menus, &n_play_menus);
            menuTFTSelectMenuItem(&menu_state_current, 0, play_menus, &n_play_menus);
            break;
        case EV_FWD:
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItem(&menu_state_current, 0, play_menus, &n_play_menus);
            break;
        case EV_BWD:
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItem(&menu_state_current, 0, play_menus, &n_play_menus);
            break;
        case EV_SHORT_PRESS:
            _state_voice = (void*) menu_state_current;
            if(menu_state_current == 0 || menu_state_current == 1) return M_VOICE;
            else return menu_states[menu_state_current];
            break;
        case EV_LONG_PRESS:
            menu_state_current = 0;
            menuTFTFlushMenuDataRect();
            return M_MAIN;
            break;
        default:
            break;
    }

    return 0; // remain in current menu
}

static void apply_trig_type(int vid){
    if(data[vid].trig_mode_latch) enableTrigModeLatch(vid);
    else disableTrigModeLatch(vid);
}

// a value of 0 to 100, turned by n steps
static void turn_percent(uint8_t *v, int n){
    const int w = *v + n;
    *v = w < 0 ? 0 : w > 100 ? 100 : w;
}

// the WORM's page: X, Y and Z named by what they do in its mode, dimmed if nothing
static void wormRows(int vid){
    static char label[3][16];
    uint32_t dim = 0;
    for(int k = 0; k < 3; k++){
        const char *what = worm_knob(data[vid].worm.mode, k);
        snprintf(label[k], sizeof(label[k]), "%c %s", 'X' + k, what);
        worm_menus[2 + k] = label[k];
        if(!what[0]) dim |= 1u << (2 + k);
    }
    const int m = data[vid].worm.mode;
    worm_menus[6] = worm_values(m) ? "Values" : "Text";
    if(!worm_values(m) && !worm_speaks_text(m)) dim |= 1u << 6;
    if(!worm_plays_once(m)) dim |= 1u << 7;     // (it has no end: Loop)
    menuTFTSetDimRows(worm_menus, dim);
}

// what the last row says: the text, or how many values there are
static void wormPrintExtras(int vid){
    char s[WORM_TEXT + 1] = "";
    const int m = data[vid].worm.mode, n = worm_values(m);
    if(worm_speaks_text(m)) snprintf(s, sizeof(s), "%s", worm_extras[vid].text);
    else if(n) snprintf(s, sizeof(s), "%d%s", n, worm_extras[vid].mode == m ? ", edited" : "");
    menuTFTPrintValueFit(6, s);
}

// Voice > Source: the rows of what the voice plays. A sample's in Slice mode: Source and Mode, the
// others have no effect
static const char *const *sourceRows(int vid, int *n){
    switch(data[vid].macro.source){
        case VOICE_SOURCE_WORM: *n = n_worm_menus; return worm_menus;
        case VOICE_SOURCE_MACRO_OSC: *n = n_macro_menus; return macro_menus;
        default: *n = data[vid].play_state.mode == SLICE ? 2 : n_playmode_menus; return playmode_menus;
    }
}

// the setting in a row of that page
static int sourceSid(int source, int row){
    if(row == 0) return SID_SOURCE;
    return (source == VOICE_SOURCE_WORM ? SID_WORM_MODE : source == VOICE_SOURCE_MACRO_OSC ? SID_MO_MODEL : SID_MODE) + row - 1;
}

// back from the sound lists to the voice's page: the chosen file plays at once
static int slot_back(void){
    assignAudioFiles();
    return M_VOICE;
}

static void voiceEnvelope(int vid);     // (with the envelopes' pages)
static int voiceEnvelopeOpen(int vid);

static int voice_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_SLOT_TYPESELECT, M_MACRO_OSC, M_FILTER, M_ADSR, M_DISTORTION};
    const int menu_items[] = {SID_VOLUME, SID_PAN, SID_PITCH, SID_PITCH_CV_ACTIVE, SID_PBSPEED, SID_DELAY_SEND, SID_REVERB_SEND, SID_TRIG_TYPE};
    const int items = sizeof(menu_items)/sizeof(int);
    const int states = sizeof(menu_states)/sizeof(int);
    const int all_items = items + states;
    static int menu_pos = 0;
    static int vid = 0; //pass current voice state to next handler
    static int selected = 0;

    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            vid = (int) _state_voice;
            menuTFTPrintVoiceMenu();
            menuTFTSelectVoiceMenu(menu_pos,selected);
            menuTFTPrintVoiceValues(&data[vid], vid, &effectData, PRINT_ALL);
            menuTFTPrintVoiceSound(vid, data[vid].macro.source);
            voiceEnvelope(vid);
            menuTFTPrintVoiceTitle(vid);
            break;
        case EV_FWD:
        case EV_BWD: {
            if(!selected){
                menu_pos = (menu_pos + (event == EV_FWD ? 1 : all_items - 1)) % all_items;
                menuTFTSelectVoiceMenu(menu_pos,selected);
                break;
            }
            const int sid = menu_items[menu_pos], steps = encoderSteps(sid);
            if(sid == SID_REVERB_SEND){         // (the reverb's, not the voice's: Effects > Reverb shows it too)
                turn_percent(&effectData.reverb.send[vid], event == EV_FWD ? steps : -steps);
                menuTFTPrintVoiceValues(&data[vid], vid, &effectData, sid);
                xQueueOverwrite(eff_queue, &effectData);
                break;
            }
            for(int k = steps; k > 0; k--)
                (event == EV_FWD ? incParamValue : decParamValue)(&data[vid], sid, vid, vid ? &pbs_state_v1 : &pbs_state_v0, matrix,
                                                                 vid ? playbackspeed_state_queue_v1 : playbackspeed_state_queue_v0);
            menuTFTPrintVoiceValues(&data[vid], vid, &effectData, sid);

            // at once, as every value (the page may be left by a long press)
            if(sid == SID_TRIG_TYPE) apply_trig_type(vid);

            //Push data into queue
            xQueueOverwrite(vid ? v1_queue : v0_queue, (void*) &data[vid]);
            break;
        }
        case EV_SHORT_PRESS:
            if(!selected){
                if(menu_pos >= items){
                    if(menu_states[menu_pos - items] == M_ADSR) return voiceEnvelopeOpen(vid);
                    if(menu_states[menu_pos - items] == M_SLOT_TYPESELECT) _state_data = (void*) vid;     // Sound
                    return menu_states[menu_pos - items];
                }else{
                    selected = 1;
                    menuTFTSelectVoiceMenu(menu_pos,selected);
                    break;
                }
            }else{
                selected = 0;
                menuTFTSelectVoiceMenu(menu_pos,selected);
                break;
            }
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectVoiceMenu(menu_pos, selected);
                break;
            }
            return M_PLAY;
            break;
        default:
            break;
    }

    return 0; // remain in current menu
}

static void wormPrintValues(int vid, int row){
    menuTFTPrintWormValues(&data[vid], row, data[1 - vid].macro.source == VOICE_SOURCE_WORM);
}

static void sourcePage(int vid, int *menu_pos, int selected){
    int items;
    const char *const *rows = sourceRows(vid, &items);
    const int source = data[vid].macro.source;
    if(*menu_pos >= items) *menu_pos = 0;       // (another voice's page had more)
    if(source == VOICE_SOURCE_WORM) wormRows(vid);
    if(rows == playmode_menus) menuTFTPrintPlaymodeMenu();
    else menuTFTPrintMenu(rows, &items);
    menuTFTSelectMenuItem(menu_pos, selected, rows, &items);
    if(source == VOICE_SOURCE_WORM){
        wormPrintValues(vid, PRINT_ALL);
        wormPrintExtras(vid);
    }
    else menuTFTPrintMacroValues(&data[vid].macro, source == VOICE_SOURCE_MACRO_OSC ? PRINT_ALL : SID_SOURCE);
    if(rows == playmode_menus) menuTFTPrintPlaymodeValues(&data[vid].play_state, PRINT_ALL);
    menuTFTPrintVoiceTitle(vid);
    if(rows == playmode_menus){
        if(data[vid].play_state.mode == SLICE) menuTFTPrintPlaymodeSlice(vid, true);
        else menuTFTPrintPlaymodeIndicators(vid, &data[vid].play_state, true);
    }
}

// a sample's Mode, Start and loop, turned
static void turnPlaymode(int vid, int sid, int dir, int *menu_pos, int selected){
    play_state_data_t *p = &data[vid].play_state;
    QueueHandle_t q = vid ? mode_queue_v1 : mode_queue_v0;
    const bool was_slice = p->mode == SLICE;
    for(int k = encoderSteps(sid); k > 0; k--) (dir > 0 ? incPlaymodeValue : decPlaymodeValue)(p, sid, q);
    if(was_slice != (p->mode == SLICE)) sourcePage(vid, menu_pos, selected);    // other rows
    else{
        menuTFTPrintPlaymodeValues(p, sid);
        if(p->mode != SLICE) menuTFTPrintPlaymodeIndicators(vid, p, false);
    }
    xQueueOverwrite(q, p);
}

// Voice > Source: what the voice plays (Source: Sample, Macro Osc or WORM) and its settings: a
// sample's play mode, the Macro Osc's or the WORM's (other rows). Like the Filter page: press selects a row, turning changes
// it, press again or a long press releases it; a long press goes back to the Voice page.
static int macro_def_handler(int it_id, int event, void* event_data){
    static int menu_pos = 0;
    static int vid = 0;
    static int selected = 0;
    const int source = data[_state_voice ? 1 : 0].macro.source;
    const bool worm = source == VOICE_SOURCE_WORM;
    int items;
    const char *const *rows = sourceRows(_state_voice ? 1 : 0, &items);
    const int sid = sourceSid(source, menu_pos);

    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            vid = (int) _state_voice;
            sourcePage(vid, &menu_pos, selected);
            break;
        case EV_WAVE_READY:         // the sample's waveform: worked out, or another sound's
            if((int)(intptr_t)event_data != vid || rows != playmode_menus) break;
            if(data[vid].play_state.mode == SLICE) menuTFTPrintPlaymodeSlice(vid, true);
            else menuTFTPrintPlaymodeIndicators(vid, &data[vid].play_state, true);
            break;
        case EV_UPDATE_V0_POS:      // the voice plays on: another slice? (the timer: other markers, too)
        case EV_UPDATE_V1_POS:
        case EV_TIMER_REPEATING_FAST:
            if(rows == playmode_menus && data[vid].play_state.mode == SLICE) menuTFTPrintPlaymodeSlice(vid, false);
            break;
        case EV_FWD:
        case EV_BWD:
            if(!selected){
                menu_pos += event == EV_FWD ? 1 : -1;
                if(menu_pos >= items) menu_pos = 0;
                if(menu_pos < 0) menu_pos = items - 1;
                menuTFTSelectMenuItem(&menu_pos, selected, rows, &items);
            }else{
                const int dir = event == EV_FWD ? 1 : -1, was = data[vid].macro.source;
                if(rows == playmode_menus && menu_pos > 0){
                    turnPlaymode(vid, sid, dir, &menu_pos, selected);
                    break;
                }
                for(int k = encoderSteps(sid); k > 0; k--){
                    if(worm && menu_pos > 0) stepWormValue(&data[vid].worm, sid, dir);
                    else stepMacroValue(&data[vid].macro, sid, dir);
                }
                if(menu_pos == 0){
                    if(data[vid].macro.source != was) sourcePage(vid, &menu_pos, selected);     // other rows
                }else if(worm){
                    if(sid == SID_WORM_MODE){       // X, Y and Z: the new mode's
                        wormRows(vid);
                        for(int row = 2; row < 5; row++){
                            menuTFTPrintRowLabel(rows, row);
                            wormPrintValues(vid, SID_WORM_MODE + row - 1);
                        }
                        menuTFTPrintRowLabel(rows, 6);
                        menuTFTPrintRowLabel(rows, 7);
                        wormPrintExtras(vid);
                        wormPrintValues(vid, SID_WORM_SPEED);   // (its top speed)
                        wormPrintValues(vid, SID_WORM_ONCE);
                    }
                    wormPrintValues(vid, sid);
                }else menuTFTPrintMacroValues(&data[vid].macro, sid);
                xQueueOverwrite(vid ? v1_queue : v0_queue, (void*) &data[vid]);
            }
            break;
        case EV_SHORT_PRESS:
            if(worm && sid == SID_WORM_TEXT){       // a page of its own, if the mode has either
                const int m = data[vid].worm.mode;
                if(worm_speaks_text(m)) return M_WORM_TEXT;
                if(worm_values(m)) return M_WORM_VALUES;
                break;
            }
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &items);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, rows, &items);
                break;
            }
            return M_VOICE;
        default:
            break;
    }
    return 0;
}

static void wormExtrasSend(int vid){
    data[vid].worm.extras = worm_extras_set(vid, &worm_extras[vid]);
    xQueueOverwrite(vid ? v1_queue : v0_queue, (void*) &data[vid]);
}

// printable ASCII, no spaces around it; nothing left: the text it starts with
static void wormSetText(int vid, const char *s){
    char *t = worm_extras[vid].text;
    int n = 0;
    memset(t, 0, WORM_TEXT + 1);
    for(; *s && n < WORM_TEXT; s++) if((*s > ' ' && *s < 127) || (*s == ' ' && n > 0)) t[n++] = *s;
    while(n > 0 && t[n - 1] == ' ') t[--n] = 0;
    if(n == 0) strcpy(t, WORM_TEXT_DEFAULT);
}

// Voice > Source > Text: what the WORM's Text modes speak
static int worm_text_def_handler(int it_id, int event, void* event_data){
    static char input[WORM_TEXT + 1];
    const int vid = _state_voice ? 1 : 0;
    switch(event){
        case EV_ENTERED_MENU:
            snprintf(input, sizeof(input), "%s", worm_extras[vid].text);
            te_begin("Text to speak:", "abcdefghijklmnopqrstuvwxyz0123456789 '-.,!?&+=%$#@*/", input, WORM_TEXT);
            TH_BROWSER(input, strlen(input), WORM_TEXT);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    return M_MACRO_OSC;
                case TE_SAVE:
                    wormSetText(vid, input);
                    wormExtrasSend(vid);
                    return M_MACRO_OSC;
                default:
                    break;
            }
            TH_BROWSER(input, strlen(input), WORM_TEXT);
            break;
        case EV_LONG_PRESS:
            return M_MACRO_OSC;     // back: cancel, the text unchanged
        default:
            break;
    }
    return 0;
}

// Voice > Source > Values: all the values of a raw or bend mode, that X and Y set one at a
// time. Turn: choose one, press: change it; the last place puts them all back.
EXT_RAM_BSS_ATTR static uint8_t worm_shown[WORM_VALUES];

static void wormShow(int vid){      // the edited ones, or what the mode starts with
    const worm_data_t *w = &data[vid].worm;
    const int n = worm_values(w->mode);
    if(worm_extras[vid].mode == w->mode) memcpy(worm_shown, worm_extras[vid].value, n);
    else{
        memset(worm_shown, WORM_VALUE_DEFAULT, n);
        worm_shown[worm_value_at(w->mode, w->x * 0.01f)] = w->y;
    }
}

static void wormValueText(int vid, int pos, int selected){
    char name[24], value[48];
    const int m = data[vid].worm.mode, n = worm_values(m);
    if(pos < n){
        worm_value_name(m, pos, name, sizeof(name));
        snprintf(value, sizeof(value), "%d %%  (%d/%d)", worm_shown[pos], pos + 1, n);
    }else{
        snprintf(name, sizeof(name), "All as they were");
        snprintf(value, sizeof(value), "%s", worm_extras[vid].mode == m ? "Press" : "(not edited)");
    }
    menuTFTWormValueText(name, value, selected);
    TH_BROWSER(name, pos, n + 1);
}

static int worm_values_def_handler(int it_id, int event, void* event_data){
    static int pos = 0, selected = 0;
    const int vid = _state_voice ? 1 : 0;
    const int m = data[vid].worm.mode, n = worm_values(m);
    worm_extras_t *e = &worm_extras[vid];
    switch(event){
        case EV_ENTERED_MENU:
            { static int of = -1; if(of != m) pos = 0; of = m; }
            selected = 0;
            wormShow(vid);
            menuTFTWormValuesPage(worm_mode_name(m));
            menuTFTPrintVoiceTitle(vid);
            for(int i = 0; i < n; i++) menuTFTWormBar(i, n, worm_shown[i], i == pos, selected);
            wormValueText(vid, pos, selected);
            break;
        case EV_FWD:
        case EV_BWD: {
            const int d = (event == EV_FWD ? 1 : -1) * encoderSteps(SID_WORM_X);
            if(!selected){
                const int old = pos;
                pos = (pos + d + 2 * (n + 1)) % (n + 1);
                if(old < n) menuTFTWormBar(old, n, worm_shown[old], 0, 0);
                if(pos < n) menuTFTWormBar(pos, n, worm_shown[pos], 1, 0);
            }else{
                const int v = worm_shown[pos] + d;
                worm_shown[pos] = v < 0 ? 0 : v > 100 ? 100 : v;
                e->mode = m;
                memset(e->value, 0, sizeof(e->value));
                memcpy(e->value, worm_shown, n);
                wormExtrasSend(vid);
                menuTFTWormBar(pos, n, worm_shown[pos], 1, 1);
            }
            wormValueText(vid, pos, selected);
            break;
        }
        case EV_SHORT_PRESS:
            if(pos < n){
                selected = !selected;
                menuTFTWormBar(pos, n, worm_shown[pos], 1, selected);
            }else if(e->mode == m){
                e->mode = WORM_NO_VALUES;
                memset(e->value, 0, sizeof(e->value));
                wormExtrasSend(vid);
                wormShow(vid);
                for(int i = 0; i < n; i++) menuTFTWormBar(i, n, worm_shown[i], 0, 0);
            }
            wormValueText(vid, pos, selected);
            break;
        case EV_LONG_PRESS:
            if(!selected) return M_MACRO_OSC;
            selected = 0;           // one step back: release the value first
            menuTFTWormBar(pos, n, worm_shown[pos], 1, 0);
            wormValueText(vid, pos, selected);
            break;
        default:
            break;
    }
    return 0;
}

// Distortion: Off dims all but Type; Keep Level has no effect on Crush, Bits and Snap only on it
static void distDim(int vid){
    const int t = data[vid].dist_type;
    menuTFTSetDimRows(distortion_menus, t == DIST_OFF ? ~1u : t == DIST_CRUSH ? 1u << 2 : (1u << 3) | (1u << 4));
}

static int distortion_def_handler(int it_id, int event, void* event_data){
    const int menu_items[] = {SID_DIST_ACTIVE, SID_DIST, SID_DIST_LEVEL, SID_DIST_BITS, SID_DIST_SNAP};
    const int items = sizeof(menu_items)/sizeof(int);
    static int menu_pos = 0;
    static int vid = 0;
    static int selected = 0;

    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            vid = (int) _state_voice;
            distDim(vid);
            menuTFTPrintMenu(distortion_menus, &n_distortion_menus);
            menuTFTSelectMenuItem(&menu_pos, selected, distortion_menus, &n_distortion_menus);
            menuTFTPrintDistortionValues(&data[vid], PRINT_ALL);
            menuTFTPrintVoiceTitle(vid);
            break;
        case EV_FWD:
        case EV_BWD:
            if(!selected){
                menu_pos = (menu_pos + (event == EV_FWD ? 1 : items - 1)) % items;
                menuTFTSelectMenuItem(&menu_pos, selected, distortion_menus, &n_distortion_menus);
                break;
            }
            {   // turned fast, bigger steps (encoderSteps); Crush's Drive is its rate: clockwise
                // a higher one (less Drive), as clockwise gives more bits
                const int n = encoderSteps(menu_items[menu_pos]);
                const bool up = (event == EV_FWD) !=
                                (menu_items[menu_pos] == SID_DIST && data[vid].dist_type == DIST_CRUSH);
                for(int i = 0; i < n; i++){
                    if(up) incParamValue(&data[vid], menu_items[menu_pos], vid, NULL, matrix, NULL);
                    else decParamValue(&data[vid], menu_items[menu_pos], vid, NULL, matrix, NULL);
                }
            }
            menuTFTPrintDistortionValues(&data[vid], menu_items[menu_pos]);
            if(menu_pos == 0){          // another type: other rows matter, Drive reads otherwise
                distDim(vid);
                for(int r = 1; r < n_distortion_menus; r++) menuTFTPrintRowLabel(distortion_menus, r);
                menuTFTPrintDistortionValues(&data[vid], SID_DIST);
                menuTFTPrintVoiceTitle(vid);
            }
            if(menu_items[menu_pos] == SID_DIST_SNAP) menuTFTPrintDistortionValues(&data[vid], SID_DIST);
            xQueueOverwrite(vid ? v1_queue : v0_queue, (void*) &data[vid]);
            break;
        case EV_SHORT_PRESS:
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, distortion_menus, &n_distortion_menus);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, distortion_menus, &n_distortion_menus);
                break;
            }
            return M_VOICE;
        default:
            break;
    }
    return 0;
}

// The filter page: Active, Type, Cutoff, Resonance, then Slope (Low-pass, High-pass), Width
// (Band-pass, Notch) or Morph by the type, and Track; its response drawn under the rows
extern volatile float filter_live_hz[2];

static void filterRowsShown(int vid){
    const filter_data_t *f = &data[vid].filter;
    const int sid = filterShapeSid(f);
    filter_menus[4] = sid == SID_WIDTH ? "Width" : sid == SID_FLT_MORPH ? "Morph" : "Slope";
    // off: only Active matters; Notch: no Resonance
    menuTFTSetDimRows(filter_menus, !f->is_active ? ~1u : f->type == VF_NOTCH ? 1u << 3 : 0);
}

static int filter_def_handler(int it_id, int event, void* event_data){
    const int items = 6;
    static int menu_pos = 0;
    static int vid = 0;
    static int selected = 0;
    static bool graph_due;      // the graph waits while more clicks are queued (turning fast)
    filter_data_t *const f = &data[vid].filter;
    const int sids[] = {SID_FILTER_ACTIVE, SID_FLT_TYPE, SID_BASE, SID_Q, filterShapeSid(f), SID_FLT_TRACK};

    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            vid = (int) _state_voice;
            filterRowsShown(vid);
            menuTFTPrintMenu(filter_menus, &n_filter_menus);
            menuTFTSelectMenuItem(&menu_pos, selected, filter_menus, &n_filter_menus);
            menuTFTPrintFilterValues(&data[vid].filter, PRINT_ALL);
            menuTFTPrintVoiceTitle(vid);
            menuTFTFilterGraph(&data[vid].filter, filter_live_hz[vid], true);
            break;
        case EV_FWD:
        case EV_BWD:
            if(!selected){
                menu_pos = (menu_pos + (event == EV_FWD ? 1 : items - 1)) % items;
                menuTFTSelectMenuItem(&menu_pos, selected, filter_menus, &n_filter_menus);
                break;
            }
            for(int k = encoderSteps(sids[menu_pos]); k > 0; k--){
                if(event == EV_FWD) incFilterValue(f, sids[menu_pos]);
                else decFilterValue(f, sids[menu_pos]);
            }
            if(menu_pos <= 1){          // Active or Type: other rows matter, row 4 is another
                filterRowsShown(vid);
                for(int r = 1; r < n_filter_menus; r++) menuTFTPrintRowLabel(filter_menus, r);
                menuTFTSelectMenuItem(&menu_pos, selected, filter_menus, &n_filter_menus);
                menuTFTPrintFilterValues(f, PRINT_ALL);
                menuTFTPrintVoiceTitle(vid);
            }else{
                menuTFTPrintFilterValues(f, sids[menu_pos]);
            }
            xQueueOverwrite(vid ? v1_queue : v0_queue, (void*) &data[vid]);
            graph_due = true;
            if(uxQueueMessagesWaiting(ui_ev_queue) == 0){
                menuTFTFilterGraph(f, filter_live_hz[vid], false);
                graph_due = false;
            }
            break;
        case EV_TIMER_REPEATING_FAST:   // the dot: the cutoff as CVs and Track move it
            menuTFTFilterGraph(f, filter_live_hz[vid], false);
            graph_due = false;
            break;
        case EV_SHORT_PRESS:
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, filter_menus, &n_filter_menus);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, filter_menus, &n_filter_menus);
                break;
            }
            return M_VOICE;
        default:
            break;
    }
    if(graph_due && event != EV_ENTERED_MENU && uxQueueMessagesWaiting(ui_ev_queue) == 0){
        menuTFTFilterGraph(&data[vid].filter, filter_live_hz[vid], false);   // (caught up)
        graph_due = false;
    }

    return 0;
}

// the filter's settings for a new preset or one saved before 2026-12: Low-pass at 1 kHz, flat
void filterDefaults(filter_data_t *f){
    f->is_active = false;
    f->type = VF_LP;
    f->slope24 = false;
    f->cutoff = 294;            // poti_vals: 1001 Hz
    f->res = 0;
    f->width = 10;              // 1 octave
    f->morph = 0;
    f->track = 0;
}

// CV Matrix: a destination is chosen in two lists, first its group
// (first..last, then the extras added later at the list's end: presets store the numbers;
// a voice's list is in its own order, the filter's together)
static const uint8_t v0_order[] = {
    MTX_V0_VOLUME, MTX_V0_PAN, MTX_V0_PITCH, MTX_V0_PB_SPEED, MTX_V0_DIST_DRIVE, MTX_V0_DLY_SEND,
    MTX_V0_FILTER_BASE, MTX_V0_FILTER_WIDTH, MTX_V0_FILTER_Q, MTX_V0_FLT_MORPH, MTX_V0_FLT_VOCT,
    MTX_V0_MODE_START, MTX_V0_MODE_LSTART, MTX_V0_MODE_LEND, MTX_V0_SLICE, MTX_V0_TRIGGER};
static const uint8_t v1_order[] = {
    MTX_V1_VOLUME, MTX_V1_PAN, MTX_V1_PITCH, MTX_V1_PB_SPEED, MTX_V1_DIST_DRIVE, MTX_V1_DLY_SEND,
    MTX_V1_FILTER_BASE, MTX_V1_FILTER_WIDTH, MTX_V1_FILTER_Q, MTX_V1_FLT_MORPH, MTX_V1_FLT_VOCT,
    MTX_V1_MODE_START, MTX_V1_MODE_LSTART, MTX_V1_MODE_LEND, MTX_V1_SLICE, MTX_V1_TRIGGER};
static const uint8_t env_order[] = {
    MTX_E0_ATTACK, MTX_E0_DECAY, MTX_E0_SUSTAIN, MTX_E0_RELEASE, MTX_E0_TRIGGER, MTX_E1_ATTACK, MTX_E1_DECAY, MTX_E1_SUSTAIN, MTX_E1_RELEASE, MTX_E1_TRIGGER,
    MTX_E2_ATTACK, MTX_E2_DECAY, MTX_E2_SUSTAIN, MTX_E2_RELEASE, MTX_E2_TRIGGER, MTX_E3_ATTACK, MTX_E3_DECAY, MTX_E3_SUSTAIN, MTX_E3_RELEASE, MTX_E3_TRIGGER};
static const struct { const char *name; uint8_t first, last; const uint8_t *order; uint8_t n_order; } dst_groups[] = {
    {"None", MTX_NONE, MTX_NONE, NULL, 0},
    {"Voice 1", 0, 0, v0_order, sizeof(v0_order)},
    {"Voice 1: Macro Osc", MTX_V0_MO_HARMONICS, MTX_V0_MO_MODEL, NULL, 0},
    {"Voice 1: WORM", MTX_V0_WORM_MODE, MTX_V0_WORM_SPEED, NULL, 0},
    {"Voice 2", 0, 0, v1_order, sizeof(v1_order)},
    {"Voice 2: Macro Osc", MTX_V1_MO_HARMONICS, MTX_V1_MO_MODEL, NULL, 0},
    {"Voice 2: WORM", MTX_V1_WORM_MODE, MTX_V1_WORM_SPEED, NULL, 0},
    {"Delay", MTX_DELAY_TIME, MTX_DELAY_VOL, NULL, 0},
    {"Envelopes", 0, 0, env_order, sizeof(env_order)},
    {"LFOs 1 to 4", MTX_L0_LEVEL, MTX_L0_LEVEL + 15, NULL, 0},
    {"LFOs 5 to 8", MTX_L0_LEVEL + 16, MTX_L0_LEVEL + 31, NULL, 0},
    {"Tape", MTX_TAPE_PLAY, MTX_TAPE_L3, NULL, 0},
    {"Tempo", MTX_CLOCK, MTX_CLOCK, NULL, 0},
};
#define N_DST_GROUPS (int)(sizeof(dst_groups) / sizeof(dst_groups[0]))

_Static_assert(LFOS == 8, "their groups");

static int dst_count(int group){
    return dst_groups[group].order ? dst_groups[group].n_order : dst_groups[group].last - dst_groups[group].first + 1;
}

static int dst_at(int group, int i){
    return dst_groups[group].order ? dst_groups[group].order[i] : dst_groups[group].first + i;
}

// The CV Matrix page's rows, as rows of matrix: each source's own, or if that is free those it has beside it
static uint8_t matrix_rows[MTX_ROWS];
static int matrix_n;

static void matrix_layout(void){
    matrix_n = 0;
    for(int src = 0; src < MTX_SOURCES; src++){
        int more = 0;
        for(int i = MTX_SOURCES; i < MTX_ROWS; i++) if(matrix[i].dst != MTX_NONE && matrix[i].src == src) more++;
        if(matrix[src].dst != MTX_NONE || more == 0) matrix_rows[matrix_n++] = src;
        for(int i = MTX_SOURCES; more && i < MTX_ROWS; i++) if(matrix[i].dst != MTX_NONE && matrix[i].src == src) matrix_rows[matrix_n++] = i;
    }
}

// a free row for one more destination of src, -1: all taken
static int matrix_free_row(int src){
    if(matrix[src].dst == MTX_NONE) return src;
    for(int i = MTX_SOURCES; i < MTX_ROWS; i++) if(matrix[i].dst == MTX_NONE) return i;
    return -1;
}

static void set_matrix_row(int row, int src, int dst, int amt){
    // a free row is as new: the settings are compared with the saved ones
    matrix[row] = (matrix_ui_row_t){dst == MTX_NONE && row >= MTX_SOURCES ? 0 : src, dst, amt};
    if(dst == MTX_NONE && row >= MTX_SOURCES) matrix[row].amt = 0;
    send_matrix_row(row);
}

// (an LFO or an envelope is no clock). One entry more, "+ Another destination", for a row that has one
static int groups_of(int src){ return src < CV_JACKS ? N_DST_GROUPS : N_DST_GROUPS - 1; }
static bool more_offered(int row){ return matrix[row].dst != MTX_NONE && matrix_free_row(matrix[row].src) >= 0; }

// the other sources on destination d: how many, and the first one's row
static int dst_others(int row, int d, int *first){
    int n = 0;
    // (Pitch CV's own rows count too: it moves the pitch beside the matrix)
    for(int k = 0; k < MTX_ROWS; k++) if(d != MTX_NONE && k != row && matrix[k].dst == d && n++ == 0) *first = k;
    return n;
}

// an envelope striking itself would never come beyond its first part
static bool own_trigger(int src, int d){ return src >= MTX_ENVS && d == MTX_E0_TRIGGER + src - MTX_ENVS; }

// source src on this row cannot have d: it has it already, or d is the clock, which has one source
static bool dst_refused(int row, int src, int d){
    if(d == MTX_NONE) return false;
    if(own_trigger(src, d)) return true;
    for(int k = 0; k < MTX_ROWS; k++) if(k != row && matrix[k].dst == d && (d == MTX_CLOCK || matrix[k].src == src)) return true;
    return false;
}

static const char *source_name(int src, char *s, size_t n){
    if(src < CV_JACKS) snprintf(s, n, "CV %d", src + 1);
    else if(src < MTX_ENVS) snprintf(s, n, "LFO %d", src - CV_JACKS + 1);
    else snprintf(s, n, "Envelope %d", src - MTX_ENVS + 1);
    return s;
}

// the list for source of on that row (group -1: of the groups) with sel framed
static void dst_list_show(int row, int of, int group, int sel){
    const char *names[24];
    EXT_RAM_BSS_ATTR static char text[24][40];
    char title[48];
    char src[20];
    const int n = group < 0 ? groups_of(of) + more_offered(row) : dst_count(group);
    source_name(of, src, sizeof(src));
    if(group < 0) snprintf(title, sizeof(title), "%s moves", src);
    else snprintf(title, sizeof(title), "%s moves: %s", src, dst_groups[group].name);
    for(int i = 0; i < n; i++){
        names[i] = text[i];
        if(group < 0){
            names[i] = i == groups_of(of) ? "+ Another destination" : dst_groups[i].name;
            continue;
        }
        const int d = dst_at(group, i);
        int k = 0;
        const int others = dst_others(row, d, &k);
        const char *name = matrix_parameter_items[d];
        source_name(matrix[k].src, src, sizeof(src));
        if(own_trigger(of, d)) snprintf(text[i], sizeof(text[i]), "%s  (its own)", name);
        else if(dst_refused(row, of, d)) snprintf(text[i], sizeof(text[i]), "%s  (%s has it)", name, src);
        else if(others > 1) snprintf(text[i], sizeof(text[i]), "%s  (also %d others)", name, others);
        else if(others) snprintf(text[i], sizeof(text[i]), "%s  (also %s)", name, src);
        else snprintf(text[i], sizeof(text[i]), "%s", name);
    }
    menuTFTPrintNameList(title, names, n, sel);
    TH_BROWSER(group < 0 ? names[sel] : matrix_parameter_items[dst_at(group, sel)], sel, n);
}

static int matrix_def_handler(int it_id, int event, void* event_data){
    static int matrix_pos_v = 0, matrix_pos_h = 0;  //vertical/horizontal position
    static bool selected_v = 0, selected_h = 0;
    static const int items_h = 3;                   // the page's columns
    static int list = 0, group = 0, sel = 0;        // choosing a destination: 1 the groups, 2 the group's
    static int row, src;                            // of matrix: the one the page's cursor is on, or a new one (list), and its source
    static int16_t cv_shown[MTX_ROWS];              // the CV a row's bar shows, -1: none
    const int dir = event == EV_FWD ? 1 : -1;
    bool draw = false;

    if(!list){
        matrix_layout();                            // (a preset may have been loaded meanwhile)
        if(matrix_pos_v >= matrix_n) matrix_pos_v = matrix_n - 1;
        row = matrix_rows[matrix_pos_v];
        src = matrix[row].src;
    }
    if(list && (event == EV_FWD || event == EV_BWD)){
        const int n = list == 1 ? groups_of(src) + more_offered(row) : dst_count(group);
        sel = (sel + dir + n) % n;
        dst_list_show(row, src, list == 1 ? -1 : group, sel);
        return 0;
    }
    if(list && event == EV_LONG_PRESS){     // one step back, nothing changed
        if(list == 2){
            list = 1;
            sel = group;
            dst_list_show(row, src, -1, sel);
            return 0;
        }
        list = 0;
        draw = true;
    }else if(list && event == EV_SHORT_PRESS){
        if(list == 1 && sel == groups_of(src)){     // one more: the row stays free, and off the page, until one is chosen
            row = matrix_free_row(src);
            sel = 0;
            dst_list_show(row, src, -1, sel);
            return 0;
        }
        if(list == 1 && sel != 0){
            group = sel;
            list = 2;
            sel = 0;
            for(int i = 0; i < dst_count(group); i++) if(dst_at(group, i) == matrix[row].dst) sel = i;
            dst_list_show(row, src, group, sel);
            return 0;
        }
        const int d = list == 1 ? MTX_NONE : dst_at(group, sel);
        if(dst_refused(row, src, d)) return 0;
        if(d != matrix[row].dst){
            // (Trigger: at 0 it does nothing)
            set_matrix_row(row, src, d, d >= MTX_V0_TRIGGER && d <= MTX_E3_TRIGGER && matrix[row].amt == 0 ? 100 : matrix[row].amt);
        }
        list = 0;
        draw = true;
    }else switch(event){
        case EV_ENTERED_MENU: {
            static unsigned seen;
            if(place_forgotten(&seen)) matrix_pos_v = 0;
        }
            matrix_layout();
            if(matrix_pos_v >= matrix_n) matrix_pos_v = matrix_n - 1;
            row = matrix_rows[matrix_pos_v];
            src = matrix[row].src;
            matrix_pos_h = 0;
            selected_v = 0;
            selected_h = 0;
            list = 0;
            draw = true;
            break;
        case EV_FWD:
        case EV_BWD:
            if(selected_h){                 // the amount
                for(int k = encoderSteps(SID_MTX_AMOUNT); k > 0; k--)
                    stepItemAmount(matrix, row, dir);
                menuTFTPrintMatrixAmount(matrix, matrix_pos_v);
                if(matrix[row].dst != MTX_NONE) send_matrix_row(row);
                break;
            }
            if(selected_v) matrix_pos_h = (matrix_pos_h + dir + items_h) % items_h;
            else{
                matrix_pos_v = (matrix_pos_v + dir + matrix_n) % matrix_n;
                row = matrix_rows[matrix_pos_v];
                src = matrix[row].src;
            }
            if(menuTFTMatrixShow(matrix_pos_v, matrix_rows, matrix_n)){
                draw = true;
                break;
            }
            menuTFTSelectMatrixItem(matrix_pos_v, 0, matrix_pos_h);
            break;
        case EV_SHORT_PRESS:
            if(!selected_v){
                if(row < 2) break;          // CV 1 and 2: set in Voice > Pitch CV
                selected_v = 1;
                menuTFTPrintMatrixRowIndicator(selected_v, matrix_pos_v);
                break;
            }
            if(matrix_pos_h == 2){
                if(row < 2) break;          // Pitch CV's (Voice > Pitch CV)
                list = 1;
                sel = 0;
                for(int g = 0; g < groups_of(src); g++)
                    for(int i = 0; i < dst_count(g); i++) if(dst_at(g, i) == matrix[row].dst) sel = g;
                dst_list_show(row, src, -1, sel);
                break;
            }
            if(matrix_pos_h == 1){
                selected_h = !selected_h;
            }else{
                selected_v = 0;
                menuTFTPrintMatrixRowIndicator(selected_v, matrix_pos_v);
            }
            menuTFTSelectMatrixItem(matrix_pos_v, selected_h, matrix_pos_h);
            break;
        case EV_TIMER_REPEATING_FAST:
            if(list) break;
            for(int i = 0; i < matrix_n; i++){              // redrawn when it moved by a pixel
                const matrix_ui_row_t *m = &matrix[matrix_rows[i]];
                if(i > 0 && matrix[matrix_rows[i - 1]].src == m->src) continue;     // (its first row has the bar)
                int cv = m->src >= CV_JACKS && m->dst == MTX_NONE ? 0 : audioCVReading(m->src);      // (an LFO that moves nothing: still)
                if(m->src >= MTX_ENVS && cv) cv = cv > 2048 ? 2 * (cv - 2048) : 0;      // (an envelope: from the left)
                if(cv_shown[i] >= 0 && abs(cv - cv_shown[i]) < 4096 / MATRIX_CV_W) continue;
                cv_shown[i] = cv;
                menuTFTPrintMatrixCV(i, (cv * MATRIX_CV_W + 2048) / 4096);
            }
            break;
        case EV_LONG_PRESS:
            // one step back: release the amount, then the row
            if(selected_h){
                selected_h = 0;
                menuTFTSelectMatrixItem(matrix_pos_v, 0, matrix_pos_h);
                break;
            }
            if(selected_v){
                selected_v = 0;
                matrix_pos_h = 0;
                menuTFTPrintMatrixRowIndicator(selected_v, matrix_pos_v);
                menuTFTSelectMatrixItem(matrix_pos_v, 0, matrix_pos_h);
                break;
            }
            return M_PLAY;
        default:
            break;
    }
    if(draw){
        TH_BROWSER("", 0, 0);
        // a new row, or one that went: the cursor stays with the row, or with its source
        matrix_layout();
        for(int i = matrix_n - 1, own = 0; i >= 0; i--){
            if(matrix_rows[i] == row) matrix_pos_v = i, own = 1;
            else if(!own && matrix[matrix_rows[i]].src == src) matrix_pos_v = i;
        }
        menuTFTMatrixShow(matrix_pos_v, matrix_rows, matrix_n);
        menuTFTPrintMatrixMenu(matrix);
        menuTFTSelectMatrixItem(matrix_pos_v, 0, matrix_pos_h);
        menuTFTPrintMatrixAmount(matrix, PRINT_ALL);
        menuTFTPrintMatrixDestination(matrix);
        if(selected_v) menuTFTPrintMatrixRowIndicator(1, matrix_pos_v);
        for(int i = 0; i < MTX_ROWS; i++) cv_shown[i] = -1;
    }
    return 0;
}

// what a source moves, for its own page: "V1 Cutoff, 50 % (+ 2 more)"; amount: with it. "" if nothing
static const char *source_moves(int src, bool amount, char *s, size_t n){
    int count = 0;
    s[0] = 0;
    for(int i = 0; i < MTX_ROWS; i++){
        if(matrix[i].dst == MTX_NONE || matrix[i].src != src || count++) continue;
        if(amount) snprintf(s, n, "%s, %d %%", matrix_parameter_items[matrix[i].dst], matrix[i].amt);
        else snprintf(s, n, "%s", matrix_parameter_items[matrix[i].dst]);
    }
    if(count > 1) snprintf(s + strlen(s), n - strlen(s), " +%d", count - 1);
    return s;
}

// Effects > Reverb: Clouds' reverb (components/macro_osc/reverb.cc), a send effect
static void reverbDefaults(reverb_data_t *r){
    r->is_active = false;
    r->level = 50;
    r->time = 50;
    r->damping = 30;
    r->diffusion = 70;      // Clouds' 0.625, nearly
    r->send[0] = r->send[1] = 0;
    r->in_send = 0;
}

// row 0 Active, then the values (0 to 100)
static uint8_t *reverb_value(reverb_data_t *r, int row){
    switch(row){
        case 1: return &r->level;
        case 2: return &r->time;
        case 3: return &r->damping;
        case 4: return &r->diffusion;
        case 5: return &r->send[0];
        case 6: return &r->send[1];
        default: return &r->in_send;
    }
}

static void reverbPrint(int row){        // row, or PRINT_ALL
    reverb_data_t *r = &effectData.reverb;
    for(int i = 0; i < n_reverb_menus; i++){
        if(row != PRINT_ALL && row != i) continue;
        char tmp[16];
        if(i == 0) snprintf(tmp, sizeof(tmp), "%s", toggle_items[r->is_active ? 1 : 0]);
        else snprintf(tmp, sizeof(tmp), "%d %%", *reverb_value(r, i));
        menuTFTPrintValueAt(i, tmp);
    }
}

static void reverbDim(void){             // Off: all but Active grey
    menuTFTSetDimRows(reverb_menus, effectData.reverb.is_active ? 0 : ~1u);
}

static int reverb_def_handler(int it_id, int event, void* event_data){
    static int menu_pos = 0;
    static int selected = 0;
    reverb_data_t *r = &effectData.reverb;
    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            reverbDim();
            menuTFTPrintMenu(reverb_menus, &n_reverb_menus);
            menuTFTSelectMenuItem(&menu_pos, selected, reverb_menus, &n_reverb_menus);
            reverbPrint(PRINT_ALL);
            menuTFTPrintPageTitle("Reverb");
            break;
        case EV_FWD:
        case EV_BWD:
            if(!selected){
                menu_pos = (menu_pos + (event == EV_FWD ? 1 : n_reverb_menus - 1)) % n_reverb_menus;
                menuTFTSelectMenuItem(&menu_pos, selected, reverb_menus, &n_reverb_menus);
                break;
            }
            if(menu_pos == 0){
                r->is_active = !r->is_active;
                reverbDim();
                for(int i = 1; i < n_reverb_menus; i++) menuTFTPrintRowLabel(reverb_menus, i);
            }else{
                turn_percent(reverb_value(r, menu_pos), encoderSteps(SID_REVERB) * (event == EV_FWD ? 1 : -1));
            }
            reverbPrint(menu_pos);
            if(menu_pos == 0) menuTFTPrintPageTitle("Reverb");     // row 0's redraw cleared it
            xQueueOverwrite(eff_queue, &effectData);
            break;
        case EV_SHORT_PRESS:
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, reverb_menus, &n_reverb_menus);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, reverb_menus, &n_reverb_menus);
                break;
            }
            return M_EFFECTS;
        default:
            break;
    }
    return 0;
}

static int effects_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_DELAY, M_EXTERNAL_IN, M_REVERB};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0; 
    
    switch(event){

        case EV_ENTERED_MENU:
            menuTFTPrintMenu(effect_menus, &n_effect_menus);
            menuTFTSelectMenuItem(&menu_state_current, 0, effect_menus, &n_effect_menus);
            break;
        case EV_FWD:
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItem(&menu_state_current, 0, effect_menus, &n_effect_menus);
            break;
        case EV_BWD:
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItem(&menu_state_current, 0, effect_menus, &n_effect_menus);
            break;
        case EV_SHORT_PRESS:
            return menu_states[menu_state_current];
            break;
        case EV_LONG_PRESS:
            menu_state_current = 0;
            return M_PLAY;
            break;
        default:
            break;
    }
    return 0;
}

// the Delay page's grey rows
static void delayDim(void){
    const delay_data_t *d = &effectData.delay;
    menuTFTSetDimRows(delay_menus, !d->is_active ? ~1u : d->note ? 1u << 2 : 0);     // in notes: Time shows the ms
}

// an effect that is off: every row but its switch grey
static void effectDim(const char *const *items, bool on){
    menuTFTSetDimRows(items, on ? 0 : ~1u);
}

static int extin_def_handler(int it_id, int event, void* event_data){
    const int menu_items[] = {SID_EXTIN_ACTIVE, SID_EXTIN_VOLUME, SID_EXTIN_PAN, SID_EXTIN_DELAY_SEND, SID_REVERB_SEND};
    ext_in_data_t* extin = &effectData.extInData;
    static int menu_pos = 0;
    static int selected = 0;

    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            effectDim(externel_in_menus, extin->is_active);
            menuTFTPrintMenu(externel_in_menus, &n_externel_in_menus);
            menuTFTSelectMenuItem(&menu_pos, selected, externel_in_menus, &n_externel_in_menus);
            menuTFTPrintExtInValues(&effectData, PRINT_ALL);
            menuTFTPrintPageTitle("External In");
            break;
        case EV_FWD:
        case EV_BWD: {
            if(!selected){
                menu_pos = (menu_pos + (event == EV_FWD ? 1 : n_externel_in_menus - 1)) % n_externel_in_menus;
                menuTFTSelectMenuItem(&menu_pos, selected, externel_in_menus, &n_externel_in_menus);
                break;
            }
            const int steps = encoderSteps(menu_items[menu_pos]);
            if(menu_items[menu_pos] == SID_REVERB_SEND) turn_percent(&effectData.reverb.in_send, event == EV_FWD ? steps : -steps);
            else for(int k = steps; k > 0; k--) (event == EV_FWD ? incExtInValue : decExtInValue)(extin, menu_items[menu_pos]);
            if(menu_pos == 0){       // on or off: the other rows' colour
                effectDim(externel_in_menus, extin->is_active);
                for(int i = 1; i < n_externel_in_menus; i++) menuTFTPrintRowLabel(externel_in_menus, i);
            }
            menuTFTPrintExtInValues(&effectData, menu_pos);
            xQueueOverwrite(eff_queue, &effectData);
            break;
        }
        case EV_SHORT_PRESS:
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, externel_in_menus, &n_externel_in_menus);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, externel_in_menus, &n_externel_in_menus);
                break;
            }
            return M_EFFECTS;
        default:
            break;
    }
    return 0;
}

// the sends into the delay, as its page shows them: V1, V2, In
static uint8_t *delay_send_of(int i){
    return i < 2 ? &data[i].delay_send : &effectData.extInData.delay_send;
}

static void delayPrint(int row){        // row, or PRINT_ALL
    const int sends[3] = {*delay_send_of(0), *delay_send_of(1), *delay_send_of(2)};
    menuTFTPrintDelayValues(&effectData.delay, audioTempo(NULL), sends, row);
}

static int delay_def_handler(int it_id, int event, void* event_data){
    const int menu_items[] = {SID_DELAY_ACTIVE, SID_DELAY_MODE, SID_DELAY_TIME, SID_DELAY_NOTE, SID_DELAY_PAN, SID_DELAY_FEEDBACK, SID_DELAY_VOLUME,
                              SID_DELAY_SENDS, SID_DELAY_SENDS, SID_DELAY_SENDS};
    delay_data_t* delay = &effectData.delay;
    static int menu_pos = 0;
    static int selected = 0;
    static float shown_bpm;

    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            shown_bpm = audioTempo(NULL);
            delayDim();
            menuTFTPrintMenu(delay_menus, &n_delay_menus);
            menuTFTSelectMenuItem(&menu_pos, selected, delay_menus, &n_delay_menus);
            delayPrint(PRINT_ALL);
            menuTFTPrintPageTitle("Delay");
            break;
        case EV_FWD:
        case EV_BWD: {
            if(!selected){
                menu_pos = (menu_pos + (event == EV_FWD ? 1 : n_delay_menus - 1)) % n_delay_menus;
                menuTFTSelectMenuItem(&menu_pos, selected, delay_menus, &n_delay_menus);
                break;
            }
            const int steps = encoderSteps(menu_items[menu_pos]);
            if(menu_items[menu_pos] == SID_DELAY_SENDS){
                const int i = menu_pos - 7;
                turn_percent(delay_send_of(i), event == EV_FWD ? steps : -steps);
                if(i < 2) xQueueOverwrite(i ? v1_queue : v0_queue, (void*) &data[i]);
            }else if(menu_items[menu_pos] == SID_DELAY_NOTE){
                const int n = delay->note + (event == EV_FWD ? 1 : -1);
                if(n < 0 || n >= TEMPO_NOTES) break;
                delay->note = n;
                delayDim();
                menuTFTPrintRowLabel(delay_menus, 2);
                delayPrint(2);
            }else if(menu_items[menu_pos] == SID_DELAY_TIME && delay->note) break;      // (Note says it)
            else for(int k = steps; k > 0; k--) (event == EV_FWD ? incDelayValue : decDelayValue)(delay, menu_items[menu_pos]);
            if(menu_pos == 0){       // on or off: the other rows' colour
                delayDim();
                for(int i = 1; i < n_delay_menus; i++) menuTFTPrintRowLabel(delay_menus, i);
            }
            delayPrint(menu_pos);
            xQueueOverwrite(eff_queue, &effectData);
            break;
        }
        case EV_TIMER_REPEATING_FAST:           // a clock's tempo changed: Time's ms
            if(delay->note && audioTempo(NULL) != shown_bpm){
                shown_bpm = audioTempo(NULL);
                delayPrint(2);
                delayPrint(3);
            }
            break;
        case EV_SHORT_PRESS:
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, delay_menus, &n_delay_menus);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, delay_menus, &n_delay_menus);
                break;
            }
            return M_EFFECTS;
        default:
            break;
    }
    return 0;
}

// Play > Tempo: BPM and Tap (in the preset); a clock at a CV jack: its jack in the CV Matrix (this
// page only says it), its pulses the module's (CONFIG.JSN)
static int clock_pulses = 4;

static int clock_jack(void){            // 3 to 8, 0: none
    for(int i = 2; i < MTX_ROWS; i++) if(matrix[i].dst == MTX_CLOCK) return matrix[i].src + 1;
    return 0;
}

static void tempoDim(void){
    menuTFTSetDimRows(tempo_menus, clock_jack() ? 7u : 3u << 2);
}

static void tempoPrint(int row){        // row, PRINT_ALL, or -1: what changed of the tempo and the clock
    static char shown[4][32];
    char s[4][32];
    int clock;
    const int clock_cv = clock_jack();
    const float bpm = audioTempo(&clock);
    if(clock_cv) snprintf(s[0], sizeof(s[0]), "%.1f", bpm);
    else snprintf(s[0], sizeof(s[0]), "%d", effectData.tempo_bpm);
    snprintf(s[1], sizeof(s[1]), "Press in time");
    if(clock_cv) snprintf(s[2], sizeof(s[2]), "CV %d (%s)", clock_cv, clock == 1 ? "running" : "no clock");
    else snprintf(s[2], sizeof(s[2]), "set in CV Matrix");
    snprintf(s[3], sizeof(s[3]), "%d", clock_pulses);
    for(int i = 0; i < n_tempo_menus; i++){
        if(row == -1 ? strcmp(shown[i], s[i]) == 0 : row != PRINT_ALL && row != i) continue;
        strcpy(shown[i], s[i]);
        menuTFTPrintRowValue(i, s[i]);
    }
}

static void tempo_set(int bpm){
    effectData.tempo_bpm = bpm < TEMPO_MIN ? TEMPO_MIN : bpm > TEMPO_MAX ? TEMPO_MAX : bpm;
    xQueueOverwrite(eff_queue, &effectData);
}

// a press on Tap: the mean of the last (up to 8) presses' distances, from the second one on
static void tempo_tap(void){
    static int64_t at[9];
    static int n;
    const int64_t now = esp_timer_get_time();
    if(n > 0 && now - at[n - 1] > 60000000 / TEMPO_MIN) n = 0;      // a new start
    if(n > 1){          // so far from the others that it is another tempo
        const int64_t mean = (at[n - 1] - at[0]) / (n - 1), d = now - at[n - 1];
        if(d > mean * 3 / 2 || d < mean * 2 / 3){ at[0] = at[n - 1]; n = 1; }
    }
    if(n == 9){ memmove(at, at + 1, 8 * sizeof(at[0])); n = 8; }
    at[n++] = now;
    if(n > 1) tempo_set((int)((60000000LL * (n - 1) + (now - at[0]) / 2) / (now - at[0])));
}

static int tempo_def_handler(int it_id, int event, void* event_data){
    static const uint8_t pulse_items[] = {1, 2, 4, 24};
    static int menu_pos = 0, selected = 0;
    static bool changed, told;      // Pulses a Beat, not saved yet; the card refused it
    const int dir = event == EV_FWD ? 1 : -1;

    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            told = false;
            tempoDim();
            menuTFTPrintMenu(tempo_menus, &n_tempo_menus);
            menuTFTSelectMenuItem(&menu_pos, selected, tempo_menus, &n_tempo_menus);
            tempoPrint(PRINT_ALL);
            menuTFTPrintPageTitle("Tempo");
            break;
        case EV_TIMER_REPEATING_FAST:
            tempoPrint(-1);
            break;
        case EV_FWD:
        case EV_BWD:
            if(!selected){
                menu_pos = (menu_pos + dir + n_tempo_menus) % n_tempo_menus;
                menuTFTSelectMenuItem(&menu_pos, selected, tempo_menus, &n_tempo_menus);
                break;
            }
            if(menu_pos == 0){
                tempo_set(effectData.tempo_bpm + dir * encoderSteps(SID_TEMPO));
                if(clock_jack() == 0) tempoPrint(0);
                break;
            }
            {
                int k = 0;
                while(k < 3 && pulse_items[k] != clock_pulses) k++;
                if(k + dir < 0 || k + dir > 3) break;
                clock_pulses = pulse_items[k + dir];
            }
            changed = true;
            audioClockPulses(clock_pulses);
            tempoPrint(3);
            break;
        case EV_SHORT_PRESS:
            if(menu_pos == 1){
                tempo_tap();
                if(clock_jack() == 0) tempoPrint(0);
                break;
            }
            if(menu_pos == 2) break;    // (set in the CV Matrix)
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, tempo_menus, &n_tempo_menus);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, tempo_menus, &n_tempo_menus);
                break;
            }
            if(changed && !storeClock(clock_pulses) && !told){
                told = true;            // (used until the module is switched off; the next one leaves)
                menuTFTPrintLine(n_tempo_menus + 1, "Pulses not saved: the card cannot be written", 1);
                break;
            }
            changed = told;             // (tried again when the page is left the next time)
            return M_PLAY;
        default:
            break;
    }
    return 0;
}

// Play > Envelopes: a row for each, with its times and what it moves (in the CV Matrix)
static int env_at;              // the one whose page is open
static int env_from;            // the page it was opened from

static int envs_def_handler(int it_id, int event, void* event_data){
    static char text[ENVS][20];
    static const char *names[ENVS];
    static const int count = ENVS;
    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) env_at = 0; }
            for(int k = 0; k < ENVS; k++) names[k] = source_name(MTX_ENVS + k, text[k], sizeof(text[k]));
            menuTFTPrintMenu(names, &count);
            menuTFTSelectMenuItem(&env_at, 0, names, &count);
            for(int k = 0; k < ENVS; k++){
                char s[48];
                if(!source_moves(MTX_ENVS + k, true, s, sizeof(s))[0]) snprintf(s, sizeof(s), "moves nothing");
                menuTFTPrintValueFit(k, s);
            }
            break;
        case EV_FWD:
        case EV_BWD:
            env_at = (env_at + (event == EV_FWD ? 1 : ENVS - 1)) % ENVS;
            menuTFTSelectMenuItem(&env_at, 0, names, &count);
            break;
        case EV_SHORT_PRESS:
            env_from = M_ENVS;
            return M_ADSR;
        case EV_LONG_PRESS: return M_PLAY;
        default: break;
    }
    return 0;
}

// the first envelope on a voice's Volume, -1: none
static int voice_env(int vid, int *n){
    int first = -1;
    *n = 0;
    for(int i = 0; i < MTX_ROWS; i++){
        if(matrix[i].src < MTX_ENVS || matrix[i].dst != (vid ? MTX_V1_VOLUME : MTX_V0_VOLUME)) continue;
        if((*n)++ == 0) first = matrix[i].src - MTX_ENVS;
    }
    return first;
}

// Voice > Envelope: which it is; its page, or the list if there is none
static void voiceEnvelope(int vid){
    int n;
    char s[36];
    const int k = voice_env(vid, &n);
    if(k < 0) snprintf(s, sizeof(s), "none on Volume");
    else if(n > 1) snprintf(s, sizeof(s), "Envelope %d +%d", k + 1, n - 1);
    else snprintf(s, sizeof(s), "Envelope %d", k + 1);
    menuTFTPrintVoiceEnvelope(s);
}

static int voiceEnvelopeOpen(int vid){
    int n;
    const int k = voice_env(vid, &n);
    if(k < 0) return M_ENVS;
    env_at = k;
    env_from = M_VOICE;
    return M_ADSR;
}

enum { ENV_ROW_ATTACK, ENV_ROW_DECAY, ENV_ROW_SUSTAIN, ENV_ROW_RELEASE, ENV_ROW_TRIGGER, ENV_ROW_MOVES };

static void envPrint(int row){          // or PRINT_ALL
    const env_data_t *d = &effectData.env[env_at];
    char s[48];
    for(int i = 0; i < n_adsr_menus; i++){
        if(row != PRINT_ALL && row != i) continue;
        switch(i){
            case ENV_ROW_ATTACK: snprintf(s, sizeof(s), "%d ms", d->attack); break;
            case ENV_ROW_DECAY: snprintf(s, sizeof(s), "%d ms", d->decay); break;
            case ENV_ROW_SUSTAIN: snprintf(s, sizeof(s), "%d %%", d->sustain); break;
            case ENV_ROW_RELEASE: snprintf(s, sizeof(s), "%d ms", d->release); break;
            case ENV_ROW_TRIGGER: snprintf(s, sizeof(s), "%s", env_trigger_name(d->trigger)); break;
            default: if(!source_moves(MTX_ENVS + env_at, true, s, sizeof(s))[0]) snprintf(s, sizeof(s), "set in CV Matrix");
        }
        if(i == 0) menuTFTPrintRowValue(i, s);      // (the title is beside it)
        else menuTFTPrintValueFit(i, s);
    }
}

static int adsr_def_handler(int it_id, int event, void* event_data){
    static int menu_pos = 0, selected = 0;
    env_data_t *d = &effectData.env[env_at];
    const int dir = event == EV_FWD ? 1 : -1;
    char s[20];
    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            menuTFTSetDimRows(adsr_menus, 1u << ENV_ROW_MOVES);
            menuTFTPrintADSRMenu();
            menuTFTSelectMenuItem(&menu_pos, selected, adsr_menus, &n_adsr_menus);
            envPrint(PRINT_ALL);
            menuTFTPrintPageTitle(source_name(MTX_ENVS + env_at, s, sizeof(s)));
            menuTFTInitAdsrCurve();
            menuTFTPrintADSRCurve(d);
            break;
        case EV_FWD:
        case EV_BWD:
            if(!selected){
                menu_pos = (menu_pos + dir + n_adsr_menus) % n_adsr_menus;
                menuTFTSelectMenuItem(&menu_pos, selected, adsr_menus, &n_adsr_menus);
                break;
            }
            switch(menu_pos){
                case ENV_ROW_ATTACK: d->attack = env_ms_step(d->attack, dir * encoderSteps(SID_ATTACK)); break;
                case ENV_ROW_DECAY: d->decay = env_ms_step(d->decay, dir * encoderSteps(SID_DECAY)); break;
                case ENV_ROW_SUSTAIN: turn_percent(&d->sustain, dir * encoderSteps(SID_SUSTAIN)); break;
                case ENV_ROW_RELEASE: d->release = env_ms_step(d->release, dir * encoderSteps(SID_RELEASE)); break;
                default: d->trigger = (d->trigger + dir + ENV_TRIGGERS) % ENV_TRIGGERS;
            }
            envPrint(menu_pos);
            if(menu_pos < ENV_ROW_TRIGGER) menuTFTPrintADSRCurve(d);
            xQueueOverwrite(eff_queue, &effectData);
            break;
        case EV_SHORT_PRESS:
            if(menu_pos == ENV_ROW_MOVES) break;        // (set in the CV Matrix)
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, adsr_menus, &n_adsr_menus);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, adsr_menus, &n_adsr_menus);
                break;
            }
            return env_from;
        default:
            break;
    }
    return 0;
}

// Play > LFOs: a row for each, with its speed and what it moves (in the CV Matrix)
static int lfo_at;              // the one whose page is open

static void lfo_speed_text(const lfo_data_t *d, char *s, size_t n){
    if(!d->clocked) snprintf(s, n, d->hz100 < 1000 ? "%d.%02d Hz" : "%d.%d Hz", d->hz100 / 100, d->hz100 < 1000 ? d->hz100 % 100 : d->hz100 % 100 / 10);
    else snprintf(s, n, "%s", lfo_div_name(d->div));
}

static int lfos_def_handler(int it_id, int event, void* event_data){
    static char text[LFOS][20];
    static const char *names[LFOS];
    static const int count = LFOS;
    char s[48], speed[16];
    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) lfo_at = 0; }
            for(int k = 0; k < LFOS; k++) names[k] = source_name(CV_JACKS + k, text[k], sizeof(text[k]));
            menuTFTPrintMenu(names, &count);
            menuTFTSelectMenuItem(&lfo_at, 0, names, &count);
            for(int k = 0; k < LFOS; k++){
                char moves[28];
                source_moves(CV_JACKS + k, false, moves, sizeof(moves));
                lfo_speed_text(&effectData.lfo[k], speed, sizeof(speed));
                snprintf(s, sizeof(s), "%s%s%s", speed, moves[0] ? ", " : "", moves);
                menuTFTPrintValueFit(k, s);
            }
            break;
        case EV_FWD:
        case EV_BWD:
            lfo_at = (lfo_at + (event == EV_FWD ? 1 : LFOS - 1)) % LFOS;
            menuTFTSelectMenuItem(&lfo_at, 0, names, &count);
            break;
        case EV_SHORT_PRESS: return M_LFO;
        case EV_LONG_PRESS: return M_PLAY;
        default: break;
    }
    return 0;
}

enum { LFO_ROW_SHAPE, LFO_ROW_WIDTH, LFO_ROW_RANGE, LFO_ROW_BY, LFO_ROW_SPEED, LFO_ROW_PHASE, LFO_ROW_CHANCE, LFO_ROW_RESTART, LFO_ROW_LEVEL, LFO_ROW_MOVES };

static void lfoDimRows(const lfo_data_t *d){
    menuTFTSetDimRows(lfo_menus, 1u << LFO_ROW_MOVES | (d->shape == LFO_SQUARE ? 0 : 1u << LFO_ROW_WIDTH));
}

static void lfoPrint(int row){          // or PRINT_ALL
    const lfo_data_t *d = &effectData.lfo[lfo_at];
    char s[48];
    for(int i = 0; i < n_lfo_menus; i++){
        if(row != PRINT_ALL && row != i) continue;
        switch(i){
            case LFO_ROW_SHAPE: snprintf(s, sizeof(s), "%s", lfo_shape_name(d->shape)); break;
            case LFO_ROW_WIDTH: snprintf(s, sizeof(s), "%d %%", d->width); break;
            case LFO_ROW_CHANCE: snprintf(s, sizeof(s), "%d %%", d->chance); break;
            case LFO_ROW_LEVEL: snprintf(s, sizeof(s), "%d %%", d->level); break;
            case LFO_ROW_RANGE: snprintf(s, sizeof(s), "%s", d->unipolar ? "Unipolar (+)" : "Bipolar (-/+)"); break;
            case LFO_ROW_BY: snprintf(s, sizeof(s), "%s", d->clocked ? "Clock (Tempo)" : "Hz"); break;
            case LFO_ROW_SPEED: {
                lfo_speed_text(d, s, sizeof(s));
                const int beats = (int)lfo_div_beats(d->div);
                if(d->clocked && beats > 1) snprintf(s + strlen(s), sizeof(s) - strlen(s), " (%d beats)", beats);
                else if(d->clocked && beats == 1) snprintf(s + strlen(s), sizeof(s) - strlen(s), " (1 beat)");
                else if(d->clocked) snprintf(s + strlen(s), sizeof(s) - strlen(s), " (%d a beat)", (int)(1.0f / lfo_div_beats(d->div) + 0.5f));
                break;
            }
            case LFO_ROW_PHASE: snprintf(s, sizeof(s), "%d deg", d->phase * LFO_PHASE_DEG); break;
            case LFO_ROW_RESTART:
                if(d->restart) snprintf(s, sizeof(s), "Trigger %d", d->restart);
                else snprintf(s, sizeof(s), "Off");
                break;
            default:
                if(!source_moves(CV_JACKS + lfo_at, true, s, sizeof(s))[0]) snprintf(s, sizeof(s), "set in CV Matrix");
        }
        if(i == LFO_ROW_SHAPE) menuTFTPrintRowValue(i, s);      // (the title is beside it)
        else menuTFTPrintValueFit(i, s);
    }
}

static int lfo_def_handler(int it_id, int event, void* event_data){
    static int menu_pos = 0, selected = 0;
    lfo_data_t *d = &effectData.lfo[lfo_at];
    const int dir = event == EV_FWD ? 1 : -1;
    char s[20];
    switch(event){
        case EV_ENTERED_MENU:
            { static unsigned seen; if(place_forgotten(&seen)) menu_pos = 0; }
            lfoDimRows(d);
            menuTFTPrintMenu(lfo_menus, &n_lfo_menus);
            menuTFTSelectMenuItem(&menu_pos, selected, lfo_menus, &n_lfo_menus);
            lfoPrint(PRINT_ALL);
            menuTFTPrintPageTitle(source_name(CV_JACKS + lfo_at, s, sizeof(s)));
            break;
        case EV_FWD:
        case EV_BWD:
            if(!selected){
                menu_pos = (menu_pos + dir + n_lfo_menus) % n_lfo_menus;
                menuTFTSelectMenuItem(&menu_pos, selected, lfo_menus, &n_lfo_menus);
                break;
            }
            switch(menu_pos){
                case LFO_ROW_SHAPE: {
                    const bool square = d->shape == LFO_SQUARE;
                    d->shape = (d->shape + dir + LFO_SHAPES) % LFO_SHAPES;
                    if(square != (d->shape == LFO_SQUARE)){     // Width: dim or not
                        lfoDimRows(d);
                        menuTFTPrintMenu(lfo_menus, &n_lfo_menus);
                        menuTFTSelectMenuItem(&menu_pos, selected, lfo_menus, &n_lfo_menus);
                        lfoPrint(PRINT_ALL);
                        menuTFTPrintPageTitle(source_name(CV_JACKS + lfo_at, s, sizeof(s)));
                    }
                    break;
                }
                case LFO_ROW_WIDTH:
                case LFO_ROW_CHANCE: {
                    const bool w = menu_pos == LFO_ROW_WIDTH;
                    const int v = (w ? d->width : d->chance) + dir * encoderSteps(SID_LFO_PERCENT);
                    if(w) d->width = v < 1 ? 1 : v > 99 ? 99 : v;
                    else d->chance = v < 0 ? 0 : v > 100 ? 100 : v;
                    break;
                }
                case LFO_ROW_LEVEL: turn_percent(&d->level, dir * encoderSteps(SID_LFO_PERCENT)); break;
                case LFO_ROW_RANGE: d->unipolar = !d->unipolar; break;
                case LFO_ROW_BY: d->clocked = !d->clocked; lfoPrint(LFO_ROW_SPEED); break;
                case LFO_ROW_SPEED:             // clockwise: faster, by either
                    if(!d->clocked) d->hz100 = lfo_hz_step(d->hz100, dir * encoderSteps(SID_LFO_HZ));
                    else if(d->div - dir >= 0 && d->div - dir < LFO_DIVS) d->div -= dir;
                    break;
                case LFO_ROW_PHASE:             // goes round
                    d->phase = (d->phase + dir * encoderSteps(SID_LFO_PHASE) + LFO_PHASES) % LFO_PHASES;
                    break;
                default: d->restart = (d->restart + dir + 3) % 3;
            }
            lfoPrint(menu_pos);
            xQueueOverwrite(eff_queue, &effectData);
            break;
        case EV_SHORT_PRESS:
            if(menu_pos == LFO_ROW_MOVES) break;        // (set in the CV Matrix)
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, lfo_menus, &n_lfo_menus);
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, lfo_menus, &n_lfo_menus);
                break;
            }
            return M_LFOS;
        default:
            break;
    }
    return 0;
}

// Slot > Freesound / User: the sounds in a list, with what is known about the selected one
// below it. A press puts it in the slot, a long press goes back with the slot unchanged.
static struct { names_t ids, labels; int sel, slot; bool fs; } sl;

// a Freesound sound's title; for a user sound its name
static void slot_list_load(bool fs){
    namesFree(&sl.ids);
    namesFree(&sl.labels);
    sl.fs = fs;
    if(!fs){
        namesFromDir(&sl.ids, "/sdcard/usr");
        return;
    }
    list_t *l = list_create();
    getFilesInDir(l, "/sdcard/POOL", ".MP3");
    for(list_item_t *li = list_get_item(l, 0); li != NULL; li = li->next) namesAdd(&sl.ids, li->value);
    list_free(l);
    if(sl.ids.count) qsort(sl.ids.items, sl.ids.count, sizeof(char *), namesCmp);
    for(int i = 0; i < sl.ids.count; i++){
        char title[96];
        poolTitle(sl.ids.items[i], title, sizeof(title));
        namesAdd(&sl.labels, title[0] ? title : sl.ids.items[i]);
    }
    if(sl.labels.count != sl.ids.count) return;     // (no memory: the list shows the ids)
    for(int i = 1; i < sl.ids.count; i++)           // by title
        for(int k = i; k > 0 && strcasecmp(sl.labels.items[k - 1], sl.labels.items[k]) > 0; k--){
            char *t = sl.labels.items[k]; sl.labels.items[k] = sl.labels.items[k - 1]; sl.labels.items[k - 1] = t;
            t = sl.ids.items[k]; sl.ids.items[k] = sl.ids.items[k - 1]; sl.ids.items[k - 1] = t;
        }
}

static const char *json_text(const cJSON *o, const char *key){
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

// the licence of a Freesound sound, from its creativecommons.org address
static const char *licence_name(const char *url){
    if(strstr(url, "/zero/")) return "CC0";
    if(strstr(url, "/by-nc/")) return "CC BY-NC";
    if(strstr(url, "/by/")) return "CC BY";
    if(strstr(url, "sampling+")) return "Sampling+";
    return "";
}

static void slot_list_show(void){
    char title[56], path[96], more[3][128] = {"", "", ""};
    const char *id = sl.ids.items[sl.sel];
    snprintf(title, sizeof(title), "Voice %d, sound %d of %d", sl.slot + 1, sl.sel + 1, sl.ids.count);
    snprintf(path, sizeof(path), sl.fs ? "/sdcard/POOL/%s.JSN" : "/sdcard/usr/%s.JSN", id);
    cJSON *info = readJSONFileAsCJSON(path);
    // who, how long, licence
    char secs[24] = "";
    struct stat st;
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(info, "duration");
    double sec = cJSON_IsNumber(d) ? d->valuedouble : 0.0;
    if(!sl.fs){
        snprintf(path, sizeof(path), "/sdcard/usr/%s.RAW", id);
        if(stat(path, &st) == 0) sec = st.st_size / (44100.0 * 4);
    }
    if(sec > 0.0) snprintf(secs, sizeof(secs), "%.2f s", sec < 99999.0 ? sec : 99999.0);
    if(sl.fs) snprintf(more[0], sizeof(more[0]), "%s  by %.24s  %s", secs, json_text(info, "username"),
                       licence_name(json_text(info, "license")));
    else snprintf(more[0], sizeof(more[0]), "%s", secs);
    // the description, then the tags; what is empty is left out
    int n = 1;
    if(json_text(info, "description")[0]) snprintf(more[n++], sizeof(more[0]), "%s", json_text(info, "description"));
    parseJSONAudioTags(info);
    if(json_text(info, "tags_s")[0]) snprintf(more[n++], sizeof(more[0]), "%s", json_text(info, "tags_s"));
    cJSON_Delete(info);
    const char *const lines[3] = {more[0], more[1], more[2]};
    menuTFTPrintNameListInfo(title, (const char *const *)(sl.fs && sl.labels.count == sl.ids.count ? sl.labels.items : sl.ids.items), sl.ids.count, sl.sel, lines);
    TH_BROWSER(id, sl.sel, sl.ids.count);
}

static void slot_list_free(void){
    namesFree(&sl.ids);
    namesFree(&sl.labels);
}

// Settings > Preview on: the highlighted sound plays (its first seconds, mixed into the output
// as the Rec editor's slice player does, so the slot keeps its own sound) once turning has
// stopped for a moment; a Freesound sound only once it has been decoded (used in a slot)
#define SL_PREVIEW_WAIT_US 250000
#define SL_PREVIEW_FRAMES  (3 * 44100)
static int sl_preview_sel = -1;         // the row to play, waiting for the turning to stop
static int64_t sl_preview_at;

static void slot_list_preview(void){
    char path[48];
    sl_preview_sel = -1;
    if(sl.sel < 0 || sl.sel >= sl.ids.count) return;
    const char *id = sl.ids.items[sl.sel];
    if(sl.fs){
        if(web_decoding || mp3NeedsConversion(id)) return;     // (none yet, or at the old rate)
        snprintf(path, sizeof(path), "/RAW/%s.RAW", id);
    }else snprintf(path, sizeof(path), "/USR/%s.RAW", id);
    if(preview_play_file(path, 0, SL_PREVIEW_FRAMES) != 0) ESP_LOGI("UI", "Preview: cannot play %s", path);
}

static int slot_list_handler(bool fs, int event){
    char buf[96];
    switch(event){
        case EV_ENTERED_MENU: {
            sl.slot = (int) _state_data;
            sl.sel = 0;
            sl_preview_sel = -1;
            slot_list_load(fs);
            if(sl.ids.count == 0){
                if(fs) menuTFTPrintMessage("No Freesound sounds yet", "Find some: main menu > Get,", "or the module's web page");
                else menuTFTPrintMessage("No sounds of your own yet", "Record one: main menu > Rec,", "or upload one on the web page");
                TH_BROWSER("", 0, 0);
                break;
            }
            // on the slot's sound
            cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
            const char *now = json_text(cJSON_GetArrayItem(cJSON_GetObjectItem(cfg, "slots"), sl.slot), "name");
            for(int i = 0; i < sl.ids.count; i++) if(strcasecmp(sl.ids.items[i], now) == 0) sl.sel = i;
            cJSON_Delete(cfg);
            slot_list_show();
            break;
        }
        case EV_FWD:
        case EV_BWD:
            if(sl.ids.count == 0) break;
            sl.sel = (sl.sel + (event == EV_FWD ? 1 : sl.ids.count - 1)) % sl.ids.count;
            slot_list_show();
            if(preview_on){
                preview_stop();
                sl_preview_sel = sl.sel;
                sl_preview_at = esp_timer_get_time();
            }
            break;
        case EV_TIMER_REPEATING_FAST:
            if(sl_preview_sel >= 0 && esp_timer_get_time() - sl_preview_at >= SL_PREVIEW_WAIT_US) slot_list_preview();
            break;
        case EV_SHORT_PRESS: {
            sl_preview_sel = -1;
            preview_release();
            if(sl.ids.count == 0) return slot_back();
            char id[USR_NAME_MAX + 1];
            snprintf(id, sizeof(id), "%s", sl.ids.items[sl.sel]);
            if(fs && web_decoding){
                menuTFTPrintMessage("Still decoding a sound", "for the web page: try again soon", "long press: back");
                break;
            }
            if(!slot_store(sl.slot, fs, id)){
                menuTFTPrintMessage("The card cannot be written", "long press: back", NULL);
                break;
            }
            slot_list_free();
            menuTFTFlushMenuDataRect();
            if(data[sl.slot].macro.source != VOICE_SOURCE_SAMPLE){      // chosen to be heard
                data[sl.slot].macro.source = VOICE_SOURCE_SAMPLE;
                xQueueOverwrite(sl.slot ? v1_queue : v0_queue, (void*) &data[sl.slot]);
            }
            if(!fs) return slot_back();
            snprintf(buf, sizeof(buf), "/sdcard/RAW/%s.RAW", id);
            if(fileExists(buf) != 0){
                if(!mp3NeedsConversion(id)) return slot_back();
                // decoded before sample rate conversion existed: decode again, and a voice
                // still playing the old RAW must let go of it first
                snprintf(buf, sizeof(buf), "/RAW/%s.RAW", id);
                releaseAudioFile(buf);
            }
            _state_data = strdup(id);
            return M_SLOT_DECODING;
        }
        case EV_LONG_PRESS:
            sl_preview_sel = -1;
            preview_release();
            slot_list_free();
            menuTFTFlushMenuDataRect();
            return slot_back();
        default:
            break;
    }
    return 0;
}

static int filebrowser_def_handler(int it_id, int event, void* event_data){
    return slot_list_handler(true, event);
}

static int userfilebrowser_def_handler(int it_id, int event, void* event_data){
    return slot_list_handler(false, event);
}

static int decoding_def_handler(int it_id, int event, void* event_data){
    static char *id; 
    switch(event){
        case EV_ENTERED_MENU:
            id = (char*) _state_data;
            menuTFTPrintDecoding();
            menuTFTUpdateProgress("Decoding", 0);
            if(!decodeMP3File(id)){         // (no memory for it now: the slot has no sound yet)
                free(_state_data);
                _state_data = NULL;
                return slot_back();
            }
            break;
        case EV_DECODING_PROGRESS:
            menuTFTUpdateProgress("Decoding", (int) event_data);
            break;
        case EV_DECODING_DONE:
            free(_state_data);
            _state_data = NULL;
            return slot_back();
            break;
        default:
            break;
    }

    return 0; // remain in current menu
}

static int browse_user_def_handler(int it_id, int event, void* event_data){
    switch(event){
        case EV_ENTERED_MENU:
            menuTFTPrintUserFileMenu();
            setRestAPIUserReceiveOn();
            break;
        case EV_DECODING_PROGRESS:
            menuTFTUpdateProgress("User upload", (int)event_data);
            break;
        case EV_LONG_PRESS:
            setRestAPIUserReceiveOff();
            menuTFTFlushMenuDataRect();
            return M_BROWSE;
        case EV_DECODING_DONE:
            break;
        default:
            break;
    }

    return 0; // remain in current menu
}

// query entered on the Tag / Text input screen, used by the search results screen
static char search_query[FREESOUND_QUERY_MAX + 1];
static bool search_by_tag = false;

// Tag and Text search: enter a tag or search text, then show the results
static int browse_query_def_handler(int it_id, int event, void* event_data){
    // (it_id is the page left when this one is entered: the page in use decides)
    const bool by_tag = _ms->active_item->id == M_BROWSE_TAG;
    static char input[24 + 1];      // fits on one line of the results screen

    switch(event){
        case EV_ENTERED_MENU:
            bzero(input, sizeof(input));
            // tags are single words, so no space for them
            te_begin(by_tag ? "Enter tag:" : "Enter search text:",
                     by_tag ? "abcdefghijklmnopqrstuvwxyz0123456789-" : "abcdefghijklmnopqrstuvwxyz0123456789 -",
                     input, sizeof(input) - 1);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    return M_BROWSE;
                case TE_SAVE:
                    if(input[0] == 0){
                        te_message("Empty: type something, or Cancel", 1);
                        break;
                    }
                    snprintf(search_query, sizeof(search_query), "%s", input);
                    search_by_tag = by_tag;
                    return M_BROWSE_TAG_RESULTS;
                default:
                    break;
            }
            break;
        case EV_LONG_PRESS:
            return M_BROWSE;
        default:
            break;
    }

    return 0; // remain in current menu
}

// search results: turn to select, press to download the sound, long press to go back
static int browse_search_results_def_handler(int it_id, int event, void* event_data){
    static list_t *results = NULL;
    static int shown = 0, item = 0;
    static bool busy = false;
    char line[FREESOUND_QUERY_MAX + 48];

    switch(event){
        case EV_ENTERED_MENU:
            if(results != NULL) list_free(results);
            results = NULL;
            shown = item = 0;
            busy = true;
            snprintf(line, sizeof(line), "Searching %s '%s'...", search_by_tag ? "tag" : "for", search_query);
            menuTFTPrintMessage(line, "long press: back", NULL);
            freesoundStartSearch(search_query, search_by_tag);
            break;
        case EV_FREESND_SEARCH_DONE:
            if(!busy) break;           // a search we already left
            busy = false;
            results = freesoundTakeSearchResults();
            if((int)event_data < 0 || results == NULL){
                snprintf(line, sizeof(line), "Search failed: %s", freesoundSearchError());
                menuTFTPrintMessage(line, "long press: back", NULL);
            }else if(results->count == 0){
                menuTFTPrintMessage("No sounds found", "long press: back", NULL);
            }else{
                shown = menuTFTPrintSearchResults(results);
                item = 0;
            }
            break;
        case EV_FWD:
            if(shown > 0) item = menuTFTHighlightNextEl();
            break;
        case EV_BWD:
            if(shown > 0) item = menuTFTHighlightPrevEl();
            break;
        case EV_SHORT_PRESS: {
            if(shown <= 0 || item < 0 || item >= shown) break;
            freesound_result_t *r = (freesound_result_t*)list_get_item(results, item)->value;
            char *id = calloc(16, 1);
            if(id == NULL) break;
            snprintf(id, 16, "%d", r->id);
            list_free(results);
            results = NULL;
            shown = 0;
            _state_data = id;          // freed by the download screen
            return M_BROWSE_ID_RESULT;
        }
        case EV_LONG_PRESS:
            busy = false;
            if(results != NULL) list_free(results);
            results = NULL;
            shown = 0;
            menuTFTFlushMenuDataRect();
            return M_BROWSE;
        default:
            break;
    }

    return 0; // remain in current menu
}

static int browse_id_res_def_handler(int it_id, int event, void* event_data){
    static int isBusy = 1;
    char *id = (char*) _state_data;
    switch(event){
        case EV_ENTERED_MENU:
            isBusy = 1;
            freesoundGetInstance(id);
            break;
        case EV_PROGRESS_UPDATE:
            menuTFTUpdateProgress("Download", (int)event_data);
            break;
        case EV_FREESND_MP3_COMPLETE:
            ESP_LOGI("Menu", "Got Freesound MP3 complete!");
            isBusy = false;
            // stays up until a press, so the result isn't missed
            menuTFTPrintMessage("Saved to the sound pool.", "Use it in Play > Voice > Sound.", "Press to continue");
            break;
        case EV_FREESND_NOT_FOUND: {
            freesound_dl_status_t st;
            freesoundGetDownloadStatus(&st);
            isBusy = false;
            menuTFTPrintMessage("Download failed:", st.message[0] ? st.message : "unknown error", "Press to continue");
            break;
        }
        case EV_SHORT_PRESS:
        case EV_LONG_PRESS:
            if(isBusy) break;
            free(_state_data);
            _state_data = NULL;
            menuTFTFlushMenuDataRect();
            return M_BROWSE;
            break;
        default:
            break;
    }

    return 0; // remain in current menu
}

static int browse_id_def_handler(int it_id, int event, void* event_data){
    static char num_s[11];      // up to 10 digits
    char *buf;

    switch(event){
        case EV_ENTERED_MENU:
            bzero(num_s, sizeof(num_s));
            te_begin("Enter sound ID:", "0123456789", num_s, sizeof(num_s) - 1);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    return M_BROWSE;
                case TE_SAVE:
                    if(num_s[0] == 0){
                        te_message("Empty: type a number, or Cancel", 1);
                        break;
                    }
                    buf = strdup(num_s);
                    if(buf == NULL) break;
                    _state_data = buf;
                    return M_BROWSE_ID_RESULT;
                default:
                    break;
            }
            break;
        case EV_LONG_PRESS:
            return M_BROWSE;
        default:
            break;
    }

    return 0; // remain in current menu
}

static int preset_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_PRESET_P, M_PRESET_B};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0;
    
    switch(event){
        case EV_ENTERED_MENU:
            //ESP_LOGI("PRESET", "Entered preset top level menu");
            menuTFTPrintMenuH(preset_menus, &n_preset_menus);
            menuTFTSelectMenuItemH(&menu_state_current, 0, preset_menus, &n_preset_menus);
            break;
        case EV_FWD:
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItemH(&menu_state_current, 0, preset_menus, &n_preset_menus);
            break;
        case EV_BWD:
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItemH(&menu_state_current, 0, preset_menus, &n_preset_menus);
            break;
        case EV_SHORT_PRESS:
            return menu_states[menu_state_current];
            break;
        case EV_LONG_PRESS:
            menu_state_current = 0;
            savePresetConfig(current_preset_name, current_bank);
            menuTFTFlushMenuDataRect();
            return M_MAIN;
            break;
        default:
            break;
    }
    
    return 0; // remain in current menu
}

static int typeselect_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_SLOT_FILEBROWSER, M_SLOT_USER};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0;
    
    switch(event){
        case EV_ENTERED_MENU: {     // on the kind the voice has
            char path[96];
            uint32_t size;
            menu_state_current = audioVoiceFile((int) _state_data, path, sizeof(path), &size) != 0 || strncasecmp(path, "/RAW/", 5) != 0;
            menuTFTPrintMenuH(slot_menus, &n_slot_menus);
            menuTFTSelectMenuItemH(&menu_state_current, 0, slot_menus, &n_slot_menus);
            break;
        }
        case EV_FWD:
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItemH(&menu_state_current, 0, slot_menus, &n_slot_menus);
            break;
        case EV_BWD:
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItemH(&menu_state_current, 0, slot_menus, &n_slot_menus);
            break;
        case EV_SHORT_PRESS:
            return menu_states[menu_state_current];
            break;
        case EV_LONG_PRESS:
            menu_state_current = 0;
            menuTFTFlushMenuDataRect();
            return slot_back();
            break;
        default:
            break;
    }
    
    return 0; // remain in current menu
}

// The lists of presets and banks are read when the timer of the press that opened the page
// ends (UI_LIST_MS after it at the latest), or by a press that comes before it.
static void load_preset_list(cJSON **root, cJSON **bank){
    if(*root != NULL) return;
    *root = getBankRoot(current_bank);
    *bank = cJSON_GetObjectItemCaseSensitive(*root, "bank");
    if(*root == NULL) menuTFTPrintInputError("Error reading bank file");
    else menuTFTPrintPresetList(*bank, PRINT_FAST);
}

// The banks on the card, by name: saving one gives its file a new place in the directory
static list_t *read_banks(void){
    list_t *l = list_create();
    getFilesInDir(l, "/sdcard/banks", ".JSN");
    for(list_item_t *a = list_get_item(l, 0); a != NULL; a = a->next)       // (a handful)
        for(list_item_t *b = a->next; b != NULL; b = b->next)
            if(strcasecmp(b->value, a->value) < 0){
                void *v = a->value;
                a->value = b->value;
                b->value = v;
            }
    return l;
}

static void load_bank_list(list_t **file_list){
    if(*file_list != NULL) return;
    *file_list = read_banks();
    menuTFTPrintBankList(*file_list, PRINT_FAST);
}

// Preset and Banks: a question in place of the list before something is lost. It starts on
// No; turning chooses, a press answers, a long press is No.
static bool ask_open, ask_yes, ask_note;       // ask_note: only a message, any action closes it
static char ask_text[48], ask_do[48];

static void ask_show(void){
    char yes[56];
    snprintf(yes, sizeof(yes), "Yes, %s", ask_do);
    menuTFTPrintLine(3, ask_text, 1);       // rows 3-5: the list's first
    if(ask_note){
        menuTFTPrintLine(4, ask_do, 0);
        TH_BROWSER(ask_text, 0, 0);
        return;
    }
    menuTFTPrintChoice(4, "No", !ask_yes);
    menuTFTPrintChoice(5, yes, ask_yes);
    TH_BROWSER(ask_text, ask_yes, 2);
}

static void ask(const char *what, const char *name, const char *yes){
    snprintf(ask_text, sizeof(ask_text), name[0] ? "%s %s?" : "%s%s?", what, name);
    snprintf(ask_do, sizeof(ask_do), "%s", yes);
    ask_open = true;
    ask_yes = ask_note = false;
    menuTFTPrintPresetList(NULL, PRINT_CLEAR);
    ask_show();
}

// why something was not done, in place of the list until the next action
static void ask_tell(const char *what, const char *how){
    menuTFTScrollStop();
    menuTFTListForget();
    snprintf(ask_text, sizeof(ask_text), "%s", what);
    snprintf(ask_do, sizeof(ask_do), "%s", how);
    ask_open = ask_note = true;
    ask_yes = false;
    menuTFTPrintPresetList(NULL, PRINT_CLEAR);
    ask_show();
}

// an event while the question is open: -1 still open, else answered: 1 yes, 0 no
static int ask_event(int event){
    switch(event){
        case EV_FWD:
        case EV_BWD:
            if(ask_note){
                ask_open = false;
                TH_BROWSER("", 0, 0);
                return 0;
            }
            ask_yes = event == EV_FWD;
            ask_show();
            return -1;
        case EV_SHORT_PRESS:
        case EV_LONG_PRESS:
            ask_open = false;
            TH_BROWSER("", 0, 0);
            return event == EV_SHORT_PRESS && ask_yes;
        default:
            return -1;
    }
}

// changes that loading a preset would lose: not right after a Reset, which was confirmed
static bool changes_to_lose(void){
    return menuPresetUnsaved() && settings_hash() != reset_hash;
}

static bool load_sounds(const cJSON *preset, int *missing, char *name, size_t name_sz);

// a preset of current_bank: its sounds, then its settings. false: a sound is missing or was not
// stored; load_said and load_how tell
static char load_said[48];
static const char *load_how;

static bool load_preset(cJSON *preset){
    int missing;
    char name[24];
    const bool stored = load_sounds(preset, &missing, name, sizeof(name));
    loadParams(preset);
    const bool kept = savePresetConfig(current_preset_name, current_bank);     // the one in use after a restart
    if(stored && !missing && kept) return true;
    if(stored && !missing){
        snprintf(load_said, sizeof(load_said), "Loaded, but not for the next start");
        load_how = "The card cannot be written";
        return false;
    }
    snprintf(load_said, sizeof(load_said), !stored ? "Its sounds are not loaded" :
             missing == 3 ? "Its two sounds are not on the card" : "Not on the card: %s", name);
    load_how = !stored ? "The card cannot be written" : missing == 3 ? "The voices keep theirs" :
               missing == 1 ? "Voice 1 keeps its sound" : "Voice 2 keeps its sound";
    return false;
}

// the same from the Presets and Banks pages
static void load_preset_page(cJSON *preset){
    const bool ok = load_preset(preset);
    fb_state = ok ? MS_SUCCESS : MS_ERROR;
    setTimerTopmenuFeedback(250, ui_ev_queue);
    if(_ms->active_item->id == M_PRESET_P) print_current_preset();
    if(!ok) ask_tell(load_said, load_how);
}

// ---- Live: the main screen, held ----
// The preset, and for each voice Volume, Cutoff, Delay and Reverb Send with a bar. Turning goes
// through them, a press selects one, turning changes it. The preset: turning only chooses, a
// press loads it (a second one, when changes are not saved) and stays there for the next.
enum { LIVE_VOLUME, LIVE_CUTOFF, LIVE_DELAY, LIVE_REVERB, LIVE_ROWS };
#define LIVE_ITEMS (1 + 2 * LIVE_ROWS)
static struct { int pos, at; bool selected, sure, star; names_t names; } live;

static int live_frame_of(int pos){
    return pos != live.pos ? 0 : live.selected ? 2 : 1;
}

static void live_preset_show(const char *say){
    char text[64], right[24] = "";
    live.star = menuPresetUnsaved();
    const bool choosing = live.pos == 0 && live.selected && live.names.count > 0;
    const char *name = choosing ? live.names.items[live.at] : current_preset_name;
    if(say != NULL) snprintf(text, sizeof(text), "%s", say);
    else snprintf(text, sizeof(text), "Preset: %s%s", name, strcmp(name, current_preset_name) == 0 && live.star ? "*" : "");
    if(choosing && say == NULL) snprintf(right, sizeof(right), "%d of %d", live.at + 1, live.names.count);
    menuTFTLivePreset(text, right, live_frame_of(0), say != NULL);
    TH_BROWSER(say != NULL ? say : name, choosing ? live.at : 0, live.names.count);
}

static void live_cell(int pos, bool all){
    const int v = (pos - 1) / LIVE_ROWS, row = (pos - 1) % LIVE_ROWS;
    const param_data_t *d = &data[v];
    const char *label;
    char value[16];
    int full;
    bool off = false;
    switch(row){
        case LIVE_VOLUME:
            label = "Volume";
            snprintf(value, sizeof(value), "%d %%", d->volume);
            full = d->volume * 5;
            break;
        case LIVE_CUTOFF:
            off = !d->filter.is_active;
            label = off ? "Filter off" : "Cutoff";
            menuTFTCutoffText(d->filter.cutoff, value, sizeof(value));
            full = d->filter.cutoff * 1000 / 511;
            break;
        case LIVE_DELAY:
            off = !effectData.delay.is_active;
            label = off ? "Delay off" : "Delay";
            snprintf(value, sizeof(value), "%d %%", d->delay_send);
            full = d->delay_send * 10;
            break;
        default:
            off = !effectData.reverb.is_active;
            label = off ? "Reverb off" : "Reverb";
            snprintf(value, sizeof(value), "%d %%", effectData.reverb.send[v]);
            full = effectData.reverb.send[v] * 10;
    }
    menuTFTLiveCell(v, row, label, value, full, off, live_frame_of(pos), all);
}

static void live_meter(bool all){
    float l, r;
    audioOutPeaks(&l, &r);
    menuTFTLiveMeter(l, r, all);
}

static void live_draw(const char *say){
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    for(int v = 0; v < 2; v++){
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cfg, "slots"), v), "name");
        menuTFTLiveVoice(v, data[v].macro.source != VOICE_SOURCE_SAMPLE ? source_items[data[v].macro.source] : cJSON_IsString(name) ? name->valuestring : "");
    }
    cJSON_Delete(cfg);
    for(int i = 1; i < LIVE_ITEMS; i++) live_cell(i, true);
    live_preset_show(say);
    live_meter(true);
}

static void live_item(int pos){         // its frame has changed
    if(pos == 0) live_preset_show(NULL);
    else live_cell(pos, false);
}

static void live_turn(int dir){
    const int v = (live.pos - 1) / LIVE_ROWS;
    int steps;
    switch((live.pos - 1) % LIVE_ROWS){
        case LIVE_VOLUME:
            for(steps = encoderSteps(SID_VOLUME); steps > 0; steps--)
                (dir > 0 ? incParamValue : decParamValue)(&data[v], SID_VOLUME, v, v ? &pbs_state_v1 : &pbs_state_v0, matrix,
                                                         v ? playbackspeed_state_queue_v1 : playbackspeed_state_queue_v0);
            break;
        case LIVE_CUTOFF:
            for(steps = encoderSteps(SID_BASE); steps > 0; steps--) (dir > 0 ? incFilterValue : decFilterValue)(&data[v].filter, SID_BASE);
            break;
        case LIVE_DELAY:
            turn_percent(&data[v].delay_send, dir * encoderSteps(SID_DELAY_SEND));
            break;
        default:
            turn_percent(&effectData.reverb.send[v], dir * encoderSteps(SID_REVERB_SEND));
            xQueueOverwrite(eff_queue, &effectData);
    }
    xQueueOverwrite(v ? v1_queue : v0_queue, (void*) &data[v]);
    live_cell(live.pos, false);
    if(menuPresetUnsaved() != live.star) live_preset_show(NULL);
}

// the bank's presets by name, on the one in use; NULL, or why there is none to choose
static const char *live_presets_read(void){
    namesFree(&live.names);
    live.at = 0;
    live.sure = false;
    cJSON *root = getBankRoot(current_bank);
    cJSON *bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
    for(int i = 0; i < cJSON_GetArraySize(bank); i++){
        const char *name = getPresetNameAtIndex(bank, &i);
        namesAdd(&live.names, name ? name : "");
        if(name && strcmp(name, current_preset_name) == 0) live.at = i;
    }
    const char *why = root == NULL ? "The bank cannot be read" : live.names.count == 0 ? "No presets in this bank" : NULL;
    cJSON_Delete(root);
    return why;
}

static void live_load(void){
    char ask_again[48];
    if(!live.sure && changes_to_lose()){
        live.sure = true;
        snprintf(ask_again, sizeof(ask_again), "Not saved! Press to load %s", live.names.items[live.at]);
        live_preset_show(ask_again);
        return;
    }
    live.sure = false;
    // (read again: only the names are kept while the page is open)
    cJSON *root = getBankRoot(current_bank);
    cJSON *preset = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "bank"), live.at);
    const bool there = preset != NULL, ok = there && load_preset(preset);
    cJSON_Delete(root);
    live_draw(!there ? "The bank cannot be read" : ok ? NULL : load_said);
}

static int live_def_handler(int it_id, int event, void* event_data){
    switch(event){
        case EV_ENTERED_MENU:
            live.selected = live.sure = false;
            menuTFTLiveClear();
            live_draw(NULL);
            break;
        case EV_TIMER_REPEATING_FAST:
            live_meter(false);
            break;
        case EV_FWD:
        case EV_BWD: {
            const int dir = event == EV_FWD ? 1 : -1;
            if(!live.selected){
                const int was = live.pos;
                live.pos = (live.pos + dir + LIVE_ITEMS) % LIVE_ITEMS;
                live_item(was);
                live_item(live.pos);
            }else if(live.pos == 0){
                live.sure = false;
                live.at = (live.at + dir + live.names.count) % live.names.count;
                live_preset_show(NULL);
            }else live_turn(dir);
            break;
        }
        case EV_SHORT_PRESS:
            if(live.pos == 0){
                if(live.selected){
                    live_load();
                    break;
                }
                const char *why = live_presets_read();
                live.selected = why == NULL;
                live_preset_show(why);
                break;
            }
            live.selected = !live.selected;
            live_item(live.pos);
            break;
        case EV_LONG_PRESS:
            if(live.selected){       // one step back: release the value first
                live.selected = live.sure = false;
                live_item(live.pos);
                break;
            }
            namesFree(&live.names);
            TH_BROWSER("", 0, 0);
            menuTFTFlushMenuDataRect();
            return M_MAIN;
        default:
            break;
    }
    return 0;
}

static int presets_menu_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_PRESET_LOAD, M_PRESET_STORE, M_PRESET_NEW, M_PRESET_DELETE, M_PRESET_RESET};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0, list_pos = 0, selected = 0, submenu_active = 0;
    static cJSON *root = NULL, *bank = NULL;

    if(root == NULL && event != EV_TIMER_MENU_FB) list_pos = 0;
    bool confirmed = false;
    if(ask_open && event != EV_ENTERED_MENU && event != EV_TIMER_MENU_FB){
        const int yes = ask_event(event);
        if(yes < 0) return 0;
        if(root == NULL) load_preset_list(&root, &bank);    // Reset, pressed before the list was read
        else menuTFTPrintPresetList(bank, PRINT_CLEAR);
        if(!yes){
            if(selected) menuTFTSelectPreset(&list_pos, bank, selected);
            return 0;
        }
        confirmed = true;       // a short press: below, done
    }

    switch(event){
        case EV_ENTERED_MENU:
            ask_open = false;
            selected = 0;
            current_fb_pos = 0;
            menuTFTPrintMenuHSpaced(preset_choices, &n_preset_choices);
            menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, preset_choices, &n_preset_choices);
            print_current_preset();
            break;
        case EV_TIMER_COMPLETE:
            load_preset_list(&root, &bank);
            break;
        case EV_FWD:
            if(selected){
                //In list selection
                list_pos++;
                if(list_pos >= cJSON_GetArraySize(bank)) list_pos = 0;
                menuTFTSelectPreset(&list_pos, bank, selected);
            }else{
                //In topmenu selection
                menu_state_current++;
                if(menu_state_current >= states) menu_state_current = 0;
                menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, preset_choices, &n_preset_choices);
            }
            break;
        case EV_BWD:
            if(selected){
                //In list selection
                list_pos--;
                if(list_pos < 0) list_pos = bank ? cJSON_GetArraySize(bank) - 1 : 0;
                menuTFTSelectPreset(&list_pos, bank, selected);
            }else{
                //In topmenu selection
                menu_state_current--;
                if(menu_state_current < 0) menu_state_current = states - 1;
                menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, preset_choices, &n_preset_choices);
            }
            break;
        case EV_SHORT_PRESS:
            if(menu_states[menu_state_current] != M_PRESET_RESET){
                load_preset_list(&root, &bank);
                if(root == NULL) break;         // not readable: said on the screen
                // nothing to choose (New still works)
                if(menu_states[menu_state_current] != M_PRESET_NEW && cJSON_GetArraySize(bank) == 0){
                    ask_tell("No presets in this bank", "Save one with New");
                    break;
                }
            }
            switch(menu_states[menu_state_current]){
                case M_PRESET_NEW:
                    if(cJSON_GetArraySize(bank) >= MAX_PRESET_COUNT){   // before typing a name
                        ask_tell("The bank is full (30 presets)", "Delete one, or use another bank");
                        break;
                    }
                    //Selected new bank menu, prepare and return new menu state
                    menu_state_current = 0;
                    _state_json = (void*) root;
                    root = NULL;
                    bank = NULL;
                    return M_PRESET_NEW;
                    break;
                case M_PRESET_RESET:
                    if(!confirmed){
                        ask("Reset all settings", "", "reset them");
                        break;
                    }
                    current_fb_pos = menu_state_current;
                    //Reset current settings
                    initParams();
                    reset_hash = settings_hash();
                    print_current_preset();     // its * : no longer what the preset holds
                    //Display feedback
                    fb_state = MS_SUCCESS;
                    setTimerTopmenuFeedback(250, ui_ev_queue);
                    break;
                default:
                    //Menustate with "submenu"
                    if(!selected){
                        //Selecting top menu functionality
                        selected = 1;
                        if(!submenu_active)submenu_active = 1;
                        menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, preset_choices, &n_preset_choices);
                        //Print preset selection
                        menuTFTSelectPreset(&list_pos, bank, selected);
                    }else if(selected && submenu_active){   //in submenu
                        current_fb_pos = menu_state_current;
                        switch (menu_states[menu_state_current])
                        {
                            case M_PRESET_LOAD:
                                if(!confirmed && changes_to_lose()){
                                    ask("Not saved! Load", getPresetNameAtIndex(bank, &list_pos), "load it");
                                    break;
                                }
                                if(confirmed) menuTFTSelectPreset(&list_pos, bank, selected);
                                load_preset_page(cJSON_GetArrayItem(bank, list_pos));
                                break;
                            case M_PRESET_DELETE:
                                //Delete preset from bank
                                if(strcasecmp(current_preset_name, getPresetNameAtIndex(bank, &list_pos)) != 0){
                                    if(!confirmed){
                                        ask("Delete", getPresetNameAtIndex(bank, &list_pos), "delete it");
                                        break;
                                    }
                                    //Preset to delete is not current preset
                                    deletePreset(bank, &list_pos);
                                    if(!saveBank(root, current_bank, NO_ACTION)){
                                        cJSON_Delete(root);     // read again after the message: as it is on the card
                                        root = bank = NULL;
                                        fb_state = MS_ERROR;
                                        ask_tell("Not deleted", "The card cannot be written");
                                        setTimerTopmenuFeedback(250, ui_ev_queue);
                                        break;
                                    }
                                    fb_state = MS_SUCCESS;
                                    //Clearing list item
                                    if(list_pos != cJSON_GetArraySize(bank)){
                                        //deleted item not last in list, refresh
                                        menuTFTPrintPresetList(bank, PRINT_CLEAR);
                                    }else menuTFTClearListItem(&list_pos); //clear last item

                                    if(list_pos > 0) list_pos--;
                                    menuTFTSelectPreset(&list_pos, bank, selected);
                                }else{
                                    fb_state = MS_ERROR;
                                    ask_tell("This preset is in use", "Load another one first");
                                }
                                setTimerTopmenuFeedback(250, ui_ev_queue);
                                break;
                            case M_PRESET_STORE: ;
                                if(!confirmed){
                                    ask("Save over", getPresetNameAtIndex(bank, &list_pos), "save");
                                    break;
                                }
                                menuTFTSelectPreset(&list_pos, bank, selected);
                                //Save current settings to preset at index list_pos
                                cJSON* preset = buildPreset(getPresetNameAtIndex(bank, &list_pos));
                                cJSON_ReplaceItemInArray(bank, list_pos, preset);
                                //Save bank file
                                fb_state = saveBank(root, current_bank, NO_ACTION) ? MS_SUCCESS : MS_ERROR;
                                if(fb_state == MS_SUCCESS){     // the one in use now, as after New
                                    snprintf(current_preset_name, sizeof(current_preset_name), "%s", getPresetNameAtIndex(bank, &list_pos));
                                    savePresetConfig(current_preset_name, current_bank);
                                    settings_saved();
                                    print_current_preset();
                                }else{
                                    cJSON_Delete(root);     // (as above: or the next save would write this one too)
                                    root = bank = NULL;
                                    ask_tell("Not saved", "The card cannot be written");
                                }
                                setTimerTopmenuFeedback(250, ui_ev_queue);
                                break;
                            default:
                                break;
                            }
                    }
                    break;
                }
            break;
        case EV_LONG_PRESS:
            if(!selected){
                //exiting menu
                menu_state_current = 0;
                list_pos = 0;
                cJSON_Delete(root);
                _state_json = NULL;
                root = NULL;
                bank = NULL;
                menuTFTFlushMenuDataRect();
                return M_PRESET;
            }else{
                //Deselect
                selected = 0;
                list_pos = 0;
                if(submenu_active) submenu_active = 0;
                menuTFTSelectPreset(&list_pos, bank, selected);
                menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, preset_choices, &n_preset_choices);
            }
            break;
        case EV_TIMER_MENU_FB:
            //Display feedback when timer triggered
            if(event_data != NULL)menuTFTFeedbackMenuItemHSpaced((int*) event_data, &current_fb_pos, preset_choices, &n_preset_choices, fb_state);
            else ESP_LOGE("UI", "Error displaying feedback");
            break;
        default:
            break;
    }
    
    return 0; // remain in current menu  
}

// Preset > Banks: frames a bank in the list (and tells the test harness which)
static void bank_select(int *pos, list_t *files, int selected){
    menuTFTSelectPresetBank(pos, files, selected);
    if(selected && files != NULL && *pos >= 0 && *pos < files->count)
        TH_BROWSER((char *)list_get_item(files, *pos)->value, *pos, files->count);
}

static int banks_menu_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_PRESET_BANK_LOAD, M_PRESET_BANK_NEW, M_PRESET_BANK_DELETE};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0, list_pos = 0, selected = 0, submenu_active = 0;
    static list_t* file_list = NULL;

    bool confirmed = false;
    if(ask_open && event != EV_ENTERED_MENU && event != EV_TIMER_MENU_FB){
        const int yes = ask_event(event);
        if(yes < 0) return 0;
        menuTFTPrintBankList(file_list, PRINT_CLEAR);
        if(!yes){
            bank_select(&list_pos, file_list, selected);
            return 0;
        }
        confirmed = true;       // a short press: below, done
    }

    switch(event){
        case EV_ENTERED_MENU:
            ask_open = false;
            selected = 0;
            current_fb_pos = 0;
            menuTFTPrintMenuHSpaced(bank_choices, &n_bank_choices);
            menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, bank_choices, &n_bank_choices);
            menuTFTPrintCurrentPresetSettings("Current bank: ", current_bank);
            break;
        case EV_TIMER_COMPLETE:
            load_bank_list(&file_list);
            break;
        case EV_FWD:
            if(selected){
                //In list selection
                list_pos++;
                if(list_pos >= file_list->count) list_pos = 0;
                bank_select(&list_pos, file_list, selected);
                break;
            }
            //In topmenu selection
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, bank_choices, &n_bank_choices);
            break;
        case EV_BWD:
            if(selected){
                //In list selection
                list_pos--;
                if(list_pos < 0) list_pos = file_list->count - 1;
                bank_select(&list_pos, file_list, selected);
                break;
            }
            //In topmenu selection
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, bank_choices, &n_bank_choices);
            break;
        case EV_SHORT_PRESS:
            load_bank_list(&file_list);
            if(menu_states[menu_state_current] != M_PRESET_BANK_NEW && file_list->count == 0){    // none to choose
                ask_tell("No banks on the card", "Make one with New");
                break;
            }
            if(menu_states[menu_state_current] == M_PRESET_BANK_NEW){
                //Selected new bank menu, prepare and return new menu state
                _state_data = (void*) file_list;
                menu_state_current = 0;
                list_pos = 0;   
                file_list = NULL;
                return M_PRESET_BANK_NEW;
            }else if(!selected){
                //Selecting top menu functionality
                selected = 1;
                if(!submenu_active) submenu_active = 1;
                menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, bank_choices, &n_bank_choices);
                //Print bank selection
                bank_select(&list_pos, file_list, selected);
            }else if(selected && submenu_active){   //in submenu
                current_fb_pos = menu_state_current;
                if(list_get_item(file_list, list_pos) == NULL) break;       // no banks: the card cannot be read
                switch (menu_states[menu_state_current]){
                    case M_PRESET_BANK_LOAD:
                        //Loading bank and preset at index 0 (the bank in use changes only if it has one)
                        char *bname = (char*)list_get_item(file_list, list_pos)->value;
                        cJSON* root = getBankRoot(bname);
                        cJSON* bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
                        cJSON* preset = cJSON_GetArrayItem(bank, 0);
                        if(preset == NULL){
                            cJSON_Delete(root);
                            fb_state = MS_ERROR;
                            if(root == NULL) ask_tell("The bank cannot be read", "Its file on the card is damaged");
                            else ask_tell("The bank has no presets", "Load it after saving one into it");
                            setTimerTopmenuFeedback(250, ui_ev_queue);
                            break;
                        }
                        if(!confirmed && changes_to_lose()){
                            cJSON_Delete(root);
                            ask("Not saved! Load bank", bname, "load it");
                            break;
                        }
                        snprintf(current_bank, sizeof(current_bank), "%s", bname);
                        if(confirmed) bank_select(&list_pos, file_list, selected);
                        menuTFTPrintCurrentPresetSettings("Current bank: ", current_bank);
                        // (in CONFIG at once: it was only on leaving Preset with a long press; left
                        // otherwise, a restart came back on the old bank, or one since deleted)
                        load_preset_page(preset);
                        cJSON_Delete(root);
                        break;
                    case M_PRESET_BANK_DELETE: ;
                        //Delete preset from bank
                        char* bn;
                        bn = (char*)list_get_item(file_list, list_pos)->value;
                        if(strcmp(bn, current_bank) != 0){
                            //currentbank != bank to delete
                            if(!confirmed){
                                ask("Delete bank", bn, "with its presets");
                                break;
                            }
                            if(!deleteBank(bn)){
                                fb_state = MS_ERROR;
                                ask_tell("Not deleted", "The card cannot be written");
                                setTimerTopmenuFeedback(250, ui_ev_queue);
                                break;
                            }
                            fb_state = MS_SUCCESS;
                            //free old list
                            list_free(file_list);
                            //create updated list
                            file_list = read_banks();
                            //clear deleted bank from list
                            if(file_list != NULL && list_pos != file_list->count){
                                //deleted item not last in list, refresh
                                menuTFTPrintBankList(file_list, PRINT_CLEAR);
                            }else menuTFTClearListItem(&list_pos); //clear last item
                                 
                            if(list_pos > 0) list_pos--;
                            bank_select(&list_pos, file_list, selected);
                        }else{
                            //currentbank == bank to delete, issue error
                            fb_state = MS_ERROR;
                            ask_tell("This bank is in use", "Load another one first");
                        }
                        setTimerTopmenuFeedback(250, ui_ev_queue); 
                        break;
                    default:
                        break;
                }
            }
            break;
        case EV_LONG_PRESS:
            if(!selected){
                menu_state_current = 0;
                list_pos = 0;
                if(file_list != NULL)list_free(file_list);
                file_list = NULL;
                _state_data = NULL;
                menuTFTFlushMenuDataRect();
                return M_PRESET;
            }else{
                //Deselect
                selected = 0;
                list_pos = 0;
                if(submenu_active) submenu_active = 0;
                bank_select(&list_pos, file_list, selected);
                menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, bank_choices, &n_bank_choices);
            }
            break;
        case EV_TIMER_MENU_FB:
            //Display feedback when timer is triggered
            if(event_data != NULL)menuTFTFeedbackMenuItemHSpaced((int*) event_data, &current_fb_pos, bank_choices, &n_bank_choices, fb_state);
            else ESP_LOGE("UI", "Error displaying feedback");
        default:
            break;
    }
    
    return 0; // remain in current menu  
}

static int preset_new_def_handler(int it_id, int event, void* event_data){
    static char name[PRESET_NAME_SZ + 1];
    char *buf;
    static cJSON *root, *bank, *preset;
    switch(event){
        case EV_ENTERED_MENU:
            bzero(name, sizeof(name));
            root = bank = NULL;
            if(_state_json != NULL){
                root = (cJSON*) _state_json;
                bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
            }else ESP_LOGE("PRESET", "_state_json is NULL");
            te_begin("Enter preset name:", "abcdefghijklmnopqrstuvwxyz0123456789", name, 12);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    cJSON_Delete(root);
                    root = _state_json = NULL;
                    bank = NULL;
                    return M_PRESET_P;
                case TE_SAVE:
                    if(name[0] == 0){
                        te_message("Empty: type a name, or Cancel", 1);
                        break;
                    }
                    //Check if input is valid -> preset with same name already exists
                    if(bank != NULL && cJSON_GetArraySize(bank) < MAX_PRESET_COUNT){
                        buf = strdup(name);
                        if(buf == NULL) break;
                        if(validatePresetNameInput(buf, bank)){
                            //Input valid, build preset, then save to bank
                            preset = buildPreset(buf);
                            addPreset(bank, preset);
                            if(!saveBank(root, current_bank, NO_ACTION)){
                                cJSON_DeleteItemFromArray(bank, cJSON_GetArraySize(bank) - 1);
                                te_message("The card cannot be written", 1);
                                free(buf);
                                break;
                            }
                            cJSON_Delete(root);
                            snprintf(current_preset_name, sizeof(current_preset_name), "%.*s", PRESET_NAME_SZ - 1, name);
                            savePresetConfig(current_preset_name, current_bank);
                            settings_saved();
                            free(buf);
                            root = _state_json = NULL;
                            bank = NULL;
                            return M_PRESET_P;
                        }
                        free(buf);
                        te_message("That name is in use", 1);
                    }else{
                        te_message(bank != NULL ? "The bank is full (30 presets)" : "The bank cannot be read", 1);
                    }
                    break;
                default:
                    break;
            }
            break;
        case EV_LONG_PRESS:
            cJSON_Delete(root);
            root = _state_json = NULL;
            bank = NULL;
            return M_PRESET_P;
        default:
            break;
    }

    return 0; // remain in current menu
}

static int preset_bank_new_def_handler(int it_id, int event, void* event_data){
    static char name[9];
    char nbuf[64];
    static list_t* file_list;
    switch(event){
        case EV_ENTERED_MENU:
            bzero(name, sizeof(name));
            file_list = (list_t*) _state_data;
            te_begin("Enter bank name:", "abcdefghijklmnopqrstuvwxyz0123456789", name, 8);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    list_free(file_list);
                    file_list = _state_data = NULL;
                    return M_PRESET_B;
                case TE_SAVE:
                    if(name[0] == 0){
                        te_message("Empty: type a name, or Cancel", 1);
                        break;
                    }
                    snprintf(nbuf, sizeof(nbuf), "/sdcard/banks/%s.JSN", name);
                    if(file_list == NULL) break;
                    if(file_list->count >= MAX_BANK_COUNT){
                        te_message("No room for more banks", 1);
                    }else if(fileExists(nbuf) != 0){
                        te_message("A bank has that name", 1);
                    }else{
                        if(!initBank(nbuf)){
                            te_message("The card cannot be written", 1);
                            break;
                        }
                        menuTFTFlushMenuDataRect();
                        list_free(file_list);
                        file_list = _state_data = NULL;
                        return M_PRESET_B;
                    }
                    break;
                default:
                    break;
            }
            break;
        case EV_LONG_PRESS:
            list_free(file_list);
            file_list = _state_data = NULL;
            return M_PRESET_B;
    }

    return 0; // remain in current menu
}

static void voice_sound_show(int page){
    const int vid = (int) _state_voice;
    if(page == M_VOICE) menuTFTPrintVoiceSound(vid, data[vid].macro.source);
}

// the slot's sound plays from now on; a screen that names it is drawn again
static void slot_changed(void){
    assignAudioFiles();
    const int id = _ms->active_item->id;
    voice_sound_show(id);
    if(id == M_LIVE) live_draw(NULL);
}

bool menuSoundToSlot(int slot, const char *name){
    if(!slot_store(slot, false, name)) return false;
    slot_changed();
    ESP_LOGI("MENU", "%s is now in slot %d", name, slot + 1);
    return true;
}

int menuEditSound(const edit_sound_t *e){
    char path[96];
    const int id = _ms->active_item->id;
    // these show or use a sound of their own
    if(id == M_WAVE || id == M_REC_RENAME || id == M_REC_COPY || id == M_REC_KIT) return EDIT_BUSY;
    // these hold a bank, which a new name changes on the card
    if(e->to[0] && (id == M_PRESET_P || id == M_PRESET_NEW)) return EDIT_BUSY;
    snprintf(path, sizeof(path), "/sdcard/usr/%s.RAW", e->name);
    struct stat st;
    if(stat(path, &st) != 0) return EDIT_NO_SOUND;
    int r = -1;
    if(e->to[0] == 0){
        if(slotHolding(e->name) >= 0) return EDIT_IN_SLOT;
        snprintf(path, sizeof(path), "/USR/%s.RAW", e->name);
        releaseAudioFile(path);         // (Slot open with another sound chosen: the voice still has the old one)
        for(int i = 0; i < 3 && r != 0; i++){       // the play screen may be reading it just now
            if(i) vTaskDelay(pdMS_TO_TICKS(200));
            r = wave_delete(e->name);
        }
        assignAudioFiles();
    }else{
        for(int i = 0; i < 3 && r == -1; i++){
            if(i) vTaskDelay(pdMS_TO_TICKS(200));
            r = renameSound(e->name, e->to);
        }
    }
    if(r == -2) return EDIT_NAME_TAKEN;
    if(r != 0) return EDIT_FAILED;
    // the pages that list or name sounds
    if(id == M_SLOT_USER || id == M_REC_FILES) menusys_process_ev(_ms, EV_ENTERED_MENU, NULL);
    voice_sound_show(id);
    if(id == M_LIVE) live_draw(NULL);
    return EDIT_DONE;
}

int menuSetSlot(const set_slot_t *s){
    char path[96];
    if(web_decoding) return SLOT_BUSY;
    snprintf(path, sizeof(path), s->fs ? "/sdcard/POOL/%s.MP3" : "/sdcard/usr/%s.RAW", s->name);
    if(!fileExists(path)) return SLOT_NO_SOUND;
    if(s->fs){
        snprintf(path, sizeof(path), "/sdcard/RAW/%s.RAW", s->name);
        const bool raw = fileExists(path) != 0;
        if(!raw || mp3NeedsConversion(s->name)){
            if(_ms->active_item->id == M_SLOT_DECODING) return SLOT_BUSY;
            snprintf(path, sizeof(path), "/RAW/%s.RAW", s->name);
            if(raw) releaseAudioFile(path);
            web_slot = *s;
            web_decoding = true;
            if(!decodeMP3File(s->name)){
                web_decoding = false;
                slot_changed();         // (a released file opens again)
                return SLOT_FAILED;
            }
            return SLOT_DECODING;
        }
    }
    if(!slot_store(s->slot, s->fs, s->name)) return SLOT_FAILED;
    slot_changed();
    return SLOT_SET;
}

static void web_slot_decoded(void){
    char path[96];
    web_decoding = false;
    snprintf(path, sizeof(path), "/sdcard/RAW/%s.RAW", web_slot.name);
    const bool ok = fileExists(path) && slot_store(web_slot.slot, true, web_slot.name);
    slot_changed();         // (also when it failed: a released file opens again)
    restAPISlotDecoded(ok);
}

void menuProcessEvent(int ev, void * ev_data){
    if(ev == EV_DECODING_DONE && ev_data != NULL && web_decoding){
        web_slot_decoded();
        return;
    }
    // a turn or press: what scrolled may be gone or redrawn (which starts it again)
    if(ev == EV_FWD || ev == EV_BWD || ev == EV_SHORT_PRESS || ev == EV_LONG_PRESS) menuTFTScrollStop();
    // a press may lead anywhere: the next list drawing is whole. (Not other events: a playing
    // voice sends its position many times a second, which would make every turn redraw the
    // whole list; whatever clears the menu area makes the list drawn whole anyway.)
    if(ev == EV_SHORT_PRESS || ev == EV_LONG_PRESS) menuTFTListForget();
    if(ev == EV_TIMER_REPEATING_FAST && _ms->active_item->id != M_GAME) menuTFTClipTick();
    menusys_process_ev(_ms, ev, ev_data);
}

// Voice > Macro Osc's defaults: at start-up, on Reset Preset, and loading a preset saved
// before presets held them (that voice: Sample)
static void macroDefaults(macro_osc_data_t *m){
    m->source = VOICE_SOURCE_SAMPLE;
    m->model = MACRO_OSC_DEFAULT_MODEL;
    m->harmonics = 50;
    m->timbre = 50;
    m->morph = 50;
    m->decay = 50;
    m->lpg_colour = 50;
    m->lpg = true;
    m->aux = false;     // mono: cheaper
}

static void wormDefaults(int vid){
    static uint8_t loads;
    worm_data_t *w = &data[vid].worm;
    w->mode = 0;
    w->x = w->y = w->z = 50;
    w->speed = WORM_SPEED_NORMAL;
    w->once = 0;
    memset(&worm_extras[vid], 0, sizeof(worm_extras[vid]));
    strcpy(worm_extras[vid].text, WORM_TEXT_DEFAULT);
    worm_extras[vid].mode = WORM_NO_VALUES;
    worm_extras[vid].load = ++loads;
    w->extras = worm_extras_set(vid, &worm_extras[vid]);
}

// the LFOs, the envelopes and the matrix of a new preset: an envelope on each voice's Volume
static void sourcesDefaults(void){
    matrix_clear();
    for(int k = 0; k < LFOS; k++) lfo_defaults(&effectData.lfo[k]);
    for(int k = 0; k < ENVS; k++) env_defaults(&effectData.env[k], k);
    for(int v = 0; v < 2; v++) matrix[MTX_ENVS + v] = (matrix_ui_row_t){MTX_ENVS + v, v ? MTX_V1_VOLUME : MTX_V0_VOLUME, 100};
}

void initParams(){
    sourcesDefaults();

    //Init Volume, Pitch & Delay parameter
    for(int i = 0; i < 2; i++)
    {
        data[i].trig_mode_latch = false;
        disableTrigModeLatch(i);
        data[i].volume = 100;               
        data[i].pan = 0;                    //Q2.14 -1.0 = -16384  +1.0 = 16384 -100 = 100L; 100 = 100R; 0 = C
        data[i].pitch = 12;                 //Shifted +12
        data[i].pitch_cv_active = 0;        //0 = OFF, 1 = ON
        data[i].playback_speed = 16384;       //-1/1
        if(i){
            pbs_state_v1 = 1;
            play_state_v1 = SINGLE;
        }
        else{
            pbs_state_v0 = 1;
            play_state_v0 = SINGLE;
        }
        data[i].dist_drive = 0;            
        data[i].dist_type = DIST_OFF;
        data[i].dist_level = false;
        data[i].dist_bits = 0;
        data[i].dist_snap = false;
        data[i].delay_send = 0;
        filterDefaults(&data[i].filter);
        data[i].play_state.mode = SINGLE;     // 0 = SINGLE, 1 = LOOP, 2 = PIPO
        data[i].play_state.start = 0;       // 0 = 0%, 800 = 100% Q13.3, INCR: 0.125
        data[i].play_state.loop_start = 0;  // 0 = 0%, 800 = 100% Q13.3, INCR: 0.125
        data[i].play_state.loop_end = 800;  // 0 = 0%, 800 = 100% Q13.3, INCR: 0.125
        data[i].play_state.loop_position = 0;
        data[i].play_state.loop_length = data[i].play_state.loop_end - data[i].play_state.loop_start;
        macroDefaults(&data[i].macro);
        wormDefaults(i);

    }

    effectData.delay.is_active = 0;         //0 = OFF, 1 = ON
    effectData.delay.mode = 0;
    effectData.delay.time = 250; // 0 - 1000ms
    effectData.delay.note = TEMPO_NOTE_OFF;
    effectData.tempo_bpm = TEMPO_DEFAULT;
    effectData.delay.pan = 64;  // center
    effectData.delay.feedback = 32;    // percent
    effectData.delay.volume = 50;      // percent

    effectData.extInData.is_active = 0;    // default values ext in off
    effectData.extInData.volume = 100;     // percent
    effectData.extInData.pan = 0;         // center
    effectData.extInData.delay_send = 0;   // don't send anything into delay
    reverbDefaults(&effectData.reverb);

    //Init Audio-Thread params via. queue
    xQueueOverwrite(v1_queue, (void*) &data[1]);
    xQueueOverwrite(v0_queue, (void*) &data[0]);
    xQueueOverwrite(eff_queue, &effectData);
    xQueueOverwrite(playbackspeed_state_queue_v0, (void*)&pbs_state_v0);
    xQueueOverwrite(playbackspeed_state_queue_v1, (void*)&pbs_state_v1);
    xQueueOverwrite(mode_queue_v0, (void*)&data[0].play_state);
    xQueueOverwrite(mode_queue_v1, (void*)&data[1].play_state);

    send_matrix();
}

// a voice's Macro Osc settings in a preset ("macro_osc": strings, as the other values)
static void macroToJson(cJSON *voice, const macro_osc_data_t *m){
    char buf[12];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(voice, "macro_osc", o);
    cJSON_AddItemToObject(o, "source", cJSON_CreateString(itoa(m->source, buf, 10)));
    cJSON_AddItemToObject(o, "model", cJSON_CreateString(itoa(m->model, buf, 10)));
    cJSON_AddItemToObject(o, "harmonics", cJSON_CreateString(itoa(m->harmonics, buf, 10)));
    cJSON_AddItemToObject(o, "timbre", cJSON_CreateString(itoa(m->timbre, buf, 10)));
    cJSON_AddItemToObject(o, "morph", cJSON_CreateString(itoa(m->morph, buf, 10)));
    cJSON_AddItemToObject(o, "decay", cJSON_CreateString(itoa(m->decay, buf, 10)));
    cJSON_AddItemToObject(o, "lpg_colour", cJSON_CreateString(itoa(m->lpg_colour, buf, 10)));
    cJSON_AddItemToObject(o, "lpg", cJSON_CreateString(itoa(m->lpg, buf, 10)));
    cJSON_AddItemToObject(o, "aux", cJSON_CreateString(itoa(m->aux, buf, 10)));
}

// its text, and the values if any were edited: a string, two hex digits each
void menuWormJson(int vid, cJSON *o){
    const worm_extras_t *e = &worm_extras[vid ? 1 : 0];
    cJSON_AddItemToObject(o, "once", cJSON_CreateString(data[vid ? 1 : 0].worm.once ? "1" : "0"));
    cJSON_AddItemToObject(o, "text", cJSON_CreateString(e->text));
    const int n = worm_values(e->mode);
    if(!n) return;
    char buf[12];
    EXT_RAM_BSS_ATTR static char hex[2 * WORM_VALUES + 1];
    for(int i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", e->value[i]);
    cJSON_AddItemToObject(o, "values_mode", cJSON_CreateString(itoa(e->mode, buf, 10)));
    cJSON_AddItemToObject(o, "values", cJSON_CreateString(hex));
}

// the WORM's ("worm"), the same way
static void wormToJson(cJSON *voice, int vid){
    const worm_data_t *w = &data[vid].worm;
    char buf[12];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(voice, "worm", o);
    cJSON_AddItemToObject(o, "mode", cJSON_CreateString(itoa(w->mode, buf, 10)));
    cJSON_AddItemToObject(o, "x", cJSON_CreateString(itoa(w->x, buf, 10)));
    cJSON_AddItemToObject(o, "y", cJSON_CreateString(itoa(w->y, buf, 10)));
    cJSON_AddItemToObject(o, "z", cJSON_CreateString(itoa(w->z, buf, 10)));
    cJSON_AddItemToObject(o, "speed", cJSON_CreateString(itoa(w->speed, buf, 10)));
    menuWormJson(vid, o);
}

// a preset's value as a number, whatever is in the file: held to min..max, def when it is
// missing or not a number (a damaged or hand-edited bank must not stop the module starting)
static int presetInt(const cJSON *v, int min, int max, int def){
    long n;
    if(cJSON_IsString(v) && v->valuestring){
        char *end;
        n = strtol(v->valuestring, &end, 10);
        if(end == v->valuestring) return def;
    }else if(cJSON_IsNumber(v)) n = v->valueint;
    else return def;
    return n < min ? min : (n > max ? max : n);
}

// the value of that name in o, held to 0..max (o may be missing too)
static int macroJsonInt(const cJSON *o, const char *key, int max, int def){
    return presetInt(cJSON_GetObjectItemCaseSensitive(o, key), 0, max, def);
}

static void macroFromJson(const cJSON *voice, macro_osc_data_t *m){
    macroDefaults(m);
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(voice, "macro_osc");
    if(!cJSON_IsObject(o)) return;      // saved before presets held them: the defaults
    m->source = macroJsonInt(o, "source", VOICE_SOURCES - 1, m->source);
    m->model = macroJsonInt(o, "model", MACRO_OSC_MODELS - 1, m->model);
    m->harmonics = macroJsonInt(o, "harmonics", 100, m->harmonics);
    m->timbre = macroJsonInt(o, "timbre", 100, m->timbre);
    m->morph = macroJsonInt(o, "morph", 100, m->morph);
    m->decay = macroJsonInt(o, "decay", 100, m->decay);
    m->lpg_colour = macroJsonInt(o, "lpg_colour", 100, m->lpg_colour);
    m->lpg = macroJsonInt(o, "lpg", 1, m->lpg);
    m->aux = macroJsonInt(o, "aux", 1, m->aux);
}

static int hexDigit(char c){
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static void wormFromJson(const cJSON *voice, int vid){
    worm_data_t *w = &data[vid].worm;
    wormDefaults(vid);
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(voice, "worm");
    if(!cJSON_IsObject(o)) return;
    w->mode = macroJsonInt(o, "mode", WORM_MODES - 1, w->mode);
    w->x = macroJsonInt(o, "x", 100, w->x);
    w->y = macroJsonInt(o, "y", 100, w->y);
    w->z = macroJsonInt(o, "z", 100, w->z);
    w->speed = macroJsonInt(o, "speed", 100, w->speed);
    w->once = macroJsonInt(o, "once", 1, w->once);
    worm_extras_t *e = &worm_extras[vid];
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "text");
    if(cJSON_IsString(v)) wormSetText(vid, v->valuestring);
    v = cJSON_GetObjectItemCaseSensitive(o, "values");
    const int m = macroJsonInt(o, "values_mode", 255, WORM_NO_VALUES), n = worm_values(m);
    if(n && cJSON_IsString(v)){
        e->mode = m;
        const char *s = v->valuestring;
        for(int i = 0; i < n; i++){         // (too short or damaged: what the mode starts with)
            const int hi = *s ? hexDigit(*s++) : -1, lo = *s ? hexDigit(*s++) : -1, x = hi * 16 + lo;
            e->value[i] = hi < 0 || lo < 0 || x > 100 ? WORM_VALUE_DEFAULT : x;
        }
    }
    w->extras = worm_extras_set(vid, e);
}

// a voice's own envelope, of a preset without "envelopes" (from before 2026-12-26); false: it had it off
static bool envFromVoice(const cJSON *voice, env_data_t *d){
    d->attack = macroJsonInt(voice, "adsr_attack", msLut[255], msLut[112]);
    d->decay = macroJsonInt(voice, "adsr_decay", msLut[255], msLut[138]);
    d->sustain = macroJsonInt(voice, "adsr_sustain", 100, 100);
    d->release = macroJsonInt(voice, "adsr_release", msLut[255], msLut[192]);
    return macroJsonInt(voice, "adsr_active", 1, 1);
}

cJSON* buildPreset(const char* name){
    char buf[20];
    cJSON *val;

    cJSON *preset = cJSON_CreateObject();

    //add name
    cJSON* presetName =  cJSON_CreateString(name);
    cJSON_AddItemToObject(preset, "presetName", presetName);

    cJSON *paramData = cJSON_CreateObject();
    cJSON_AddItemToObject(preset, "paramData", paramData);
    cJSON *voiceParamArray = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "voiceParameters", voiceParamArray);

    for(int i=0; i<2; i++){
        cJSON* paramObject = cJSON_CreateObject();
        val = cJSON_CreateString (itoa((int)data[i].trig_mode_latch, buf, 10));
        cJSON_AddItemToObject(paramObject, "trig_mode_latch", val); 
        val = cJSON_CreateString (itoa(data[i].volume, buf, 10));
        cJSON_AddItemToObject(paramObject, "volume", val);  
        val = cJSON_CreateString (itoa(data[i].pan, buf, 10));
        cJSON_AddItemToObject(paramObject, "pan", val);
        val = cJSON_CreateString (itoa(data[i].pitch, buf, 10));
        cJSON_AddItemToObject(paramObject, "pitch", val);
        val = cJSON_CreateString (itoa(data[i].pitch_cv_active, buf, 10));
        cJSON_AddItemToObject(paramObject, "pitch_cv_active", val);
        val = cJSON_CreateString (itoa(data[i].playback_speed, buf, 10));
        cJSON_AddItemToObject(paramObject, "playback_speed", val);
        val = cJSON_CreateString (itoa(data[i].delay_send, buf, 10));
        cJSON_AddItemToObject(paramObject, "delay_send", val);
        if(i){
            val = cJSON_CreateString (itoa(pbs_state_v1, buf, 10));
            cJSON_AddItemToObject(paramObject, "pbs_state", val);
            val = cJSON_CreateString (itoa(play_state_v1, buf, 10));
            cJSON_AddItemToObject(paramObject, "play_state", val);
        }else{
            val = cJSON_CreateString (itoa(pbs_state_v0, buf, 10));
            cJSON_AddItemToObject(paramObject, "pbs_state", val);
            val = cJSON_CreateString (itoa(play_state_v0, buf, 10));
            cJSON_AddItemToObject(paramObject, "play_state", val);
        }
        // dist_drive and dist_active as ever (255 at most: older firmware reads a table of 256
        // with it), the rest in keys of its own
        cJSON_AddItemToObject(paramObject, "dist_drive", cJSON_CreateString(itoa(data[i].dist_drive > 255 ? 255 : data[i].dist_drive, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_active", cJSON_CreateString(itoa(data[i].dist_type != DIST_OFF, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_type", cJSON_CreateString(itoa(data[i].dist_type, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_more", cJSON_CreateString(itoa(data[i].dist_drive > 255 ? data[i].dist_drive - 255 : 0, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_level", cJSON_CreateString(itoa(data[i].dist_level, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_bits", cJSON_CreateString(itoa(data[i].dist_bits, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_snap", cJSON_CreateString(itoa(data[i].dist_snap, buf, 10)));
        // the filter (2026-12; the old filter_base, filter_width and filter_q are not kept)
        cJSON_AddItemToObject(paramObject, "filter_is_active", cJSON_CreateString(itoa(data[i].filter.is_active, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_type", cJSON_CreateString(itoa(data[i].filter.type, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_slope24", cJSON_CreateString(itoa(data[i].filter.slope24, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_cutoff", cJSON_CreateString(itoa(data[i].filter.cutoff, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_res", cJSON_CreateString(itoa(data[i].filter.res, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_width_oct", cJSON_CreateString(itoa(data[i].filter.width, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_morph", cJSON_CreateString(itoa(data[i].filter.morph, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_track", cJSON_CreateString(itoa(data[i].filter.track, buf, 10)));
        val = cJSON_CreateString (itoa(data[i].play_state.mode, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_mode", val);
        val = cJSON_CreateString (itoa(data[i].play_state.start, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_start", val);
        val = cJSON_CreateString (itoa(data[i].play_state.loop_start, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_start", val);
        val = cJSON_CreateString (itoa(data[i].play_state.loop_end, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_end", val);
        val = cJSON_CreateString (itoa(data[i].play_state.loop_position, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_position", val);
        val = cJSON_CreateString (itoa(data[i].play_state.loop_length, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_length", val);
        macroToJson(paramObject, &data[i].macro);
        wormToJson(paramObject, i);
        // the envelope on its volume as firmware 0.2 and older has it, a voice's own; this one reads "envelopes" below
        int n;
        const int k = voice_env(i, &n);
        const env_data_t *e = &effectData.env[k < 0 ? i : k];
        const struct { const char *key; int v; } ak[] = {{"adsr_attack", e->attack}, {"adsr_decay", e->decay}, {"adsr_sustain", e->sustain}, {"adsr_release", e->release}, {"adsr_active", k >= 0}};
        for(size_t a = 0; a < sizeof(ak) / sizeof(ak[0]); a++) cJSON_AddItemToObject(paramObject, ak[a].key, cJSON_CreateString(itoa(ak[a].v, buf, 10)));

        cJSON_AddItemToArray(voiceParamArray, paramObject);
    }

    cJSON *efx = cJSON_CreateObject();
    cJSON_AddItemToObject(paramData, "effectsParameters", efx);

    //delay parameters
    val = cJSON_CreateString (itoa(effectData.delay.is_active, buf, 10));
    cJSON_AddItemToObject(efx, "delay_is_active", val);
    val = cJSON_CreateString (itoa(effectData.delay.time, buf, 10));
    cJSON_AddItemToObject(efx, "delay_time", val);
    cJSON_AddItemToObject(efx, "delay_note", cJSON_CreateString(itoa(effectData.delay.note, buf, 10)));
    cJSON_AddItemToObject(efx, "tempo_bpm", cJSON_CreateString(itoa(effectData.tempo_bpm, buf, 10)));
    val = cJSON_CreateString (itoa(effectData.delay.pan, buf, 10));
    cJSON_AddItemToObject(efx, "delay_pan", val);
    val = cJSON_CreateString (itoa(effectData.delay.mode, buf, 10));
    cJSON_AddItemToObject(efx, "delay_mode", val);
    val = cJSON_CreateString (itoa(effectData.delay.feedback, buf, 10));
    cJSON_AddItemToObject(efx, "delay_feedback", val);
    val = cJSON_CreateString (itoa(effectData.delay.volume, buf, 10));
    cJSON_AddItemToObject(efx, "delay_volume", val);

    //extin parameters
    val = cJSON_CreateString (itoa(effectData.extInData.is_active, buf, 10));
    cJSON_AddItemToObject(efx, "extin_is_active", val);
    val = cJSON_CreateString (itoa(effectData.extInData.volume, buf, 10));
    cJSON_AddItemToObject(efx, "extin_volume", val);
    val = cJSON_CreateString (itoa(effectData.extInData.pan, buf, 10));
    cJSON_AddItemToObject(efx, "extin_pan", val);
    val = cJSON_CreateString (itoa(effectData.extInData.delay_send, buf, 10));
    cJSON_AddItemToObject(efx, "extin_delay_send", val);

    //reverb parameters
    {
        const reverb_data_t *rv = &effectData.reverb;
        const struct { const char *key; int v; } rk[] = {
            {"reverb_is_active", rv->is_active}, {"reverb_level", rv->level}, {"reverb_time", rv->time},
            {"reverb_damping", rv->damping}, {"reverb_diffusion", rv->diffusion},
            {"reverb_send_v1", rv->send[0]}, {"reverb_send_v2", rv->send[1]}, {"reverb_send_in", rv->in_send}};
        for(size_t k = 0; k < sizeof(rk) / sizeof(rk[0]); k++)
            cJSON_AddItemToObject(efx, rk[k].key, cJSON_CreateString(itoa(rk[k].v, buf, 10)));
    }

    // the LFOs
    cJSON *lfos = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "lfos", lfos);
    for(int k = 0; k < LFOS; k++){
        const lfo_data_t *d = &effectData.lfo[k];
        const struct { const char *key; int v; } lk[] = {{"shape", d->shape}, {"unipolar", d->unipolar}, {"clocked", d->clocked},
            {"hz100", d->hz100}, {"div", d->div}, {"phase", d->phase * LFO_PHASE_DEG}, {"width", d->width}, {"probability", d->chance}, {"restart", d->restart}, {"level", d->level}};
        cJSON *o = cJSON_CreateObject();
        for(size_t i = 0; i < sizeof(lk) / sizeof(lk[0]); i++)
            cJSON_AddItemToObject(o, lk[i].key, cJSON_CreateString(itoa(lk[i].v, buf, 10)));
        cJSON_AddItemToArray(lfos, o);
    }

    // the envelopes (until 2026-12-26 each voice had its own: envFromVoice)
    cJSON *envs = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "envelopes", envs);
    for(int k = 0; k < ENVS; k++){
        const env_data_t *d = &effectData.env[k];
        const struct { const char *key; int v; } ek[] = {{"attack", d->attack}, {"decay", d->decay}, {"sustain", d->sustain}, {"release", d->release}, {"trigger", d->trigger}};
        cJSON *o = cJSON_CreateObject();
        for(size_t i = 0; i < sizeof(ek) / sizeof(ek[0]); i++) cJSON_AddItemToObject(o, ek[i].key, cJSON_CreateString(itoa(ek[i].v, buf, 10)));
        cJSON_AddItemToArray(envs, o);
    }

    cJSON *modMatrixArray = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "modMatrixParameters", modMatrixArray);
    for(int i = 0; i < MTX_SOURCES; i++)       // (older firmware takes the first 8, the CVs)
    {
        cJSON* matrixObject = cJSON_CreateObject();
        val = cJSON_CreateString (itoa(matrix[i].amt, buf, 10));
        cJSON_AddItemToObject(matrixObject, "amount", val);  
        val = cJSON_CreateString (itoa(matrix[i].dst, buf, 10));
        cJSON_AddItemToObject(matrixObject, "destination", val);  
        cJSON_AddItemToArray(modMatrixArray, matrixObject);
    }
    // what a source moves beside its own row's (firmware before 2026-12-25 does not know them)
    cJSON *more = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "modMatrixMore", more);
    for(int i = MTX_SOURCES; i < MTX_ROWS; i++){
        if(matrix[i].dst == MTX_NONE) continue;
        const struct { const char *key; int v; } mk[] = {{"source", matrix[i].src}, {"amount", matrix[i].amt}, {"destination", matrix[i].dst}};
        cJSON *o = cJSON_CreateObject();
        for(size_t k = 0; k < sizeof(mk) / sizeof(mk[0]); k++) cJSON_AddItemToObject(o, mk[k].key, cJSON_CreateString(itoa(mk[k].v, buf, 10)));
        cJSON_AddItemToArray(more, o);
    }

    // the voices' sounds, as in CONFIG.JSN's slots (firmware before 2026-12-23 ignores them)
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *sounds = cJSON_DetachItemFromObjectCaseSensitive(cfg, "slots");
    cJSON_Delete(cfg);
    if(cJSON_IsArray(sounds)) cJSON_AddItemToObject(preset, "sounds", sounds);
    else cJSON_Delete(sounds);
    return preset;
}

static const char *preset_sound(const cJSON *preset, int i){       // its file, NULL: none (an older preset)
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(preset, "sounds"), i), "file");
    return cJSON_IsString(f) && f->valuestring[0] ? f->valuestring : NULL;
}

// a preset's sounds into the slots, those that differ. A sound that is not on the card (or an
// MP3 still to be decoded) leaves the voice its sound: missing gets its bit and name its name
static bool load_sounds(const cJSON *preset, int *missing, char *name, size_t name_sz){
    *missing = 0;
    if(preset_sound(preset, 0) == NULL && preset_sound(preset, 1) == NULL) return true;
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    bool changed = false, ok = cfg != NULL;
    for(int i = 0; i < 2 && ok; i++){
        const char *file = preset_sound(preset, i);
        if(file == NULL || sound_hash(file) == slot_sound[i]) continue;
        const bool fs = strncasecmp(file, "/RAW/", 5) == 0;
        const size_t n = strlen(file);
        char id[USR_NAME_MAX + 1] = "", path[96];
        if((fs || strncasecmp(file, "/USR/", 5) == 0) && n > 9 && n - 9 < sizeof(id)) snprintf(id, sizeof(id), "%.*s", (int)(n - 9), file + 5);
        snprintf(path, sizeof(path), "/sdcard%s", file);
        if(id[0] == 0 || !fileExists(path) || (fs && mp3NeedsConversion(id))){
            ESP_LOGW("PRESET", "Voice %d: %s is not there", i, file);
            *missing |= 1 << i;
            snprintf(name, name_sz, "%s", id[0] ? id : file);
            continue;
        }
        if(slot_put(cfg, i, fs, id)) changed = true;
        if(cfg_open != NULL) slot_put(cfg_open, i, fs, id);
    }
    if(changed){
        char *text = cJSON_Print(cfg);
        ok = text != NULL && writeJSONFile("/sdcard/CONFIG.JSN", text);
        free(text);
        if(ok){
            slot_sounds_read(cfg);
            assignAudioFiles();         // (opens only those that changed)
        }
    }
    cJSON_Delete(cfg);
    return ok;
}

void loadParams(cJSON* preset){

    //Get param data 
    cJSON *paramData = cJSON_GetObjectItemCaseSensitive(preset, "paramData");
    if(paramData == NULL){
        ESP_LOGE("PRESET", "Couldn't fetch paramData from preset");
        return;
    } 

    //Get presetName
    cJSON *nameObject = cJSON_GetObjectItemCaseSensitive(preset, "presetName");
    if(nameObject == NULL){
        ESP_LOGE("PRESET", "Couldn't fetch nameObject from preset");
        return;
    } 
    snprintf(current_preset_name, sizeof(current_preset_name), "%s", cJSON_IsString(nameObject) ? nameObject->valuestring : "");

    //Get voice param data
    cJSON *paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "voiceParameters");
    if(paramObject == NULL){
        ESP_LOGE("PRESET", "Couldn't fetch paramObject from preset");
        return;
    } 

    for(int i=0; i<2; i++){
        cJSON *voiceParams = cJSON_GetArrayItem(paramObject, i);
        data[i].trig_mode_latch = macroJsonInt(voiceParams, "trig_mode_latch", 1, 0);
        // Set trig mode
        if(data[i].trig_mode_latch)
            enableTrigModeLatch(i);
        else
            disableTrigModeLatch(i);
        data[i].volume = macroJsonInt(voiceParams, "volume", 200, 100);
        data[i].pan = presetInt(cJSON_GetObjectItemCaseSensitive(voiceParams, "pan"), -16384, 16384, 0);
        data[i].pitch = macroJsonInt(voiceParams, "pitch", 24, 12);
        data[i].pitch_cv_active = macroJsonInt(voiceParams, "pitch_cv_active", 255, PITCH_CV_OFF);  // "1" (the old On): Semitones
        if(data[i].pitch_cv_active >= PITCH_CV_MODES) data[i].pitch_cv_active = PITCH_CV_SEMITONES;
        data[i].playback_speed = presetInt(cJSON_GetObjectItemCaseSensitive(voiceParams, "playback_speed"), -16384, 16384, 16384);
        data[i].delay_send = macroJsonInt(voiceParams, "delay_send", 100, 0);
        if(i){
            pbs_state_v1 = macroJsonInt(voiceParams, "pbs_state", 1, 1);
            play_state_v1 = macroJsonInt(voiceParams, "play_state", SLICE, SINGLE);
        }else{
            pbs_state_v0 = macroJsonInt(voiceParams, "pbs_state", 1, 1);
            play_state_v0 = macroJsonInt(voiceParams, "play_state", SLICE, SINGLE);
        }
        data[i].dist_drive = macroJsonInt(voiceParams, "dist_drive", 255, 0);
        // (before 2026-12-20: on or off only, which is Soft)
        data[i].dist_type = macroJsonInt(voiceParams, "dist_type", DIST_TYPES - 1, macroJsonInt(voiceParams, "dist_active", 1, 0) ? DIST_SOFT : DIST_OFF);
        data[i].dist_drive += macroJsonInt(voiceParams, "dist_more", DIST_DRIVE_MAX - 255, 0);
        data[i].dist_level = macroJsonInt(voiceParams, "dist_level", 1, 0);
        data[i].dist_bits = macroJsonInt(voiceParams, "dist_bits", DIST_BITS_MAX, 0);
        data[i].dist_snap = macroJsonInt(voiceParams, "dist_snap", 1, 0);
        // the filter: a preset from before 2026-12 (filter_base, _width, _q) gets the defaults
        filterDefaults(&data[i].filter);
        data[i].filter.is_active = macroJsonInt(voiceParams, "filter_is_active", 1, 0);
        data[i].filter.type = macroJsonInt(voiceParams, "filter_type", VF_TYPES - 1, data[i].filter.type);
        data[i].filter.slope24 = macroJsonInt(voiceParams, "filter_slope24", 1, data[i].filter.slope24);
        data[i].filter.cutoff = macroJsonInt(voiceParams, "filter_cutoff", 511, data[i].filter.cutoff);
        data[i].filter.res = macroJsonInt(voiceParams, "filter_res", 100, data[i].filter.res);
        data[i].filter.width = macroJsonInt(voiceParams, "filter_width_oct", FILTER_WIDTH_STEPS, data[i].filter.width);
        if(data[i].filter.width < 1) data[i].filter.width = 1;
        data[i].filter.morph = macroJsonInt(voiceParams, "filter_morph", 100, data[i].filter.morph);
        data[i].filter.track = macroJsonInt(voiceParams, "filter_track", 100, data[i].filter.track);
        data[i].play_state.mode = macroJsonInt(voiceParams, "play_state_mode", 255, SINGLE);
        if(data[i].play_state.mode > SLICE) data[i].play_state.mode = SINGLE;   // a damaged preset
        data[i].play_state.start = macroJsonInt(voiceParams, "play_state_start", 800, 0);
        data[i].play_state.loop_start = macroJsonInt(voiceParams, "play_state_loop_start", 800, 0);
        data[i].play_state.loop_end = macroJsonInt(voiceParams, "play_state_loop_end", 800, 800);
        data[i].play_state.loop_position = macroJsonInt(voiceParams, "play_state_loop_position", 800, 0);
        data[i].play_state.loop_length = macroJsonInt(voiceParams, "play_state_loop_length", 800, 800);
        macroFromJson(voiceParams, &data[i].macro);
        wormFromJson(voiceParams, i);
    }

    //delay
    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "effectsParameters");
    effectData.delay.is_active = macroJsonInt(paramObject, "delay_is_active", 1, 0);
    effectData.delay.time = macroJsonInt(paramObject, "delay_time", 1500, 250);
    effectData.delay.note = macroJsonInt(paramObject, "delay_note", TEMPO_NOTES - 1, TEMPO_NOTE_OFF);
    effectData.tempo_bpm = presetInt(cJSON_GetObjectItemCaseSensitive(paramObject, "tempo_bpm"), TEMPO_MIN, TEMPO_MAX, TEMPO_DEFAULT);
    effectData.delay.pan = macroJsonInt(paramObject, "delay_pan", 128, 64);
    effectData.delay.mode = macroJsonInt(paramObject, "delay_mode", 1, 0);
    effectData.delay.feedback = macroJsonInt(paramObject, "delay_feedback", 100, 32);
    effectData.delay.volume = macroJsonInt(paramObject, "delay_volume", 200, 50);

    //extin
    effectData.extInData.is_active = macroJsonInt(paramObject, "extin_is_active", 1, 0);
    effectData.extInData.volume = macroJsonInt(paramObject, "extin_volume", 200, 100);
    effectData.extInData.pan = presetInt(cJSON_GetObjectItemCaseSensitive(paramObject, "extin_pan"), -16384, 16384, 0);
    effectData.extInData.delay_send = macroJsonInt(paramObject, "extin_delay_send", 100, 0);

    //reverb (presets from before it: off, its defaults)
    {
        reverb_data_t *rv = &effectData.reverb;
        reverbDefaults(rv);
        rv->is_active = macroJsonInt(paramObject, "reverb_is_active", 1, 0);
        rv->level = macroJsonInt(paramObject, "reverb_level", 100, rv->level);
        rv->time = macroJsonInt(paramObject, "reverb_time", 100, rv->time);
        rv->damping = macroJsonInt(paramObject, "reverb_damping", 100, rv->damping);
        rv->diffusion = macroJsonInt(paramObject, "reverb_diffusion", 100, rv->diffusion);
        rv->send[0] = macroJsonInt(paramObject, "reverb_send_v1", 100, 0);
        rv->send[1] = macroJsonInt(paramObject, "reverb_send_v2", 100, 0);
        rv->in_send = macroJsonInt(paramObject, "reverb_send_in", 100, 0);
    }


    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "lfos");
    for(int k = 0; k < LFOS; k++){              // (a preset without them: as new)
        const cJSON *o = cJSON_GetArrayItem(paramObject, k);
        lfo_data_t *d = &effectData.lfo[k];
        lfo_defaults(d);
        d->shape = presetInt(cJSON_GetObjectItemCaseSensitive(o, "shape"), 0, LFO_SHAPES - 1, d->shape);
        d->unipolar = presetInt(cJSON_GetObjectItemCaseSensitive(o, "unipolar"), 0, 1, d->unipolar);
        d->clocked = presetInt(cJSON_GetObjectItemCaseSensitive(o, "clocked"), 0, 1, d->clocked);
        d->hz100 = presetInt(cJSON_GetObjectItemCaseSensitive(o, "hz100"), LFO_HZ_MIN, LFO_HZ_MAX, d->hz100);
        d->div = presetInt(cJSON_GetObjectItemCaseSensitive(o, "div"), 0, LFO_DIVS - 1, d->div);
        d->phase = presetInt(cJSON_GetObjectItemCaseSensitive(o, "phase"), 0, 360 - LFO_PHASE_DEG, 0) / LFO_PHASE_DEG;
        d->width = presetInt(cJSON_GetObjectItemCaseSensitive(o, "width"), 1, 99, d->width);
        d->chance = presetInt(cJSON_GetObjectItemCaseSensitive(o, "probability"), 0, 100, d->chance);
        d->restart = presetInt(cJSON_GetObjectItemCaseSensitive(o, "restart"), 0, 2, d->restart);
        d->level = presetInt(cJSON_GetObjectItemCaseSensitive(o, "level"), 0, 100, d->level);
    }

    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "envelopes");
    for(int k = 0; k < ENVS; k++){
        const cJSON *o = cJSON_GetArrayItem(paramObject, k);
        env_data_t *d = &effectData.env[k];
        env_defaults(d, k);
        d->attack = macroJsonInt(o, "attack", msLut[255], d->attack);
        d->decay = macroJsonInt(o, "decay", msLut[255], d->decay);
        d->sustain = macroJsonInt(o, "sustain", 100, d->sustain);
        d->release = macroJsonInt(o, "release", msLut[255], d->release);
        d->trigger = macroJsonInt(o, "trigger", ENV_TRIGGERS - 1, d->trigger);
    }

    paramObject = cJSON_GetObjectItemCaseSensitive(paramData,"modMatrixParameters");
    matrix_clear();
    for(int i = 0; i < MTX_SOURCES; i++)
    {
        cJSON *matrixParams = cJSON_GetArrayItem(paramObject, i);
        matrix[i].amt = presetInt(cJSON_GetObjectItemCaseSensitive(matrixParams, "amount"), i < 2 ? 0 : -100, 100, 0);
        // rows 1 and 2 are the voices' pitch (matrix_clear)
        const int dst = presetInt(cJSON_GetObjectItemCaseSensitive(matrixParams, "destination"), 0, MTX_COUNT, MTX_NONE);
        if(i >= 2 && dst < MTX_COUNT && !dst_refused(i, i, dst) && !(i >= CV_JACKS && dst == MTX_CLOCK)) matrix[i].dst = dst;
    }
    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "modMatrixMore");
    for(int i = MTX_SOURCES; i < MTX_ROWS; i++){
        cJSON *o = cJSON_GetArrayItem(paramObject, i - MTX_SOURCES);
        const int src = presetInt(cJSON_GetObjectItemCaseSensitive(o, "source"), 0, MTX_SOURCES, 0);
        const int dst = presetInt(cJSON_GetObjectItemCaseSensitive(o, "destination"), 0, MTX_COUNT, MTX_NONE);
        if(src < 2 || src >= MTX_SOURCES || dst == MTX_NONE || dst >= MTX_COUNT || dst_refused(i, src, dst) || (src >= CV_JACKS && dst == MTX_CLOCK)) continue;
        matrix[i] = (matrix_ui_row_t){src, dst, presetInt(cJSON_GetObjectItemCaseSensitive(o, "amount"), -100, 100, 0)};
    }

    // a preset with an envelope for each voice: Envelopes 1 and 2 on their volumes
    if(!cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(paramData, "envelopes")))
        for(int v = 0; v < 2; v++)
            if(envFromVoice(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(paramData, "voiceParameters"), v), &effectData.env[v]))
                matrix[MTX_ENVS + v] = (matrix_ui_row_t){MTX_ENVS + v, v ? MTX_V1_VOLUME : MTX_V0_VOLUME, 100};
    audioVoicesAnew();

    //pass param data to audio thread
    xQueueOverwrite(v1_queue, (void*) &data[1]);
    xQueueOverwrite(v0_queue, (void*) &data[0]);
    xQueueOverwrite(eff_queue, &effectData);
    xQueueOverwrite(playbackspeed_state_queue_v0, (void*)&pbs_state_v0);
    xQueueOverwrite(playbackspeed_state_queue_v1, (void*)&pbs_state_v1);
    xQueueOverwrite(mode_queue_v0, (void*)&data[0].play_state);
    xQueueOverwrite(mode_queue_v1, (void*)&data[1].play_state);

    send_matrix();

    settings_saved();
    // (at the start the slots keep what they had: another sound than the preset's shows as unsaved)
    for(int i = 0; i < 2; i++) if(preset_sound(preset, i) != NULL) saved_sound[i] = sound_hash(preset_sound(preset, i));
    //ESP_LOGI("UI", "Successfully loaded preset data");
}

static void initParamsFromPreset(char* presetName, char* bankName){
    cJSON *root = NULL, *bank = NULL, *preset = NULL;
    if(strcasecmp(bankName, "") == 0){    
        //bankName is empty, get first available bank and load preset at index 0        
        list_t* file_list = read_banks();
        list_item_t *first = list_get_item(file_list, 0);
        if(first != NULL) snprintf(bankName, BANK_NAME_SZ, "%s", (char*)first->value);
        list_free(file_list);
    }
    root = getBankRoot(bankName);
    if(root != NULL)bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
    else ESP_LOGE("MENU", "Error loading bank from file");
    if(bank != NULL){
        if(strcmp(presetName, "") == 0){
            preset = cJSON_GetArrayItem(bank, 0);   
            //getting preset at index 0        
            cJSON *pn = cJSON_GetObjectItemCaseSensitive(preset, "presetName");
            if(cJSON_IsString(pn)) snprintf(presetName, PRESET_NAME_SZ, "%s", pn->valuestring);
            savePresetConfig(presetName, bankName);
        }
        //getPresetByName returns detached object, make sure to free, else memory leak
        preset = getPresetByName(presetName, root);         
        if(preset != NULL){
            loadParams(preset);
            cJSON_Delete(preset);
        }else ESP_LOGE("MENU", "Error preset from bank");
    }else ESP_LOGE("MENU", "Error loading bank");
    cJSON_Delete(root);
}



// the main screen, the first time: the UI task, once the audio is ready (ui.c)
void menuShowMain(void)
{
    main_shown = true;
    TFT_fillScreen(TFT_BLACK);
    TFT_resetclipwin();
    menuTFTPrintMainMenus();
    menusys_set_active_item(_ms, M_MAIN);       // entered now: its panels drawn
}

void initMenu(QueueHandle_t ui_queue_v0, QueueHandle_t ui_queue_v1, QueueHandle_t effect_queue, QueueHandle_t cv_queue_v0, QueueHandle_t cv_queue_v1, QueueHandle_t _mode_queue_v0, QueueHandle_t _mode_queue_v1, QueueHandle_t matrix_event_queue, QueueHandle_t ev_queue){
    v0_queue = ui_queue_v0;
    v1_queue = ui_queue_v1;
    eff_queue = effect_queue;
    playbackspeed_state_queue_v0 = cv_queue_v0;
    playbackspeed_state_queue_v1 = cv_queue_v1;
    mode_queue_v0 = _mode_queue_v0;
    mode_queue_v1 = _mode_queue_v1;
    m_event_queue = matrix_event_queue;
    ui_ev_queue = ev_queue;
    playViewInit(ev_queue);
    loadPresetConfig(current_preset_name, sizeof(current_preset_name), current_bank, sizeof(current_bank));
    for(int i = 0; i < 2; i++){
        macroDefaults(&data[i].macro);
        wormDefaults(i);
    }
    {
        cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
        slot_sounds_read(cfg);
        cJSON_Delete(cfg);
    }
    sourcesDefaults();
    settings_saved();       // the defaults, when there is no preset to load
    send_matrix();
    initParamsFromPreset(current_preset_name, current_bank);
    tz_index = initTimezone();
    ss_index = initScreensaver();
    lp_index = initLongPress();
    preview_on = initPreview();
    swap_cv67 = initSwapCV67();
    voice_start = initVoiceStart();
    audioSelfStart(voice_start);
    initClock(&clock_pulses);
    audioClockPulses(clock_pulses);
    // the main screen is drawn by menuShowMain once the audio is ready (the boot logo till then)

    // using indentation to somewhat indicate levels of menus
    _ms = menusys_create();
    menusys_new_item(_ms, M_MAIN);
    menusys_item_set_default_cb(_ms, M_MAIN, main_menu_def_handler);

    menusys_new_item(_ms, M_PLAY);
    menusys_item_set_default_cb(_ms, M_PLAY, play_def_handler);
            menusys_new_item(_ms, M_VOICE);
            menusys_item_set_default_cb(_ms, M_VOICE, voice_def_handler);
                menusys_new_item(_ms, M_DISTORTION);
                menusys_item_set_default_cb(_ms, M_DISTORTION, distortion_def_handler);
                menusys_new_item(_ms, M_FILTER);
                menusys_item_set_default_cb(_ms, M_FILTER, filter_def_handler);
                menusys_new_item(_ms, M_ADSR);
                menusys_item_set_default_cb(_ms, M_ADSR, adsr_def_handler);
                menusys_new_item(_ms, M_MACRO_OSC);
                menusys_item_set_default_cb(_ms, M_MACRO_OSC, macro_def_handler);
                    menusys_new_item(_ms, M_WORM_TEXT);
                    menusys_item_set_default_cb(_ms, M_WORM_TEXT, worm_text_def_handler);
                    menusys_new_item(_ms, M_WORM_VALUES);
                    menusys_item_set_default_cb(_ms, M_WORM_VALUES, worm_values_def_handler);
                menusys_new_item(_ms, M_CV_MATRIX);
                menusys_item_set_default_cb(_ms, M_CV_MATRIX, matrix_def_handler);
            menusys_new_item(_ms, M_EFFECTS);
            menusys_item_set_default_cb(_ms, M_EFFECTS, effects_def_handler);
                menusys_new_item(_ms, M_DELAY);
                menusys_item_set_default_cb(_ms, M_DELAY, delay_def_handler);
            menusys_new_item(_ms, M_EXTERNAL_IN);
            menusys_item_set_default_cb(_ms, M_EXTERNAL_IN, extin_def_handler);
            menusys_new_item(_ms, M_REVERB);
            menusys_item_set_default_cb(_ms, M_REVERB, reverb_def_handler);
            menusys_new_item(_ms, M_TEMPO);
            menusys_item_set_default_cb(_ms, M_TEMPO, tempo_def_handler);
            menusys_new_item(_ms, M_LFOS);
            menusys_item_set_default_cb(_ms, M_LFOS, lfos_def_handler);
            menusys_new_item(_ms, M_LFO);
            menusys_item_set_default_cb(_ms, M_LFO, lfo_def_handler);
            menusys_new_item(_ms, M_ENVS);
            menusys_item_set_default_cb(_ms, M_ENVS, envs_def_handler);

        menusys_new_item(_ms, M_SLOT_TYPESELECT);
        menusys_item_set_default_cb(_ms, M_SLOT_TYPESELECT, typeselect_def_handler);
            menusys_new_item(_ms, M_SLOT_FILEBROWSER);
            menusys_item_set_default_cb(_ms, M_SLOT_FILEBROWSER, filebrowser_def_handler);
                menusys_new_item(_ms, M_SLOT_DECODING);
                menusys_item_set_default_cb(_ms, M_SLOT_DECODING, decoding_def_handler);
            menusys_new_item(_ms, M_SLOT_USER);
            menusys_item_set_default_cb(_ms, M_SLOT_USER, userfilebrowser_def_handler);

    menusys_new_item(_ms, M_BROWSE);
    menusys_item_set_default_cb(_ms, M_BROWSE, browse_def_handler);
        // Tag and Text share the query input and the results screen (M_BROWSE_TAG_RESULTS)
        menusys_new_item(_ms, M_BROWSE_TAG);
        menusys_item_set_default_cb(_ms, M_BROWSE_TAG, browse_query_def_handler);
            menusys_new_item(_ms, M_BROWSE_TAG_RESULTS);
            menusys_item_set_default_cb(_ms, M_BROWSE_TAG_RESULTS, browse_search_results_def_handler);
        menusys_new_item(_ms, M_BROWSE_SEARCH);
        menusys_item_set_default_cb(_ms, M_BROWSE_SEARCH, browse_query_def_handler);
        menusys_new_item(_ms, M_BROWSE_ID);
        menusys_item_set_default_cb(_ms, M_BROWSE_ID, browse_id_def_handler);
            menusys_new_item(_ms, M_BROWSE_ID_RESULT);
            menusys_item_set_default_cb(_ms, M_BROWSE_ID_RESULT, browse_id_res_def_handler);
        menusys_new_item(_ms, M_BROWSE_USER);
        menusys_item_set_default_cb(_ms, M_BROWSE_USER, browse_user_def_handler);

    menusys_new_item(_ms, M_RECORD);
    menusys_item_set_default_cb(_ms, M_RECORD, record_def_handler);
        menusys_new_item(_ms, M_REC_FILES);
        menusys_item_set_default_cb(_ms, M_REC_FILES, rec_files_def_handler);
            menusys_new_item(_ms, M_REC_COPY);
            menusys_item_set_default_cb(_ms, M_REC_COPY, rec_copy_def_handler);
            menusys_new_item(_ms, M_WAVE);
            menusys_item_set_default_cb(_ms, M_WAVE, wave_def_handler);
                menusys_new_item(_ms, M_REC_RENAME);
                menusys_item_set_default_cb(_ms, M_REC_RENAME, rec_rename_def_handler);
            menusys_new_item(_ms, M_REC_KIT);
            menusys_item_set_default_cb(_ms, M_REC_KIT, rec_kit_def_handler);

    menusys_new_item(_ms, M_TAPE);
    menusys_item_set_default_cb(_ms, M_TAPE, menuTape);
        menusys_new_item(_ms, M_TAPE_SETUP);
        menusys_item_set_default_cb(_ms, M_TAPE_SETUP, menuTapeSetup);
        menusys_new_item(_ms, M_TAPE_LIST);
        menusys_item_set_default_cb(_ms, M_TAPE_LIST, menuTapeList);
        menusys_new_item(_ms, M_TAPE_NAME);
        menusys_item_set_default_cb(_ms, M_TAPE_NAME, menuTapeName);
    menuTapeSettings();

    menusys_new_item(_ms, M_PRESET);
    menusys_item_set_default_cb(_ms, M_PRESET, preset_def_handler);  
        menusys_new_item(_ms, M_PRESET_P);
        menusys_item_set_default_cb(_ms, M_PRESET_P, presets_menu_def_handler); 
            menusys_new_item(_ms, M_PRESET_NEW);
            menusys_item_set_default_cb(_ms, M_PRESET_NEW, preset_new_def_handler);
        menusys_new_item(_ms, M_PRESET_B);
        menusys_item_set_default_cb(_ms, M_PRESET_B, banks_menu_def_handler); 
            menusys_new_item(_ms, M_PRESET_BANK_NEW);
            menusys_item_set_default_cb(_ms, M_PRESET_BANK_NEW, preset_bank_new_def_handler);

    menusys_new_item(_ms, M_MORE);
    menusys_item_set_default_cb(_ms, M_MORE, more_def_handler);
        menusys_new_item(_ms, M_ABOUT);
        menusys_item_set_default_cb(_ms, M_ABOUT, about_def_handler);
        menusys_new_item(_ms, M_GAME);
        menusys_item_set_default_cb(_ms, M_GAME, game_def_handler);
        menusys_new_item(_ms, M_CV_CAL);
        menusys_item_set_default_cb(_ms, M_CV_CAL, cvcal_def_handler);
        menusys_new_item(_ms, M_SETTINGS);
        menusys_item_set_default_cb(_ms, M_SETTINGS, settings_def_handler);
            menusys_new_item(_ms, M_SETTINGS_WIFI);
            menusys_item_set_default_cb(_ms, M_SETTINGS_WIFI, settings_wifi_def_handler);
            menusys_new_item(_ms, M_SETTINGS_INPUT);
            menusys_item_set_default_cb(_ms, M_SETTINGS_INPUT, settings_input_def_handler);

    menusys_new_item(_ms, M_LIVE);
    menusys_item_set_default_cb(_ms, M_LIVE, live_def_handler);

    menusys_all_set_ev_cb(_ms, EV_TIMER_REPEATING_SLOW, timer_handler);
    menusys_set_active_item(_ms, M_MAIN);

}

