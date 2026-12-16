#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "freertos/FreeRTOS.h"

typedef struct sim_timer *TimerHandle_t;
typedef void (*TimerCallbackFunction_t)(TimerHandle_t);

/* Callbacks run on one timer service thread, as in FreeRTOS. */
TimerHandle_t xTimerCreate(const char *name, TickType_t period, UBaseType_t auto_reload,
                           void *id, TimerCallbackFunction_t cb);
BaseType_t xTimerStart(TimerHandle_t t, TickType_t ticks_to_wait);
BaseType_t xTimerStop(TimerHandle_t t, TickType_t ticks_to_wait);
BaseType_t xTimerReset(TimerHandle_t t, TickType_t ticks_to_wait);
BaseType_t xTimerChangePeriod(TimerHandle_t t, TickType_t period, TickType_t ticks_to_wait);
BaseType_t xTimerDelete(TimerHandle_t t, TickType_t ticks_to_wait);
BaseType_t xTimerIsTimerActive(TimerHandle_t t);
void *pvTimerGetTimerID(TimerHandle_t t);
#define xTimerStartFromISR(t, woken) xTimerStart((t), 0)
#define xTimerStopFromISR(t, woken)  xTimerStop((t), 0)
#define xTimerResetFromISR(t, woken) xTimerReset((t), 0)

#ifdef __cplusplus
}
#endif
