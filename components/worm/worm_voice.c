// license:GPL-2.0+
// The WORM as a voice: worm_render on a task of its own, ahead of the audio task (as
// components/macro_osc/macro_osc.cc, for one voice). Only that task touches the cores.
#include "worm.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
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
static worm_params_t params = {.x = 0.5f, .y = 0.5f, .z = 0.5f, .speed = 1.0f};
static bool triggered;              // goes with the next request
static bool old_sound;              // what was rendered before the trigger: not to be heard
static uint32_t renders, lates, late_run, late_run_max;
static volatile uint32_t sum_us, max_us;    // the render task's
static TaskHandle_t task;
static atomic_int ready;            // the cores are set up

// What a mode costs depends on its phrase, on the other voice (the Macro Osc renders on this
// core, above this task) and on the memory the cores share: up to 1.5 times what it takes alone.
// So the task times itself, the Macro Osc's time in it included, and holds the speed to what
// leaves the core a fifth of its time (the menus would stand still). By the mean of 70 ms: some
// modes' costs come in short bursts, which the blocks ahead ride out. Down at once; up again at
// triggers only, so that a note does not drift.
#define BUSY_US 580             // of a block's 725
#define ROOM_US 480
#define WINDOW 96               // blocks
static float speed_cap[WORM_MODES];
static uint32_t window_us, window_n;
static uint32_t mean_us = UINT32_MAX;   // of window_mode's last window; UINT32_MAX: none yet
static bool held;                       // that mode was held to its cap since the last trigger
static int window_mode = -1;

static void hold_speed(worm_params_t *p, bool trigger)
{
    float *cap = &speed_cap[p->mode];
    const float max = worm_max_speed(p->mode);
    if (*cap == 0.0f) *cap = max;
    if (p->mode != window_mode)             // (another mode's time says nothing of this one's)
    {
        window_mode = p->mode;
        window_us = window_n = 0;
        mean_us = UINT32_MAX;
        held = false;
    }
    // (room at a slower speed, one asked for, says nothing either)
    if (trigger)
    {
        if (held && mean_us < ROOM_US) *cap *= 1.1f;
        held = false;
    }
    if (*cap > max) *cap = max;
    if (p->speed > *cap)
    {
        p->speed = *cap;
        held = true;
    }
}

static void time_block(const worm_params_t *p, uint32_t us)
{
    window_us += us;
    if (++window_n < WINDOW) return;
    mean_us = window_us / WINDOW;
    window_us = window_n = 0;
    if (mean_us > BUSY_US && p->speed > 0.25f) speed_cap[p->mode] = p->speed * 0.95f * BUSY_US / mean_us;
}

// ---- the text and the values: from the menu to whoever renders
static worm_extras_t mail[2];    // each voice's (this component's data is in PSRAM, the flag must not be)
static uint32_t mail_id[2];
DRAM_ATTR static atomic_flag mail_busy = ATOMIC_FLAG_INIT;

uint32_t worm_extras_set(int vid, const worm_extras_t *e)
{
    uint32_t id = 2166136261u;                      // FNV-1a
    for (size_t i = 0; i < sizeof(*e); i++) id = (id ^ ((const uint8_t *)e)[i]) * 16777619u;
    if (!id) id = 1;
    if (mail_id[vid & 1] == id) return id;          // (only this task writes it)
    while (atomic_flag_test_and_set(&mail_busy)) vTaskDelay(1);
    mail[vid & 1] = *e;
    mail_id[vid & 1] = id;
    atomic_flag_clear(&mail_busy);
    return id;
}

static void take_extras(uint32_t id)
{
    static uint32_t have;
    if (id == have || !id || atomic_flag_test_and_set(&mail_busy)) return;  // (busy: the next block)
    for (int v = 0; v < 2 && id != have; v++)
        if (mail_id[v] == id)
        {
            worm_take(0, &mail[v]);
            have = id;
        }
    atomic_flag_clear(&mail_busy);
}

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
            take_extras(s->p.extras);
            hold_speed(&s->p, s->trigger);
            worm_render(0, &s->p, s->trigger, s->out, BLOCK);
            const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
            time_block(&s->p, us);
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
    if (xTaskCreatePinnedToCore(render_task, "worm", 4096, NULL, priority, &task, core) == pdPASS) return true;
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
    take_extras(params.extras);
    worm_render(0, &params, triggered, out, frames);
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
    s->speed = params.speed;
#ifndef STRAEMPLER_SIM
    const float cap = speed_cap[params.mode];
    if (cap > 0.0f && s->speed > cap) s->speed = cap;
    if (task) s->stack_free = uxTaskGetStackHighWaterMark(task);
#endif
    if (reset) renders = lates = late_run_max = sum_us = max_us = 0;
}
