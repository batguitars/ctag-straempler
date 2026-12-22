#pragma once

// the button held this long is a long press (ui.c); some menus also draw when it has passed
#define UI_LONG_PRESS_MS 400        // unless set otherwise: longPressMs() (menu_config.h)
#define UI_LIST_MS 400              // from a press to EV_TIMER_COMPLETE, when lists are read

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

typedef enum{
    EV_ENTERED_MENU = -1,
    EV_NONE = 0x0,
    EV_ENC1_FWD = 0x01,
    EV_ENC1_BWD = 0x02,
    EV_ENC1_BT_DWN = 0x04,
    EV_ENC1_BT_UP = 0x08,
    EV_TIMER_REPEATING_SLOW = 0x10,
    EV_TIMER_REPEATING_FAST,
    EV_TIMER_ONE_SHOT,
    EV_TIMER_COMPLETE,
    EV_TIMER_MENU_FB,
    EV_FWD,
    EV_BWD,
    EV_SHORT_PRESS,
    EV_LONG_PRESS,
    EV_FREESND_SEARCH_DONE,     // event_data: number of results, -1 on failure
    EV_FREESND_MP3_COMPLETE,
    EV_FREESND_NOT_FOUND,
    EV_PROGRESS_UPDATE,
    EV_DECODING_PROGRESS,
    EV_DECODING_DONE, 
    EV_UPDATE_V0_POS,
    EV_UPDATE_V1_POS,
    EV_SCREENSAVER_START,       // start the screensaver now (test harness)
    EV_SCREENSAVER_STOP,        // end it, the next encoder input counts (test harness)
    EV_WAVE_READY,              // a voice's play screen waveform is worked out (event_data: the voice)
    EV_SCOPE_READY,             // a Macro Osc voice's live waveform has new sound (event_data: the voice)
    EV_SET_APIKEY,              // the web page sent a Freesound API key (event_data: the key, on the heap)
    EV_EDIT_SOUND,              // the web page renames or deletes a sound (event_data: an edit_sound_t, on the heap)
    EV_GAME_LEAVE,              // the game: the button was held to leave it (ui.c)
    EV_SET_SLOT                 // the web page puts a sound in a slot (event_data: a set_slot_t, on the heap)
} ui_ev_t;

typedef struct{
    ui_ev_t event;
    void * event_data;      // EV_ENC1_...: when (esp_timer's low 32 bits, us)
    //struct timeval timestamp;
} ui_ev_ts_t;

// EV_SET_SLOT: slot 0 or 1, a Freesound sound (its id) or a USR sound (its name)
typedef struct{
    int slot, fs;
    char name[65];
} set_slot_t;

// EV_EDIT_SOUND: a USR sound and its new name ("": delete it)
typedef struct{
    char name[65], to[65];
} edit_sound_t;

typedef struct {
    QueueHandle_t ui_evt_queue;
    void *user_data;
} ui_handler_param_t;