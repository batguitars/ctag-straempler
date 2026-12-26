/*
 * Simulator: FreeRTOS tasks, queues, semaphores, timers and event groups on pthreads.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "freertos/event_groups.h"

/* ------------------------------------------------------------------ time */

static struct timespec t0;
static pthread_once_t t0_once = PTHREAD_ONCE_INIT;
static void init_t0(void) { clock_gettime(CLOCK_MONOTONIC, &t0); }

static uint64_t now_us(void)
{
    pthread_once(&t0_once, init_t0);
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)(t.tv_sec - t0.tv_sec) * 1000000ULL + (t.tv_nsec - t0.tv_nsec) / 1000;
}

uint64_t sim_time_us(void) { return now_us(); }

TickType_t xTaskGetTickCount(void)
{
    return (TickType_t)(now_us() * configTICK_RATE_HZ / 1000000ULL);
}

/* absolute CLOCK_MONOTONIC deadline `ticks` from now */
static struct timespec deadline(TickType_t ticks)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    uint64_t ns = (uint64_t)ticks * (1000000000ULL / configTICK_RATE_HZ);
    t.tv_sec += ns / 1000000000ULL;
    t.tv_nsec += ns % 1000000000ULL;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    return t;
}

static void cond_init(pthread_cond_t *c)
{
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(c, &a);
    pthread_condattr_destroy(&a);
}

/* waits on c until pred() or the timeout; returns the final value of the predicate */
#define WAIT_UNTIL(cond_var, mutex, ticks, pred)                                   \
    ({                                                                             \
        int _ok = (pred);                                                          \
        if (!_ok && (ticks) != 0) {                                                \
            if ((ticks) == portMAX_DELAY) {                                        \
                while (!(_ok = (pred))) pthread_cond_wait((cond_var), (mutex));    \
            } else {                                                               \
                struct timespec _dl = deadline(ticks);                             \
                while (!(_ok = (pred))) {                                          \
                    if (pthread_cond_timedwait((cond_var), (mutex), &_dl) == ETIMEDOUT) { \
                        _ok = (pred);                                              \
                        break;                                                     \
                    }                                                              \
                }                                                                  \
            }                                                                      \
        }                                                                          \
        _ok;                                                                       \
    })

/* ------------------------------------------------------------------ critical sections */

static pthread_mutex_t crit_mutex;
static pthread_once_t crit_once = PTHREAD_ONCE_INIT;
static void crit_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&crit_mutex, &a);
}
void sim_critical_enter(void) { pthread_once(&crit_once, crit_init); pthread_mutex_lock(&crit_mutex); }
void sim_critical_exit(void) { pthread_mutex_unlock(&crit_mutex); }

/* ------------------------------------------------------------------ tasks */

struct sim_task {
    pthread_t thread;
    char name[24];
    TaskFunction_t fn;
    void *arg;
    pthread_mutex_t m;
    pthread_cond_t c;
    uint32_t notify;        /* notification value */
    int notify_pending;     /* a notification arrived and was not yet taken */
    int notify_waiting;     /* blocked in xTaskNotifyWait / ulTaskNotifyTake */
    int own;                /* nobody was given its handle: freed when it ends */
};

static __thread struct sim_task *current_task;

static struct sim_task *task_new(const char *name)
{
    struct sim_task *t = calloc(1, sizeof(*t));
    snprintf(t->name, sizeof(t->name), "%s", name ? name : "task");
    pthread_mutex_init(&t->m, NULL);
    cond_init(&t->c);
    return t;
}

static void *task_trampoline(void *p)
{
    struct sim_task *t = p;
    current_task = t;
    t->thread = pthread_self();
    pthread_setname_np(pthread_self(), t->name);
    t->fn(t->arg);
    /* FreeRTOS tasks must not return; treat it like vTaskDelete(NULL) */
    return NULL;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack_depth,
                                   void *arg, UBaseType_t prio, TaskHandle_t *handle, BaseType_t core)
{
    (void)stack_depth; (void)prio; (void)core;
    struct sim_task *t = task_new(name);
    t->fn = fn;
    t->arg = arg;
    if (handle) *handle = t;
    t->own = handle == NULL;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t thread;       /* (t may be gone when this returns) */
    int err = pthread_create(&thread, &a, task_trampoline, t);
    pthread_attr_destroy(&a);
    if (err != 0) {
        if (handle) *handle = NULL;
        free(t);
        return pdFAIL;
    }
    return pdPASS;
}

TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    if (current_task == NULL) current_task = task_new("main");
    return current_task;
}

const char *pcTaskGetName(TaskHandle_t task)
{
    if (task == NULL) task = xTaskGetCurrentTaskHandle();
    return task->name;
}

void vTaskDelete(TaskHandle_t task)
{
    if (task == NULL || task == current_task) {
        if (current_task && current_task->own) {
            pthread_mutex_destroy(&current_task->m);
            pthread_cond_destroy(&current_task->c);
            free(current_task);
            current_task = NULL;
        }
        pthread_exit(NULL);
    }
    fprintf(stderr, "[sim] vTaskDelete of another task (%s) is not supported, ignored\n", task->name);
}

void vTaskDelay(TickType_t ticks)
{
    if (ticks == 0) { sched_yield(); return; }
    struct timespec dl = deadline(ticks);
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &dl, NULL) == EINTR) {}
}

void vTaskDelayUntil(TickType_t *prev_wake, TickType_t increment)
{
    TickType_t target = *prev_wake + increment;
    TickType_t now = xTaskGetTickCount();
    if ((int32_t)(target - now) > 0) vTaskDelay(target - now);
    *prev_wake = target;
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task) { (void)task; return 4096; }

BaseType_t xTaskGenericNotify(TaskHandle_t t, uint32_t value, eNotifyAction action, uint32_t *prev_value)
{
    BaseType_t r = pdPASS;
    pthread_mutex_lock(&t->m);
    if (prev_value) *prev_value = t->notify;
    switch (action) {
    case eNoAction: break;
    case eSetBits: t->notify |= value; break;
    case eIncrement: t->notify++; break;
    case eSetValueWithOverwrite: t->notify = value; break;
    case eSetValueWithoutOverwrite:
        if (t->notify_pending) r = pdFAIL;
        else t->notify = value;
        break;
    }
    t->notify_pending = 1;
    pthread_cond_broadcast(&t->c);
    /* On the module a task waiting for a notification usually runs at once, on the other
     * core or by preemption, while the notifier goes on. Threads here may wait until the
     * notifier blocks, which for the audio task, filling SDL's buffer in a burst, can be a
     * long time: on a retrigger it then plays stale sample data until the file reader has
     * reset the voice. So give a waiting task the moment to take the notification. */
    if (t->notify_waiting && t != current_task) {
        struct timespec dl;
        clock_gettime(CLOCK_MONOTONIC, &dl);
        dl.tv_nsec += 2000000;   /* at most 2 ms */
        if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; }
        while (t->notify_pending && t->notify_waiting)
            if (pthread_cond_timedwait(&t->c, &t->m, &dl) == ETIMEDOUT) break;
    }
    pthread_mutex_unlock(&t->m);
    return r;
}

BaseType_t xTaskNotifyGive(TaskHandle_t t) { return xTaskGenericNotify(t, 0, eIncrement, NULL); }

uint32_t ulTaskNotifyTake(BaseType_t clear_on_exit, TickType_t ticks)
{
    struct sim_task *t = xTaskGetCurrentTaskHandle();
    pthread_mutex_lock(&t->m);
    t->notify_waiting = 1;
    WAIT_UNTIL(&t->c, &t->m, ticks, t->notify > 0);
    t->notify_waiting = 0;
    uint32_t v = t->notify;
    if (v > 0) t->notify = clear_on_exit ? 0 : v - 1;
    t->notify_pending = 0;
    pthread_cond_broadcast(&t->c);   /* a notifier may wait for this (xTaskGenericNotify) */
    pthread_mutex_unlock(&t->m);
    return v;
}

