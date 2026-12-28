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
#include "menu_priv.h"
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
#include "link_sync.h"
#include "menu_utils.h"
#include "menu_types.h"
#include "audio_luts.h"
#include "menu_items.h"
#include "macro_osc.h"
#include "worm.h"
#include "menutft_utils.h"
#include "gpio.h"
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
#include "esp_timer.h"
#include "game.h"
#include "menu_tape.h"
#include "tape_deck.h"
#include <stdlib.h>

#define N_MAIN_MENUS 6

// a slot set from the web page whose sound is being decoded
static set_slot_t web_slot;
static bool web_decoding = false;

param_data_t data [2]; //data that gets displayed
EXT_RAM_BSS_ATTR worm_extras_t menu_worm_extras[2];   // the WORM's text and values (their number is in data)
effect_data_t effectData;
bool pbs_state_v0, pbs_state_v1;

const char *menuPresetName(void){ return current_preset_name; }
const param_data_t *menuVoiceSettings(int vid){ return &data[vid ? 1 : 0]; }
const matrix_ui_row_t *menuMatrix(void){ return matrix; }

void print_current_preset(void){
    char s[PRESET_NAME_SZ + 2];
    snprintf(s, sizeof(s), "%s%s", current_preset_name, menuPresetUnsaved() ? "*" : "");
    menuTFTPrintCurrentPresetSettings("Current preset: ", s);
}
int current_fb_pos = 0;
menu_fb_state_t fb_state;

menusys_t *_ms = NULL;
QueueHandle_t v0_queue = NULL;
QueueHandle_t v1_queue = NULL;
QueueHandle_t eff_queue = NULL;
QueueHandle_t playbackspeed_state_queue_v0 = NULL;
QueueHandle_t playbackspeed_state_queue_v1 = NULL;
QueueHandle_t mode_queue_v0 = NULL;
QueueHandle_t mode_queue_v1 = NULL;
QueueHandle_t menu_ev_queue = NULL;
voice_play_state_t play_state_v0 = SINGLE, play_state_v1 = SINGLE;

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

