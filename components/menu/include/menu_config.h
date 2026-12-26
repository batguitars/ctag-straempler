#pragma once
#include <stddef.h>
#include <stdbool.h>
#include "cJSON.h"
#include "recorder.h"

// Timezone setting: an index into the list of zones offered in Settings
int timezoneCount(void);
const char *timezoneLabel(int idx);
void applyTimezone(int idx);           // sets TZ, so localtime() shows local time
int initTimezone(void);                // loads the zone from CONFIG.JSN and applies it
void storeTimezone(cJSON *settings, int idx);

// Screensaver setting: an index into the timeouts offered in Settings (Off, 1 min, ...)
int screensaverOptionCount(void);
const char *screensaverLabel(int idx);
void applyScreensaver(int idx);        // sets the screensaver's timeout
int initScreensaver(void);             // loads the timeout from CONFIG.JSN and applies it
void storeScreensaver(cJSON *settings, int idx);
// Long press setting: an index into the times offered in Settings (0.25 s, 0.3 s, ...)
int longPressOptionCount(void);
const char *longPressLabel(int idx);
void applyLongPress(int idx);          // used from the next press on
int initLongPress(void);               // loads it from CONFIG.JSN and applies it
void storeLongPress(cJSON *settings, int idx);
int longPressMs(void);                 // held this long, the encoder's press is a long one
bool initSwapCV67(void);               // Swap CV 6/7: loads it from CONFIG.JSN and applies it
void storeSwapCV67(cJSON *settings, bool on);
// Ableton Link (settings.link): on by itself, the channel and the Delay (ms, or -beats) of a voice's Source
void initLink(bool *on, char *from, size_t size, int *delay);
bool storeLink(bool on, const char *from, int delay);           // false: not saved
void initClock(int *pulses);  // Play > Tempo's clock, from CONFIG.JSN
bool storeClock(int pulses);
bool initPreview(void);
void storePreview(cJSON *settings, bool on);
bool initVoiceStart(void);
void storeVoiceStart(cJSON *settings, bool on);

// Record menu settings: stored in CONFIG.JSN as settings.record
void initRecordSettings(rec_cfg_t *cfg);   // defaults, then what CONFIG.JSN has
void storeRecordSettings(cJSON *settings, const rec_cfg_t *cfg);
int recordMaxLengthCount(void);            // the lengths offered, in seconds
int recordMaxLength(int idx);
int recordMaxLengthIndex(int seconds);     // the nearest offered length

/**
 * @brief compares current in memory wifi-settings with wifi-settings in config.jsn
 * 
 * @param curSettings   pointer to current wifi-settings
 * @return int          1 if changed, 0 otherwise
 */
int wifiSettingsChanged(cJSON* curSettings);

/**
 * @brief Saves current preset/bank names to config
 * 
 * @param preset        name of current preset
 * @param bank          name of current bank
 */
bool savePresetConfig(const char* preset, const char* bank);


/**
 * @brief loads preset/bank names from config
 * 
 * @param preset        name of current preset
 * @param bank          name of current bank
 */
void loadPresetConfig(char* presetName, size_t presetNameSz, char* bankName, size_t bankNameSz);

/**
 * @brief               validates if config file has correct structure and formatting
 * 
 * @return int          returns -1 if not valid, else 1
 */
int validateConfig();