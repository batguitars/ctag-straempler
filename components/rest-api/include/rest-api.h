#pragma once
#include <stdbool.h>

void startRestAPI();
// the UI task's answer to EV_SET_APIKEY: was the key saved
void restAPIKeyStored(bool ok);
// the UI task's answer to EV_SET_SLOT
enum { SLOT_SET = 0, SLOT_DECODING, SLOT_NO_SOUND, SLOT_FAILED, SLOT_BUSY };
void restAPISlotAnswer(int result);
// the UI task's answer to EV_EDIT_SOUND
enum { EDIT_DONE = 0, EDIT_NO_SOUND, EDIT_NAME_TAKEN, EDIT_IN_SLOT, EDIT_BUSY, EDIT_FAILED };
void restAPIEditAnswer(int result);
// after SLOT_DECODING: the sound is decoded and in the slot (ok), or it failed
void restAPISlotDecoded(bool ok);
void stopRestAPI();
void setRestAPIUserReceiveOn();
void setRestAPIUserReceiveOff();

// last upload from the web page, for the menu's top bar
enum { UPLOAD_IDLE = 0, UPLOAD_RUNNING, UPLOAD_DONE, UPLOAD_FAILED };
void restAPIGetUploadStatus(int *state, int *progress);