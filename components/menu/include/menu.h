#pragma once
#include <stdbool.h>
#include "cJSON.h"
#include "ui_events.h"
#include "audio_types.h"
#include "recorder.h"

void menuShowMain(void);     // the main screen, the first time (once the audio is ready)
void initMenu();
void menuProcessEvent(int ev, void * ev_data);     // EV_GAME_LEAVE: ends the game
const char *menuPresetName(void);  // the preset loaded or saved last
// Ableton Link (menu_link.c): its settings from the card; keeps it as they want; what a Link voice plays
void menuLinkInit(void);
void menuLinkKeep(void);
const char *menuLinkFrom(void);
int menuPresetUnsaved(void);       // the settings differ from it since
int menuMainTab(void);            // the main menu's selected tab, 0 Play .. 5 More
struct cJSON;
void menuWormJson(int vid, struct cJSON *o);     // the WORM's text and edited values, as in presets
const param_data_t *menuVoiceSettings(int vid);   // a voice's settings as the menus hold them
const matrix_ui_row_t *menuMatrix(void);     // its MTX_ROWS rows
const rec_cfg_t *menuRecordSettings(void);        // the Rec page's settings
const effect_data_t *menuEffectSettings(void);    // Effects' settings as the menus hold them
// Saves a Freesound API key in CONFIG.JSN and uses it at once (the UI task only); false if
// it could not be saved.
bool menuStoreApiKey(const char *key);
// Renames (a slot holding it follows) or deletes a USR sound (the UI task only): EDIT_...
int menuEditSound(const edit_sound_t *e);
// Puts a sound in a slot as Slot does (the UI task only): SLOT_... of rest-api.h. A Freesound
// sound may have to be decoded first: SLOT_DECODING, and restAPISlotDecoded() at the end.
int menuSetSlot(const set_slot_t *s);
void initParams();
cJSON* buildPreset();
void loadParams(cJSON *filename);

/*
void fwdMenu();
void bwdMenu();
void selectMenuLong();
void selectMenuShort();
void updateMenuTime();
void updateTagList(void*);
*/