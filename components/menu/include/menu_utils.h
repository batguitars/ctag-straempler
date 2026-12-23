#pragma once
#include "audio.h"
#include "audio_luts.h"
#include "audio_utils.h"
#include "menu_types.h"
#include "list.h"



/**
 * @brief increments/decrements ui - general voice parameters at certain index
 * 
 * @param data      pointer to data
 * @param index     index of submenu parameter
 * @param vid       voice id
 * @param pbs_state pointer to array that holds current playback speed state 
 * @param handle    QueueHandle to playback speed queue
 */
/**
 * @brief how many single steps one click of the encoder is worth for a value (sid, a
 * submenu_ids_t): 1 when turned slowly; turned fast (clicks under ENC_FAST_US apart, on the
 * same value) the value's fast step, doubled after ENC_FASTER_CLICKS fast clicks in a row.
 * Switches, lists and semitones always 1. Call once per click.
 */
int encoderSteps(int sid);
/* before each click's event: when it happened (esp_timer's low 32 bits), not when the menus
 * get to it: clicks that waited for a busy screen would look fast */
void encoderClick(uint32_t at_us);

void incParamValue(param_data_t* data, int index, int vid, bool* pbs_state , matrix_ui_row_t* matrix, QueueHandle_t handle);
void stepMacroValue(macro_osc_data_t* data, int index, int dir);
void stepWormValue(worm_data_t* data, int index, int dir);
void decParamValue(param_data_t* data, int index, int vid, bool* pbs_state, matrix_ui_row_t* matrix, QueueHandle_t handle);

/**
 * @brief increments/decrements ui - adsr parameters at certain index
 * 
 * @param data      pointer to data
 * @param adsrIndex pointer to array that holds the current indexes, used for LUT
 * @param index     index of parameter 
 */
void incADSRValue(adsr_data_t* data, uint16_t* adsrIndex, int index);
void decADSRValue(adsr_data_t* data, uint16_t* adsrIndex, int index);

/**
 * @brief increments/decrements ui - filter parameters at certain index
 * 
 * @param data      pointer to filter data
 * @param index     index of submenu parameter
 */
void incFilterValue(filter_data_t* data, int index);
void decFilterValue(filter_data_t* data, int index);

/**
 * @brief increments/decrements ui - playmode parameters at certain index
 * 
 * @param data      pointer to playmode data
 * @param index     index of submenu parameter
 */
void incPlaymodeValue(play_state_data_t* data, int index, QueueHandle_t mode_handle);
void decPlaymodeValue(play_state_data_t* data, int index, QueueHandle_t mode_handle);

void stepItemAmount(matrix_ui_row_t* matrix, int source, int dir);


/**
 * @brief   increments/decrements ui - delay parameters at certain index
 * 
 * @param delay     pointer to delay data
 * @param index     index of submenu parameter
 */

void incDelayValue(delay_data_t* delay, int index);
void decDelayValue(delay_data_t* delay, int index);


/**
 * @brief   increments/decrements ui - extin parameters at certain index
 * 
 * @param extin     pointer to delay data
 * @param index     index of submenu parameter
 */

void incExtInValue(ext_in_data_t* extin, int index);
void decExtInValue(ext_in_data_t* extin, int index);


/**
 * @brief increments/decrements setting parameters at certain index
 * 
 * @param tz        pointer to time_shift variable
 * @param index     index of submenu parameter
 */
// change a setting edited in place (SID_TIMEZONE, SID_SCREENSAVER, SID_LONG_PRESS): *value is its index
void incSettingsItem(int *value, int index);
void decSettingsItem(int *value, int index);
