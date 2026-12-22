// for sampler_test.c: one thread, no scheduler
#pragma once
#include <stdint.h>
typedef void *SemaphoreHandle_t, *QueueHandle_t, *TaskHandle_t;
#define portMAX_DELAY 0
#define xSemaphoreTake(a, b) ((void)(a))
#define xSemaphoreGive(a) ((void)(a))