bool place_forgotten(unsigned *seen){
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
            for(int v = 0; v < 2; v++) audioScopeFlat(v, true);     // fell silent while another page showed: its flat line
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
            // (a silent voice takes a new model or mode at its next trigger: the name set in the menu stays)
            if(audioScopeSounds((int)(intptr_t)event_data)) menuTFTUpdateMacroModel((int)(intptr_t)event_data);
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


void namesFree(names_t *n){
    for(int i = 0; i < n->count; i++) free(n->items[i]);
    free(n->items);
    n->items = NULL;
    n->count = 0;
}

void namesAdd(names_t *n, const char *s){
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
void turn_percent(uint8_t *v, int n){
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
    if(worm_speaks_text(m)) snprintf(s, sizeof(s), "%s", menu_worm_extras[vid].text);
    else if(n) snprintf(s, sizeof(s), "%d%s", n, menu_worm_extras[vid].mode == m ? ", edited" : "");
    menuTFTPrintValueFit(6, s);
}

// Voice > Source: the rows of what the voice plays. A sample's in Slice mode: Source, Sound and
// Mode, the others have no effect
static const char *const *sourceRows(int vid, int *n){
    switch(data[vid].macro.source){
        case VOICE_SOURCE_WORM: *n = n_worm_menus; return worm_menus;
        case VOICE_SOURCE_MACRO_OSC: *n = n_macro_menus; return macro_menus;
        case VOICE_SOURCE_LINK: *n = n_link_menus; return link_menus;
        default: *n = data[vid].play_state.mode == SLICE ? 3 : n_playmode_menus; return playmode_menus;
    }
}

// the setting in a row of that page
static int sourceSid(int source, int row){
    if(row == 0) return SID_SOURCE;
    if(source == VOICE_SOURCE_SAMPLE) return row == 1 ? 0 : SID_MODE + row - 2;     // (1: Sound, a page)
    return (source == VOICE_SOURCE_WORM ? SID_WORM_MODE : SID_MO_MODEL) + row - 1;  // (Link's: menu_link.c)
}

// back from the sound lists to the voice's Source: the chosen file plays at once
static int slot_back(void){
    assignAudioFiles();
    return M_MACRO_OSC;
}

static void voiceEnvelope(int vid);     // (with the envelopes' pages)
static int voiceEnvelopeOpen(int vid);

static int voice_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_MACRO_OSC, M_FILTER, M_ADSR, M_DISTORTION};
    const int menu_items[] = {SID_VOLUME, SID_PAN, SID_PITCH, SID_PITCH_CV_ACTIVE, SID_PBSPEED, SID_DELAY_SEND, SID_REVERB_SEND, SID_CHORUS_SEND, SID_TRIG_TYPE};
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
            if(sid == SID_REVERB_SEND || sid == SID_CHORUS_SEND){       // (the effect's, not the voice's: its page shows it too)
                turn_percent(sid == SID_REVERB_SEND ? &effectData.reverb.send[vid] : &effectData.chorus.send[vid], event == EV_FWD ? steps : -steps);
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
    if(rows == link_menus) linkRows(PRINT_ALL);
    if(rows == playmode_menus) menuTFTPrintSourceSound(vid);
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

// Voice > Source: what the voice plays (Source: Sample, Macro Osc, WORM or Link) and its settings: a
// sample's Sound and play mode, where Link's sound comes from, the Macro Osc's or the WORM's (other rows). Like the Filter page: press selects a row, turning changes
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
            if(rows == link_menus && event == EV_TIMER_REPEATING_FAST) linkRows(-1);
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
                if(rows == link_menus && menu_pos > 0){
                    linkTurn(menu_pos, dir);
                    break;
                }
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
            if(rows == playmode_menus && menu_pos == 1){        // Sound: the lists
                _state_data = (void*) vid;
                return M_SLOT_TYPESELECT;
            }
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &items);
            if(!selected && rows == link_menus && menu_pos > 0) linkRelease();
            break;
        case EV_LONG_PRESS:
            if(selected){       // one step back: release the value first
                selected = 0;
                menuTFTSelectMenuItem(&menu_pos, selected, rows, &items);
                if(rows == link_menus && menu_pos > 0) linkRelease();
                break;
            }
            return M_VOICE;
        default:
            break;
    }
    return 0;
}

static void wormExtrasSend(int vid){
    data[vid].worm.extras = worm_extras_set(vid, &menu_worm_extras[vid]);
    xQueueOverwrite(vid ? v1_queue : v0_queue, (void*) &data[vid]);
}

// printable ASCII, no spaces around it; nothing left: the text it starts with
void wormSetText(int vid, const char *s){
    char *t = menu_worm_extras[vid].text;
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
            snprintf(input, sizeof(input), "%s", menu_worm_extras[vid].text);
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
    if(menu_worm_extras[vid].mode == w->mode) memcpy(worm_shown, menu_worm_extras[vid].value, n);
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
        snprintf(value, sizeof(value), "%s", menu_worm_extras[vid].mode == m ? "Press" : "(not edited)");
    }
    menuTFTWormValueText(name, value, selected);
    TH_BROWSER(name, pos, n + 1);
}

static int worm_values_def_handler(int it_id, int event, void* event_data){
    static int pos = 0, selected = 0;
    const int vid = _state_voice ? 1 : 0;
    const int m = data[vid].worm.mode, n = worm_values(m);
    worm_extras_t *e = &menu_worm_extras[vid];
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
    menuTFTSetDimRows(distortion_menus, t == DIST_OFF ? ~1u : t == DIST_CRUSH ? 1u << 3 : (1u << 4) | (1u << 5));
}

