#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "audio_utils.h"
#include "esp_heap_caps.h"
#include "audio_types.h"
#include <string.h>

// The voices' file buffers (plan for a wider Pitch CV range, step 2): per voice a first
// buffer (the sound's start, played at once on a trigger) and two it reads into in turn.
// SD_BUF_SZ: one buffer, also the size of one card read and of a slice's cached start
// (PSRAM). At speed s a buffer lasts SD_BUF_SZ / 4 / 44100 / s seconds (8 KB: 46 ms at
// speed 1, 5.8 ms at 8): the card must read the next one in that time.
// SD_BUF_PSRAM 1: the six buffers in PSRAM instead of internal RAM (6 x 32 KB would not fit
// there). Change both with -D (e.g. the simulator: cmake -DCMAKE_C_FLAGS=...).
#ifndef SD_BUF_SZ
#define SD_BUF_SZ 8192
#endif
#ifndef SD_BUF_PSRAM
#define SD_BUF_PSRAM 0
#endif
#define SD_BUF_CAPS (SD_BUF_PSRAM ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL)
_Static_assert(SD_BUF_SZ % 512 == 0 && SD_BUF_SZ >= 4096, "SD_BUF_SZ: whole card sectors, at least 4 KB");


/**
 * @brief Initialise a play mode object which holds all data, which is needed for data loading from a file
 * 
 * @return voice_play_mode_t* 
 */

void init_play_mode(voice_play_mode_t* pm);


/**
 * @brief fills given audio buffer with data from a given audiofile in one shot mode
 * 
 * @param playback_engine object which holds information on sample positon
 * @param buffer audio buffer which gets filled
 * @param file audio file from where data should be read
 */

void fill_buffer_one_shot(void* playback_engine, void* buffer, void* file);


/**
 * @brief fills given audio buffer with data from a given audiofile in loop mode
 * 
 * @param playback_engine object which holds information on sample positon
 * @param buffer audio buffer which gets filled
 * @param file audio file from where data should be read
 */

void fill_buffer_loop(void* playback_engine, void* buffer, void* file);


/**
 * @brief fills given audio buffer with data from a given audiofile in pipo mode
 * 
 * @param _playback_engine object which holds information on sample positon
 * @param _buffer audio buffer which gets filled
 * @param _file audio file from where data should be read
 */

void fill_buffer_pipo(void* _playback_engine, void* _buffer, void* _file);


/**
 * @brief calls the callback function for filling a voice buffer
 * 
 * @param playback_engine holds the playback function
 * @param buffer audio buffer which gets filled
 * @param file audio file from where data should be read
 */

void fill_audio_buffer(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file, SemaphoreHandle_t* mutex);


/**
 * @brief needs to be called when sample is retriggered, takes care of loading the buffer from the selected start point
 * 
 * @param playback_engine holds the playback function
 * @param buffer audio buffer which gets filled
 * @param file audio file from where data should be read
 */

bool jump_to_start(voice_play_mode_t* playback_engine, audio_b_t* first_buffer, audio_b_t* second_buffer, audio_f_t* file, SemaphoreHandle_t* mutex, bool cached, uint32_t most);
// (most: the bytes of the sound's start the first buffer plays, if it holds as many)


/**
 * @brief needs to be called when the start, the end or the direction changes, not while the
 *        first buffer plays: loads it unless it holds the sound's start already
 * 
 * @param playback_engine holds the playback function
 * @param buffer first buffer which gets played first when sample is triggered
 * @param file file from where data should be read
 */

void refill_first_buf(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file, SemaphoreHandle_t* mutex);

// a card read more of the sound's start into the first buffer, up to most bytes; true: more is left to read
bool extend_first_buf(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file, SemaphoreHandle_t* mutex, uint32_t most);

// for a file just opened: fast seeking, if its fragments fit in the table
void fast_seek_on(audio_f_t* file);

// for a file just opened: its first buffer loaded, and the play position after it (called
// holding the voice's file_mutex)
void open_first_buf(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file);