BaseType_t xTaskNotifyWait(uint32_t clear_on_entry, uint32_t clear_on_exit, uint32_t *value, TickType_t ticks)
{
    struct sim_task *t = xTaskGetCurrentTaskHandle();
    pthread_mutex_lock(&t->m);
    if (!t->notify_pending) t->notify &= ~clear_on_entry;
    t->notify_waiting = 1;
    WAIT_UNTIL(&t->c, &t->m, ticks, t->notify_pending);
    t->notify_waiting = 0;
    BaseType_t got = t->notify_pending ? pdTRUE : pdFALSE;
    if (value) *value = t->notify;
    if (got) {
        t->notify &= ~clear_on_exit;
        t->notify_pending = 0;
        pthread_cond_broadcast(&t->c);   /* a notifier may wait for this (xTaskGenericNotify) */
    }
    pthread_mutex_unlock(&t->m);
    return got;
}

/* ------------------------------------------------------------------ queues and semaphores */

struct sim_queue {
    pthread_mutex_t m;
    pthread_cond_t not_empty, not_full;
    UBaseType_t length, item_size, count, head;
    uint8_t *buf;
    int mutex_kind;          /* 0 plain, 1 mutex, 2 recursive mutex */
    struct sim_task *owner;
    int recursion;
};

static struct sim_queue *queue_new(UBaseType_t length, UBaseType_t item_size)
{
    struct sim_queue *q = calloc(1, sizeof(*q));
    pthread_mutex_init(&q->m, NULL);
    cond_init(&q->not_empty);
    cond_init(&q->not_full);
    q->length = length;
    q->item_size = item_size;
    if (item_size) q->buf = calloc(length, item_size);
    return q;
}

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size)
{
    if (length == 0) return NULL;
    return queue_new(length, item_size);
}

void vQueueDelete(QueueHandle_t q)
{
    if (!q) return;
    free(q->buf);
    free(q);
}

static BaseType_t queue_send(QueueHandle_t q, const void *item, TickType_t ticks, int front)
{
    pthread_mutex_lock(&q->m);
    int ok = WAIT_UNTIL(&q->not_full, &q->m, ticks, q->count < q->length);
    if (ok) {
        if (q->item_size) {
            UBaseType_t idx;
            if (front) {
                q->head = (q->head + q->length - 1) % q->length;
                idx = q->head;
            } else {
                idx = (q->head + q->count) % q->length;
            }
            memcpy(q->buf + idx * q->item_size, item, q->item_size);
        }
        q->count++;
        pthread_cond_broadcast(&q->not_empty);
    }
    pthread_mutex_unlock(&q->m);
    return ok ? pdPASS : errQUEUE_FULL;
}

BaseType_t xQueueSendToBack(QueueHandle_t q, const void *item, TickType_t t) { return queue_send(q, item, t, 0); }
BaseType_t xQueueSendToFront(QueueHandle_t q, const void *item, TickType_t t) { return queue_send(q, item, t, 1); }

BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item)
{
    pthread_mutex_lock(&q->m);
    q->count = 0;
    q->head = 0;
    pthread_mutex_unlock(&q->m);
    return queue_send(q, item, 0, 0);
}

static BaseType_t queue_receive(QueueHandle_t q, void *item, TickType_t ticks, int peek)
{
    pthread_mutex_lock(&q->m);
    int ok = WAIT_UNTIL(&q->not_empty, &q->m, ticks, q->count > 0);
    if (ok) {
        if (q->item_size && item) memcpy(item, q->buf + q->head * q->item_size, q->item_size);
        if (!peek) {
            if (q->item_size) q->head = (q->head + 1) % q->length;
            q->count--;
            pthread_cond_broadcast(&q->not_full);
        }
    }
    pthread_mutex_unlock(&q->m);
    return ok ? pdPASS : errQUEUE_EMPTY;
}

BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t t) { return queue_receive(q, item, t, 0); }
BaseType_t xQueuePeek(QueueHandle_t q, void *item, TickType_t t) { return queue_receive(q, item, t, 1); }

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q)
{
    pthread_mutex_lock(&q->m);
    UBaseType_t n = q->count;
    pthread_mutex_unlock(&q->m);
    return n;
}

UBaseType_t uxQueueSpacesAvailable(QueueHandle_t q)
{
    pthread_mutex_lock(&q->m);
    UBaseType_t n = q->length - q->count;
    pthread_mutex_unlock(&q->m);
    return n;
}

BaseType_t xQueueReset(QueueHandle_t q)
{
    pthread_mutex_lock(&q->m);
    q->count = 0;
    q->head = 0;
    pthread_cond_broadcast(&q->not_full);
    pthread_mutex_unlock(&q->m);
    return pdPASS;
}

SemaphoreHandle_t sim_semaphore_create(UBaseType_t max, UBaseType_t initial, int is_mutex)
{
    struct sim_queue *q = queue_new(max, 0);
    q->count = initial;
    q->mutex_kind = is_mutex;
    return q;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks)
{
    BaseType_t r = queue_receive(s, NULL, ticks, 0);
    if (r == pdPASS && s->mutex_kind) s->owner = xTaskGetCurrentTaskHandle();
    return r;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    if (s->mutex_kind) s->owner = NULL;
    return queue_send(s, NULL, 0, 0);
}

BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t ticks)
{
    struct sim_task *me = xTaskGetCurrentTaskHandle();
    if (s->owner == me) { s->recursion++; return pdPASS; }
    BaseType_t r = xSemaphoreTake(s, ticks);
    if (r == pdPASS) s->recursion = 1;
    return r;
}

BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s)
{
    if (s->owner != xTaskGetCurrentTaskHandle()) return pdFAIL;
    if (--s->recursion > 0) return pdPASS;
    return xSemaphoreGive(s);
}

UBaseType_t uxSemaphoreGetCount(SemaphoreHandle_t s) { return uxQueueMessagesWaiting(s); }

TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t s) { return s && s->mutex_kind ? s->owner : NULL; }

eTaskState eTaskGetState(TaskHandle_t task) { return task ? eRunning : eInvalid; }

/* ------------------------------------------------------------------ event groups */

struct sim_event_group {
    pthread_mutex_t m;
    pthread_cond_t c;
    EventBits_t bits;
};

EventGroupHandle_t xEventGroupCreate(void)
{
    struct sim_event_group *g = calloc(1, sizeof(*g));
    pthread_mutex_init(&g->m, NULL);
    cond_init(&g->c);
    return g;
}

void vEventGroupDelete(EventGroupHandle_t g) { free(g); }

EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t bits)
{
    pthread_mutex_lock(&g->m);
    g->bits |= bits;
    EventBits_t v = g->bits;
    pthread_cond_broadcast(&g->c);
    pthread_mutex_unlock(&g->m);
    return v;
}

EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t bits)
{
    pthread_mutex_lock(&g->m);
    EventBits_t v = g->bits;
    g->bits &= ~bits;
    pthread_mutex_unlock(&g->m);
    return v;
}

EventBits_t xEventGroupGetBits(EventGroupHandle_t g)
{
    pthread_mutex_lock(&g->m);
    EventBits_t v = g->bits;
    pthread_mutex_unlock(&g->m);
    return v;
}

EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t bits, BaseType_t clear_on_exit,
                                BaseType_t wait_for_all, TickType_t ticks)
{
    pthread_mutex_lock(&g->m);
    int ok = WAIT_UNTIL(&g->c, &g->m, ticks,
                        wait_for_all ? ((g->bits & bits) == bits) : ((g->bits & bits) != 0));
    EventBits_t v = g->bits;
    if (ok && clear_on_exit) g->bits &= ~bits;
    pthread_mutex_unlock(&g->m);
    return v;
}

/* ------------------------------------------------------------------ software timers */

struct sim_timer {
    struct sim_timer *next;
    TimerCallbackFunction_t cb;
    void *id;
    TickType_t period;
    int auto_reload;
    int active;
    uint64_t expiry_us;
};

