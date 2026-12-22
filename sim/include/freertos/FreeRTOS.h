/*
 * Simulator: the subset of the FreeRTOS API the firmware uses, on top of pthreads
 * (implementation in sim/src/freertos_sim.c).
 *
 * Differences from the module: every task is a host thread and they all run at once
 * (the module has two cores, so the firmware must already be safe with that); task
 * priorities and core affinity are ignored; stack sizes are not enforced.
 */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "sdkconfig.h"

typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef uint32_t TickType_t;
typedef uint8_t StackType_t;

#define pdFALSE  0
#define pdTRUE   1
#define pdPASS   pdTRUE
#define pdFAIL   pdFALSE
#define errQUEUE_EMPTY 0
#define errQUEUE_FULL  0

#define configTICK_RATE_HZ      CONFIG_FREERTOS_HZ
#define portTICK_PERIOD_MS      ((TickType_t)1000 / configTICK_RATE_HZ)
#define portTICK_RATE_MS        portTICK_PERIOD_MS
#define portMAX_DELAY           ((TickType_t)0xffffffffUL)
#define pdMS_TO_TICKS(ms)       ((TickType_t)(((uint64_t)(ms) * configTICK_RATE_HZ) / 1000U))
#define pdTICKS_TO_MS(t)        ((uint32_t)(((uint64_t)(t) * 1000U) / configTICK_RATE_HZ))
#define configMAX_PRIORITIES    25
#define tskNO_AFFINITY          0x7fffffff

/* critical sections: one process-wide recursive lock */
typedef struct { int unused; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED { 0 }
void sim_critical_enter(void);
void sim_critical_exit(void);
#define taskENTER_CRITICAL(mux)         sim_critical_enter()
#define taskEXIT_CRITICAL(mux)          sim_critical_exit()
#define taskENTER_CRITICAL_ISR(mux)     sim_critical_enter()
#define taskEXIT_CRITICAL_ISR(mux)      sim_critical_exit()
#define portENTER_CRITICAL(mux)         sim_critical_enter()
#define portEXIT_CRITICAL(mux)          sim_critical_exit()
#define portENTER_CRITICAL_ISR(mux)     sim_critical_enter()
#define portEXIT_CRITICAL_ISR(mux)      sim_critical_exit()
#define portYIELD_FROM_ISR(...)         do {} while (0)
#define portNUM_PROCESSORS              2

/* opaque static buffers (the simulator allocates on the heap anyway) */
typedef struct { void *p[16]; } StaticSemaphore_t;
typedef StaticSemaphore_t StaticQueue_t;
typedef struct { void *p[16]; } StaticTask_t;
typedef struct { void *p[16]; } StaticTimer_t;
typedef struct { void *p[16]; } StaticEventGroup_t;

/* attributes used by ESP-IDF code */
#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif
#ifndef DRAM_ATTR
#define DRAM_ATTR
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif
#ifndef RTC_DATA_ATTR
#define RTC_DATA_ATTR
#endif

#ifdef __cplusplus
}
#endif
