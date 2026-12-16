#pragma once
#include "cJSON.h"

void menuShowMain(void);     // the main screen, the first time (once the audio is ready)
void initMenu();
void menuProcessEvent(int ev, void * ev_data);
int menuMainTab(void);            // the main menu's selected tab, 0 Play .. 5 More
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