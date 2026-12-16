#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "freertos/FreeRTOS.h"

typedef struct sim_queue *QueueHandle_t;

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size);
#define xQueueCreateStatic(len, sz, buf, q) xQueueCreate((len), (sz))
void vQueueDelete(QueueHandle_t q);
BaseType_t xQueueSendToBack(QueueHandle_t q, const void *item, TickType_t ticks);
BaseType_t xQueueSendToFront(QueueHandle_t q, const void *item, TickType_t ticks);
#define xQueueSend(q, item, ticks) xQueueSendToBack((q), (item), (ticks))
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t ticks);
BaseType_t xQueuePeek(QueueHandle_t q, void *item, TickType_t ticks);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q);
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t q);
BaseType_t xQueueReset(QueueHandle_t q);

#define xQueueSendFromISR(q, item, woken)        xQueueSendToBack((q), (item), 0)
#define xQueueSendToBackFromISR(q, item, woken)  xQueueSendToBack((q), (item), 0)
#define xQueueSendToFrontFromISR(q, item, woken) xQueueSendToFront((q), (item), 0)
#define xQueueOverwriteFromISR(q, item, woken)   xQueueOverwrite((q), (item))
#define xQueueReceiveFromISR(q, item, woken)     xQueueReceive((q), (item), 0)
#define uxQueueMessagesWaitingFromISR(q)         uxQueueMessagesWaiting(q)

#ifdef __cplusplus
}
#endif
