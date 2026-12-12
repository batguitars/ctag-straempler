#pragma once
#include "freertos/FreeRTOS.h"

typedef struct sim_task *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack_depth,
                                   void *arg, UBaseType_t prio, TaskHandle_t *handle, BaseType_t core);
#define xTaskCreate(fn, name, stack, arg, prio, handle) \
    xTaskCreatePinnedToCore((fn), (name), (stack), (arg), (prio), (handle), tskNO_AFFINITY)

/* only a task deleting itself (NULL or its own handle) is supported */
void vTaskDelete(TaskHandle_t task);
void vTaskDelay(TickType_t ticks);
void vTaskDelayUntil(TickType_t *prev_wake, TickType_t increment);
#define xTaskDelayUntil(prev, inc) (vTaskDelayUntil((prev), (inc)), pdTRUE)
TickType_t xTaskGetTickCount(void);
#define xTaskGetTickCountFromISR() xTaskGetTickCount()
TaskHandle_t xTaskGetCurrentTaskHandle(void);
const char *pcTaskGetName(TaskHandle_t task);
#define taskYIELD() sched_yield()
#define portYIELD() sched_yield()
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task);
#define xPortGetCoreID() 0
int sched_yield(void);

/* task notifications (simplified: a counting value per task) */
BaseType_t xTaskNotifyGive(TaskHandle_t task);
uint32_t ulTaskNotifyTake(BaseType_t clear_on_exit, TickType_t ticks);
