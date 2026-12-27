#pragma once
// What the menu's own files share (menu.c, menu_settings.c, menu_matrix.c, menu_presets.c,
// menu_preset_data.c); the other components use menu.h. All of it belongs to the UI task.
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "cJSON.h"
#include "list.h"
#include "menu.h"
#include "menusys.h"
#include "menu_types.h"
#include "menutft.h"
#include "audio_types.h"
#include "worm.h"

// ---- menu.c ----
extern param_data_t data[2];                // the voices' settings, as shown
extern worm_extras_t menu_worm_extras[2];
extern effect_data_t effectData;
extern bool pbs_state_v0, pbs_state_v1;
extern voice_play_state_t play_state_v0, play_state_v1;
extern QueueHandle_t v0_queue, v1_queue, eff_queue, menu_ev_queue;
extern QueueHandle_t playbackspeed_state_queue_v0, playbackspeed_state_queue_v1, mode_queue_v0, mode_queue_v1;
extern menusys_t *_ms;
extern void *_state_data, *_state_voice, *_state_json, *_fb_state;      // from one page to the next
extern int current_fb_pos;
extern menu_fb_state_t fb_state;

typedef struct { char **items; int count; } names_t;       // in PSRAM
void namesFree(names_t *n);
void namesAdd(names_t *n, const char *s);

bool place_forgotten(unsigned *seen);
void turn_percent(uint8_t *v, int n);
void print_current_preset(void);
void wormSetText(int vid, const char *s);
void filterDefaults(filter_data_t *f);
void reverbDefaults(reverb_data_t *r);
void compDefaults(comp_data_t *c);
int compressor_def_handler(int it_id, int event, void *event_data);
void chorusDefaults(chorus_data_t *c);
int chorus_def_handler(int it_id, int event, void *event_data);
int voice_env(int vid, int *n);

// ---- menu_settings.c ----
extern cJSON *cfg_open;                     // CONFIG.JSN while Settings is open
extern int tz_index, ss_index, lp_index;
extern bool preview_on, voice_start, swap_cv67;
int settings_def_handler(int it_id, int event, void* event_data);
int settings_wifi_def_handler(int it_id, int event, void* event_data);
int settings_input_def_handler(int it_id, int event, void* event_data);

// ---- menu_matrix.c ----
extern matrix_ui_row_t matrix[MTX_ROWS];
extern QueueHandle_t m_event_queue;
void send_matrix(void);
void matrix_clear(void);
bool dst_refused(int row, int src, int d);
const char *source_name(int src, char *s, size_t n);
const char *source_moves(int src, bool amount, char *s, size_t n);
int matrix_def_handler(int it_id, int event, void* event_data);

// ---- menu_preset_data.c: the settings to and from a preset, the slots' sounds ----
#define BANK_NAME_SZ   16
#define PRESET_NAME_SZ 13
extern char current_bank[BANK_NAME_SZ], current_preset_name[PRESET_NAME_SZ];
extern uint32_t slot_sound[2], saved_sound[2];
extern uint32_t reset_hash;
bool slot_put(cJSON *cfg, int slot, bool fs, const char *id);
bool slot_store(int slot, bool fs, const char *id);
void slot_sounds_read(const cJSON *cfg);
uint32_t sound_hash(const char *file);
void settings_saved(void);
uint32_t settings_hash(void);
void macroDefaults(macro_osc_data_t *m);
void wormDefaults(int vid);
void sourcesDefaults(void);
bool load_sounds(const cJSON *preset, int *missing, char *name, size_t name_sz);
void initParamsFromPreset(char* presetName, char* bankName);

// ---- menu_link.c ----
void linkRows(int row);                     // Voice > Source with Link: its rows from 1 on
void linkTurn(int row, int dir);
void linkRelease(void);
int link_def_handler(int it_id, int event, void* event_data);

// ---- menu_presets.c: the Preset, Banks and Live pages ----
list_t *read_banks(void);
void live_draw(const char *say);
int preset_def_handler(int it_id, int event, void* event_data);
int presets_menu_def_handler(int it_id, int event, void* event_data);
int banks_menu_def_handler(int it_id, int event, void* event_data);
int preset_new_def_handler(int it_id, int event, void* event_data);
int preset_bank_new_def_handler(int it_id, int event, void* event_data);
int live_def_handler(int it_id, int event, void* event_data);
