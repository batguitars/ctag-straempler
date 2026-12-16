#pragma once
#ifdef __cplusplus
extern "C" {
#endif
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
/* the simulator does not track a task's state: eTaskGetState reports eRunning for any task */
typedef enum { eRunning = 0, eReady, eBlocked, eSuspended, eDeleted, eInvalid } eTaskState;
eTaskState eTaskGetState(TaskHandle_t task);
#define xPortGetCoreID() 0
int sched_yield(void);

/* task notifications (one notification value per task, index 0 only) */
typedef enum { eNoAction = 0, eSetBits, eIncrement, eSetValueWithOverwrite, eSetValueWithoutOverwrite } eNotifyAction;
BaseType_t xTaskGenericNotify(TaskHandle_t task, uint32_t value, eNotifyAction action, uint32_t *prev_value);
#define xTaskNotify(task, value, action) xTaskGenericNotify((task), (value), (action), NULL)
#define xTaskNotifyAndQuery(task, value, action, prev) xTaskGenericNotify((task), (value), (action), (prev))
#define xTaskNotifyFromISR(task, value, action, woken) ((void)(woken), xTaskNotify((task), (value), (action)))
BaseType_t xTaskNotifyGive(TaskHandle_t task);
#define vTaskNotifyGiveFromISR(task, woken) ((void)(woken), (void)xTaskNotifyGive(task))
uint32_t ulTaskNotifyTake(BaseType_t clear_on_exit, TickType_t ticks);
BaseType_t xTaskNotifyWait(uint32_t clear_on_entry, uint32_t clear_on_exit, uint32_t *value, TickType_t ticks);

#ifdef __cplusplus
}
#endif