static int distortion_def_handler(int it_id, int event, void* event_data){
    const int menu_items[] = {SID_DIST_ACTIVE, SID_DIST, SID_DIST_MIX, SID_DIST_LEVEL, SID_DIST_BITS, SID_DIST_SNAP};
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
            if(uxQueueMessagesWaiting(menu_ev_queue) == 0){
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
    if(graph_due && event != EV_ENTERED_MENU && uxQueueMessagesWaiting(menu_ev_queue) == 0){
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


// Effects > Reverb: Clouds' reverb (components/macro_osc/reverb.cc), a send effect
void reverbDefaults(reverb_data_t *r){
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
    const int menu_states[] = {M_DELAY, M_EXTERNAL_IN, M_REVERB, M_COMPRESSOR, M_CHORUS};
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
    const int menu_items[] = {SID_EXTIN_ACTIVE, SID_EXTIN_VOLUME, SID_EXTIN_PAN, SID_EXTIN_DELAY_SEND, SID_REVERB_SEND, SID_CHORUS_SEND};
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
            else if(menu_items[menu_pos] == SID_CHORUS_SEND) turn_percent(&effectData.chorus.in_send, event == EV_FWD ? steps : -steps);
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
    static char shown[5][32];
    char s[5][32];
    link_status_t l;
    link_status(&l);
    int clock;
    const int clock_cv = clock_jack();
    const float bpm = audioTempo(&clock);
    if(clock_cv || l.on) snprintf(s[0], sizeof(s[0]), "%.1f%s", bpm, clock_cv ? "" : " (Link)");
    else snprintf(s[0], sizeof(s[0]), "%d", effectData.tempo_bpm);
    snprintf(s[1], sizeof(s[1]), "Press in time");
    if(clock_cv) snprintf(s[2], sizeof(s[2]), "CV %d (%s)", clock_cv, clock == 1 ? "running" : "no clock");
    else snprintf(s[2], sizeof(s[2]), "set in CV Matrix");
    snprintf(s[3], sizeof(s[3]), "%d", clock_pulses);
    if(l.on) snprintf(s[4], sizeof(s[4]), "On, %d device%s", l.peers, l.peers == 1 ? "" : "s");
    else snprintf(s[4], sizeof(s[4]), "Off");
    for(int i = 0; i < n_tempo_menus; i++){
        if(row == -1 ? strcmp(shown[i], s[i]) == 0 : row != PRINT_ALL && row != i) continue;
        strcpy(shown[i], s[i]);
        menuTFTPrintRowValue(i, s[i]);
    }
}

static void tempo_set(int bpm){
    effectData.tempo_bpm = bpm < TEMPO_MIN ? TEMPO_MIN : bpm > TEMPO_MAX ? TEMPO_MAX : bpm;
    xQueueOverwrite(eff_queue, &effectData);
    link_tempo(effectData.tempo_bpm);           // (for all in its session, if it is on)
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
                { link_status_t l; link_status(&l); tempo_set((l.on ? (int)(l.bpm + 0.5f) : effectData.tempo_bpm) + dir * encoderSteps(SID_TEMPO)); }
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
            if(menu_pos == 4) return M_LINK;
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
int voice_env(int vid, int *n){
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


static void voice_sound_show(int page){
    const int vid = (int) _state_voice;
    if(page == M_VOICE) menuTFTPrintVoiceSound(vid, data[vid].macro.source);
    if(page == M_MACRO_OSC && data[vid].macro.source == VOICE_SOURCE_SAMPLE) menuTFTPrintSourceSound(vid);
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
    if(ev == EV_TIMER_REPEATING_FAST) menuLinkKeep();
    menusys_process_ev(_ms, ev, ev_data);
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
    menu_ev_queue = ev_queue;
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
    menuLinkInit();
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
            menusys_new_item(_ms, M_COMPRESSOR);
            menusys_item_set_default_cb(_ms, M_COMPRESSOR, compressor_def_handler);
            menusys_new_item(_ms, M_CHORUS);
            menusys_item_set_default_cb(_ms, M_CHORUS, chorus_def_handler);
            menusys_new_item(_ms, M_TEMPO);
            menusys_item_set_default_cb(_ms, M_TEMPO, tempo_def_handler);
            menusys_new_item(_ms, M_LINK);
            menusys_item_set_default_cb(_ms, M_LINK, link_def_handler);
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
        menusys_new_item(_ms, M_TAPE_MIXER);
        menusys_item_set_default_cb(_ms, M_TAPE_MIXER, menuTapeMixer);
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
