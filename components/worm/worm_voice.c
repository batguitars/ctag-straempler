// license:GPL-2.0+
// The WORM as a voice: worm_render on a task of its own, ahead of the audio task (as
// components/macro_osc/macro_osc.cc). Only that task touches the cores.
// Two voices share the cores: at a change of voice their state is exchanged (worm_two.c), up to
// 0.35 ms there and back. So with two the task takes each for at least TURN blocks at a time, and
// for all that wait if it is behind; that needs more blocks ahead.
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
#define SLOTS (WORM_AHEAD_TWO + 1)
#define TURN 4                      // (WORM_AHEAD_TWO less this: the blocks the task has time for)

enum { FREE, REQUESTED, DONE };
typedef struct {
    atomic_int state;               // the audio task: FREE -> REQUESTED, the render task: -> DONE
    worm_params_t p;
    bool trigger;
    uint32_t strike;                // which trigger
    float out[BLOCK];
} slot_t;

typedef struct {
    slot_t slot[SLOTS];
    int head, tail;                 // the audio task's: the oldest slot out, the next to post
    worm_params_t params;
    bool triggered;                 // goes with the next request
    uint32_t strike;                // counts the triggers
    bool old_sound;                 // what was rendered before the last trigger: not to be heard
    uint32_t renders, lates, late_run, late_run_max;
    volatile uint32_t sum_us, max_us;   // the render task's, as all below
    int next;                       // the slot to render
    uint32_t have;                  // the text and values it has
    uint32_t window_us, window_n;
    uint32_t mean_us;               // of window_mode's last window; UINT32_MAX: none yet
    int window_mode;
    uint32_t other_at;              // the other task's time after this voice's last block
    bool held;                      // that mode was held to its cap since the last trigger
} voice_t;
#define VOICE {.params = {.x = 0.5f, .y = 0.5f, .z = 0.5f, .speed = 1.0f}, .window_mode = -1, .mean_us = UINT32_MAX}
static voice_t voice[2] = {VOICE, VOICE};
static atomic_bool both;            // both voices are WORMs
static TaskHandle_t task;
static atomic_int ready;            // the cores are set up

// What a mode costs depends on its phrase, on the other voice (the Macro Osc renders on this
// core, above this task) and on the memory the cores share: up to 1.5 times what it takes alone.
// So the task times itself, adds all of the Macro Osc's time (between two blocks too), and holds the speed to what
// leaves the core a fifth of its time (the menus would stand still). By the mean of 70 ms: some
// modes' costs come in short bursts, which the blocks ahead ride out. Down at once; up again at
// triggers only, so that a note does not drift. With two voices it is their times' sum, and what
// each is held to is its own: it says nothing of a voice alone.
#define BUSY_US 580             // of a block's 725
#define BESIDE_US 480            // beside a Macro Osc: at 580 the core had 3 % left for the menus and the web server
#define ROOM_US 100             // less than that by so much: faster again
#define WINDOW 96               // blocks
static float speed_cap[2][WORM_MODES];
static const volatile uint32_t none, *other_us = &none;
static uint32_t busy_max;               // `wormbusy`: another limit, 0: as built
static uint32_t beside_ms;              // when the other task last took some time

void worm_shares_core(const volatile uint32_t *us) { other_us = us; }
void worm_busy_max(int us) { busy_max = us > 0 ? us : 0; }
#define NET_MS 300              // after a piece of web traffic: what a block took is not the mode's
static volatile uint32_t net_ms, sounded_ms;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static uint32_t busy_limit(void)
{
    if (busy_max > ROOM_US) return busy_max;
    return beside_ms != 0 && now_ms() - beside_ms < 100 ? BESIDE_US : BUSY_US;
}

bool worm_net_busy(void)
{
    const uint32_t now = now_ms();
    net_ms = now;
    return sounded_ms != 0 && now - sounded_ms < NET_MS;
}

