#pragma once
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "audio_types.h"
#include "dsp_lib.h"
#include "fill_buffer.h"

void initAudio(QueueHandle_t ui_queue_v0, QueueHandle_t ui_queue_v1, QueueHandle_t eff_queue, 
    QueueHandle_t cv_queue_v0, QueueHandle_t cv_queue_v1, QueueHandle_t _mode_handle_v0, QueueHandle_t _mode_handle_v1, 
    QueueHandle_t matrix_event_queue, QueueHandle_t ui_ev_q);
void assignAudioFiles();
void enableTrigModeLatch(uint8_t vid);
void disableTrigModeLatch(uint8_t vid);