static pthread_mutex_t timer_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t timer_c;
static struct sim_timer *timers;
static pthread_once_t timer_once = PTHREAD_ONCE_INIT;

static void *timer_service(void *unused)
{
    (void)unused;
    pthread_setname_np(pthread_self(), "Tmr Svc");
    pthread_mutex_lock(&timer_m);
    for (;;) {
        uint64_t now = now_us(), next = UINT64_MAX;
        struct sim_timer *due = NULL;
        for (struct sim_timer *t = timers; t; t = t->next) {
            if (!t->active) continue;
            if (t->expiry_us <= now) { due = t; break; }
            if (t->expiry_us < next) next = t->expiry_us;
        }
        if (due) {
            if (due->auto_reload) due->expiry_us += (uint64_t)due->period * 1000000ULL / configTICK_RATE_HZ;
            else due->active = 0;
            TimerCallbackFunction_t cb = due->cb;
            pthread_mutex_unlock(&timer_m);
            cb(due);
            pthread_mutex_lock(&timer_m);
            continue;
        }
        if (next == UINT64_MAX) {
            pthread_cond_wait(&timer_c, &timer_m);
        } else {
            uint64_t wait_us = next - now;
            struct timespec dl;
            clock_gettime(CLOCK_MONOTONIC, &dl);
            dl.tv_sec += wait_us / 1000000ULL;
            dl.tv_nsec += (wait_us % 1000000ULL) * 1000;
            if (dl.tv_nsec >= 1000000000L) { dl.tv_sec++; dl.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&timer_c, &timer_m, &dl);
        }
    }
    return NULL;
}

static void timer_init(void)
{
    cond_init(&timer_c);
    pthread_t th;
    pthread_create(&th, NULL, timer_service, NULL);
    pthread_detach(th);
}

TimerHandle_t xTimerCreate(const char *name, TickType_t period, UBaseType_t auto_reload,
                           void *id, TimerCallbackFunction_t cb)
{
    (void)name;
    pthread_once(&timer_once, timer_init);
    struct sim_timer *t = calloc(1, sizeof(*t));
    t->cb = cb;
    t->id = id;
    t->period = period ? period : 1;
    t->auto_reload = auto_reload;
    pthread_mutex_lock(&timer_m);
    t->next = timers;
    timers = t;
    pthread_mutex_unlock(&timer_m);
    return t;
}

BaseType_t xTimerStart(TimerHandle_t t, TickType_t w)
{
    (void)w;
    pthread_mutex_lock(&timer_m);
    t->expiry_us = now_us() + (uint64_t)t->period * 1000000ULL / configTICK_RATE_HZ;
    t->active = 1;
    pthread_cond_broadcast(&timer_c);
    pthread_mutex_unlock(&timer_m);
    return pdPASS;
}

BaseType_t xTimerReset(TimerHandle_t t, TickType_t w) { return xTimerStart(t, w); }

BaseType_t xTimerStop(TimerHandle_t t, TickType_t w)
{
    (void)w;
    pthread_mutex_lock(&timer_m);
    t->active = 0;
    pthread_mutex_unlock(&timer_m);
    return pdPASS;
}

BaseType_t xTimerChangePeriod(TimerHandle_t t, TickType_t period, TickType_t w)
{
    pthread_mutex_lock(&timer_m);
    t->period = period ? period : 1;
    pthread_mutex_unlock(&timer_m);
    return xTimerStart(t, w);
}

BaseType_t xTimerDelete(TimerHandle_t t, TickType_t w)
{
    /* stop it; the struct is kept (a callback may be running) */
    return xTimerStop(t, w);
}

BaseType_t xTimerIsTimerActive(TimerHandle_t t)
{
    pthread_mutex_lock(&timer_m);
    int a = t->active;
    pthread_mutex_unlock(&timer_m);
    return a;
}

void *pvTimerGetTimerID(TimerHandle_t t) { return t->id; }
