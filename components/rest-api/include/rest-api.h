#pragma once
#include <stdbool.h>

void startRestAPI();
// the UI task's answer to EV_SET_APIKEY: was the key saved
void restAPIKeyStored(bool ok);
void stopRestAPI();
void setRestAPIUserReceiveOn();
void setRestAPIUserReceiveOff();

// last upload from the web page, for the menu's top bar
enum { UPLOAD_IDLE = 0, UPLOAD_RUNNING, UPLOAD_DONE, UPLOAD_FAILED };
void restAPIGetUploadStatus(int *state, int *progress);