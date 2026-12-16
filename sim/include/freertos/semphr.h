#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

typedef QueueHandle_t SemaphoreHandle_t;

/* Semaphores are queues of zero-size items, as in FreeRTOS. Mutexes are recursive-safe
 * only through the *Recursive* calls, as in FreeRTOS. */
SemaphoreHandle_t sim_semaphore_create(UBaseType_t max, UBaseType_t initial, int is_mutex);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks);
TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t s);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t ticks);
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s);
UBaseType_t uxSemaphoreGetCount(SemaphoreHandle_t s);

#define xSemaphoreCreateMutex()                 sim_semaphore_create(1, 1, 1)
#define xSemaphoreCreateRecursiveMutex()        sim_semaphore_create(1, 1, 2)
#define xSemaphoreCreateBinary()                sim_semaphore_create(1, 0, 0)
#define xSemaphoreCreateCounting(max, init)     sim_semaphore_create((max), (init), 0)
#define xSemaphoreCreateMutexStatic(buf)        sim_semaphore_create(1, 1, 1)
#define xSemaphoreCreateRecursiveMutexStatic(b) sim_semaphore_create(1, 1, 2)
#define xSemaphoreCreateBinaryStatic(buf)       sim_semaphore_create(1, 0, 0)
#define xSemaphoreCreateCountingStatic(m, i, b) sim_semaphore_create((m), (i), 0)
#define vSemaphoreDelete(s)                     vQueueDelete(s)
#define xSemaphoreTakeFromISR(s, woken)         xSemaphoreTake((s), 0)
#define xSemaphoreGiveFromISR(s, woken)         xSemaphoreGive(s)

#ifdef __cplusplus
}
#endif
