#pragma once
#include "freertos/FreeRTOS.h"
#ifndef pdTRUE
#define pdTRUE 1
#endif
int uxQueueMessagesWaitingFromISR(QueueHandle_t q);
int xQueueReceive(QueueHandle_t q, void *item, int ticks);
