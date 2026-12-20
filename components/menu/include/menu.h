#pragma once
#include <stdbool.h>
#include "cJSON.h"

void menuShowMain(void);     // the main screen, the first time (once the audio is ready)
void initMenu();
void menuProcessEvent(int ev, void * ev_data);
const char *menuPresetName(void);  // the preset loaded or saved last
int menuPresetUnsaved(void);       // the settings differ from it since
int menuMainTab(void);            // the main menu's selected tab, 0 Play .. 5 More
// Saves a Freesound API key in CONFIG.JSN and uses it at once (the UI task only); false if
// it could not be saved.
bool menuStoreApiKey(const char *key);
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