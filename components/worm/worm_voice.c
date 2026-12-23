// license:GPL-2.0+
// The WORM as a voice: worm_render on a task of its own, ahead of the audio task (as
// components/macro_osc/macro_osc.cc, for one voice). Only that task touches the cores.
#include "worm.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"

#define BLOCK 32                    // the audio task's
#define SLOTS (WORM_AHEAD + 1)

enum { FREE, REQUESTED, DONE };
typedef struct {
    atomic_int state;               // the audio task: FREE -> REQUESTED, the render task: -> DONE
    worm_params_t p;
    bool trigger;
    float out[BLOCK];
} slot_t;

static slot_t slot[SLOTS];
static int head, tail;              // the audio task's: the oldest slot out, the next to post
static worm_params_t params = {0, 0.5f, 0.5f, 0.5f, 1.0f};
static bool triggered;              // goes with the next request
static bool old_sound;              // what was rendered before the trigger: not to be heard
static uint32_t renders, lates, late_run, late_run_max;
static volatile uint32_t sum_us, max_us;    // the render task's
static TaskHandle_t task;
static atomic_int ready;            // the cores are set up

static void render_task(void *arg)
{
    (void)arg;
    worm_init();
    atomic_store_explicit(&ready, 1, memory_order_release);
    for (int next = 0;;)
    {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (atomic_load_explicit(&slot[next].state, memory_order_acquire) == REQUESTED)
        {
            slot_t *s = &slot[next];
            const int64_t t0 = esp_timer_get_time();
            worm_render(&s->p, s->trigger, s->out, BLOCK);
            const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
            sum_us += us;
            if (us > max_us) max_us = us;
            atomic_store_explicit(&s->state, DONE, memory_order_release);
            next = (next + 1) % SLOTS;
        }
    }
}

bool worm_start_task(int core, int priority)
{
    if (task) return true;
    if (xTaskCreatePinnedToCore(render_task, "worm", 6144, NULL, priority, &task, core) == pdPASS) return true;
    task = NULL;
    ESP_LOGE("WORM", "no memory for its task");
    return false;
}

bool worm_started(void) { return task != NULL; }
void worm_voice_set(const worm_params_t *p) { params = *p; }

void worm_voice_trigger(void) { triggered = old_sound = true; }

bool worm_voice_render(float *out, int frames)
{
#ifdef STRAEMPLER_SIM
    if (!atomic_load(&ready))
    {
        worm_init();
        atomic_store(&ready, 1);
    }
    worm_render(&params, triggered, out, frames);
    triggered = false;
    return true;
#endif
    memset(out, 0, sizeof(float) * frames);
    // (a part of a block, after a retrigger's fade: silent, the trigger goes with the next)
    if (frames != BLOCK || !atomic_load_explicit(&ready, memory_order_acquire)) return true;
    bool on_time = true;
    if ((tail - head + SLOTS) % SLOTS >= WORM_AHEAD)
    {
        slot_t *s = &slot[head];
        if (atomic_load_explicit(&s->state, memory_order_acquire) == DONE)
        {
            if (s->trigger) old_sound = triggered;      // (a newer one still to come)
            if (!old_sound) memcpy(out, s->out, sizeof(s->out));
            atomic_store_explicit(&s->state, FREE, memory_order_relaxed);
            head = (head + 1) % SLOTS;
            late_run = 0;
        }
        else                        // late: silent, the slot kept for the next block
        {
            lates++;
            if (++late_run > late_run_max) late_run_max = late_run;
            on_time = false;
        }
    }
    while ((tail - head + SLOTS) % SLOTS < WORM_AHEAD)
    {
        slot_t *s = &slot[tail];
        s->p = params;
        s->trigger = triggered;
        triggered = false;
        renders++;
        atomic_store_explicit(&s->state, REQUESTED, memory_order_release);
        tail = (tail + 1) % SLOTS;
    }
    if (on_time) xTaskNotifyGive(task);
    return on_time;
}

int worm_late_run(void) { return (int)late_run; }

void worm_stats(worm_stats_t *s, bool reset)
{
    s->renders = renders;
    s->lates = lates;
    s->late_run_max = late_run_max;
    s->max_us = max_us;
    s->avg_us = renders ? (float)sum_us / renders : 0.0f;
    s->stack_free = 0;
#ifndef STRAEMPLER_SIM
    if (task) s->stack_free = uxTaskGetStackHighWaterMark(task);
#endif
    if (reset) renders = lates = late_run_max = sum_us = max_us = 0;
}