// the core's time a block for this voice and, if it is there, the other; UINT32_MAX: not known
static uint32_t busy_us(int vid, bool two)
{
    const uint32_t a = voice[vid].mean_us, b = two ? voice[1 - vid].mean_us : 0;
    return a == UINT32_MAX || b == UINT32_MAX ? a : a + b;
}

static void hold_speed(int vid, worm_params_t *p, bool trigger, bool two)
{
    voice_t *v = &voice[vid];
    float *cap = &speed_cap[vid][p->mode];
    const float max = worm_max_speed(p->mode, two);
    if (*cap == 0.0f) *cap = max;
    if (p->mode != v->window_mode)          // (another mode's time says nothing of this one's)
    {
        v->window_mode = p->mode;
        v->window_us = v->window_n = 0;
        v->mean_us = UINT32_MAX;
        v->held = false;
    }
    // (room at a slower speed, one asked for, says nothing either)
    if (trigger)
    {
        if (v->held && busy_us(vid, two) < busy_limit() - ROOM_US) *cap *= 1.1f;
        v->held = false;
    }
    if (*cap > max) *cap = max;
    if (p->speed > *cap)
    {
        p->speed = *cap;
        v->held = true;
    }
}

static void time_block(int vid, const worm_params_t *p, uint32_t us, bool two)
{
    voice_t *v = &voice[vid];
    const uint32_t now = now_ms();
    sounded_ms = now;
    if (net_ms != 0 && now - net_ms < NET_MS)       // (the page opened: WORMs at 4 times fell to half of it)
    {
        v->window_us = v->window_n = 0;
        return;
    }
    v->window_us += us;
    if (++v->window_n < WINDOW) return;
    v->mean_us = v->window_us / WINDOW;
    v->window_us = v->window_n = 0;
    const uint32_t busy = busy_us(vid, two);
    if (busy != UINT32_MAX && busy > busy_limit() && p->speed > 0.25f) speed_cap[vid][p->mode] = p->speed * 0.95f * busy_limit() / busy;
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

static void take_extras(int vid, uint32_t id)
{
    uint32_t *have = &voice[vid].have;
    if (id == *have || !id || atomic_flag_test_and_set(&mail_busy)) return;  // (busy: the next block)
    if (mail_id[vid] == id)
    {
        worm_take(vid, &mail[vid]);
        *have = id;
    }
    atomic_flag_clear(&mail_busy);
}

static int waiting(int vid)             // blocks to render
{
    const voice_t *v = &voice[vid];
    int n = 0;
    while (n < SLOTS && atomic_load_explicit(&v->slot[(v->next + n) % SLOTS].state, memory_order_acquire) == REQUESTED) n++;
    return n;
}

static void render_slots(int vid, int n, bool two)
{
    voice_t *v = &voice[vid];
    for (; n > 0; n--)
    {
        slot_t *s = &v->slot[v->next];
        const int64_t t0 = esp_timer_get_time();
        const uint32_t other0 = *other_us;
        take_extras(vid, s->p.extras);
        hold_speed(vid, &s->p, s->trigger, two);
        worm_render(vid, &s->p, s->trigger, s->out, BLOCK);
        const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        // the Macro Osc goes before this task: what it took within this block is in us, what it took
        // since the last one is not (more than a block's time: no block of ours for a while)
        const uint32_t other1 = *other_us, within = other1 - other0;
        uint32_t since = other1 - v->other_at;
        if (since) beside_ms = now_ms();
        v->other_at = other1;
        if (since > 725) since = within;
        if (!worm_silent(vid)) time_block(vid, &s->p, us - within + since, two);    // (silence says nothing of its cost)
        v->sum_us += us;
        if (us > v->max_us) v->max_us = us;
        atomic_store_explicit(&s->state, DONE, memory_order_release);
        v->next = (v->next + 1) % SLOTS;
    }
}

static void render_task(void *arg)
{
    (void)arg;
    worm_init();
    atomic_store_explicit(&ready, 1, memory_order_release);
    for (bool was_two = false;;)
    {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;)
        {
            const bool two = atomic_load_explicit(&both, memory_order_acquire);
            if (two != was_two)
            {
                memset(speed_cap, 0, sizeof(speed_cap));
                voice[0].mean_us = voice[1].mean_us = UINT32_MAX;
                was_two = two;
            }
            const int n[2] = {waiting(0), waiting(1)};
            const int vid = n[1] > n[0];        // the one with fewer blocks left to play
            if (n[vid] < (two ? TURN : 1)) break;
            render_slots(vid, n[vid], two);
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
void worm_voice_both(bool two) { atomic_store_explicit(&both, two, memory_order_release); }
void worm_voice_set(int vid, const worm_params_t *p) { voice[vid].params = *p; }

void worm_voice_trigger(int vid)
{
    voice[vid].triggered = voice[vid].old_sound = true;
    voice[vid].strike++;
}

// what follows a trigger starts anywhere in its waveform, after silence: a block's fade in
static void fade_in(float *out, int frames)
{
    for (int i = 0; i < frames; i++) out[i] *= (float)i / frames;
}

bool worm_voice_render(int vid, float *out, int frames)
{
    voice_t *v = &voice[vid];
#ifdef STRAEMPLER_SIM
    if (!atomic_load(&ready))
    {
        worm_init();
        atomic_store(&ready, 1);
    }
    take_extras(vid, v->params.extras);
    worm_render(vid, &v->params, v->triggered, out, frames);
    if (v->triggered) fade_in(out, frames);
    v->triggered = false;
    return true;
#endif
    memset(out, 0, sizeof(float) * frames);
    // (a part of a block, after a retrigger's fade: silent, the trigger goes with the next)
    if (frames != BLOCK || !atomic_load_explicit(&ready, memory_order_acquire)) return true;
    const int ahead = atomic_load_explicit(&both, memory_order_relaxed) ? WORM_AHEAD_TWO : WORM_AHEAD;
    bool on_time = true;
    if (v->head != v->tail)
    {
        slot_t *s = &v->slot[v->head];
        if (atomic_load_explicit(&s->state, memory_order_acquire) == DONE)
        {
            const bool new_sound = v->old_sound && s->trigger && s->strike == v->strike;   // (not an older trigger's)
            if (new_sound) v->old_sound = false;
            if (!v->old_sound) memcpy(out, s->out, sizeof(s->out));
            if (new_sound) fade_in(out, BLOCK);
            atomic_store_explicit(&s->state, FREE, memory_order_relaxed);
            v->head = (v->head + 1) % SLOTS;
            v->late_run = 0;
        }
        else                        // late: silent, the slot kept for the next block
        {
            v->lates++;
            if (++v->late_run > v->late_run_max) v->late_run_max = v->late_run;
            on_time = false;
        }
    }
    while ((v->tail - v->head + SLOTS) % SLOTS < ahead)
    {
        slot_t *s = &v->slot[v->tail];
        s->p = v->params;
        s->trigger = v->triggered;
        s->strike = v->strike;
        v->triggered = false;
        v->renders++;
        atomic_store_explicit(&s->state, REQUESTED, memory_order_release);
        v->tail = (v->tail + 1) % SLOTS;
    }
    xTaskNotifyGive(task);
    return on_time;
}

int worm_late_run(int vid) { return (int)voice[vid].late_run; }

void worm_stats(int vid, worm_stats_t *s, bool reset)
{
    voice_t *v = &voice[vid];
    s->renders = v->renders;
    s->lates = v->lates;
    s->late_run_max = v->late_run_max;
    s->max_us = v->max_us;
    s->avg_us = v->renders ? (float)v->sum_us / v->renders : 0.0f;
    s->stack_free = 0;
    s->speed = v->params.speed;
    s->busy_us = v->mean_us == UINT32_MAX ? 0 : v->mean_us;
#ifndef STRAEMPLER_SIM
    const float cap = speed_cap[vid][v->params.mode];
    if (cap > 0.0f && s->speed > cap) s->speed = cap;
    if (task) s->stack_free = uxTaskGetStackHighWaterMark(task);
#endif
    if (reset) v->renders = v->lates = v->late_run_max = v->sum_us = v->max_us = 0;
}
