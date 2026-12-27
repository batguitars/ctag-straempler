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
    uint32_t window_us, window_other, window_n;
    float window_speed;             // the blocks' speeds, summed
    bool window_asked;              // some of them were not held
    uint32_t mean_us;               // of window_mode's last window, the other task's time in it; UINT32_MAX: none yet
    int window_mode;
    uint32_t other_at;              // the other task's time after this voice's last block
    float ask;                      // the speed it is to play at
    float top;                      // the most it plays at, until the next trigger at least
} voice_t;
#define VOICE {.params = {.x = 0.5f, .y = 0.5f, .z = 0.5f, .speed = 1.0f}, .window_mode = -1, .mean_us = UINT32_MAX, .top = 1e9f}
static voice_t voice[2] = {VOICE, VOICE};
static atomic_bool both;            // both voices are WORMs
static TaskHandle_t task;
static atomic_int ready;            // the cores are set up

// What a mode costs depends on its phrase, on the other voice (the Macro Osc renders on this
// core, above this task) and on the memory the cores share: up to 1.5 times what it takes alone.
// So the task times itself, a block's cost at speed 1 for each mode by means of 70 ms (some modes' costs come in
// short bursts, which the blocks ahead ride out), and holds the speed to what leaves the core a fifth of its time (the
// menus would stand still), all of the Macro Osc's time counted (between two blocks too). Two voices get
// one speed between them that neither passes; what one asks less than that is the other's. Down at
// once; up again at triggers only, so that a note does not drift.
#define BUSY_US 580             // of a block's 725
#define BESIDE_US 480            // beside a Macro Osc: at 580 the core had 3 % left for the menus and the web server
#define TWO_US BUSY_US          // two WORMs: as one (540 made them slower, the web page no quicker)
#define AIM 0.95f               // of the limit: what the speed is worked out for
#define SLOWEST 0.25f           // no slower than that for want of time
#define NORMAL 1.14f            // (to 661 us) of the limit before anything plays below normal speed: a WORM is to have that
                                // (the user, 2026-12-24), and the core no more than something left
#define WINDOW 96               // blocks
static float cost[2][WORM_MODES];       // us a block at speed 1; 0: not known yet
static float other_mean;                // us a block, the Macro Osc's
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
    if (busy_max) return busy_max;
    if (beside_ms != 0 && now_ms() - beside_ms < 100) return BESIDE_US;
    return atomic_load_explicit(&both, memory_order_relaxed) ? TWO_US : BUSY_US;
}

bool worm_net_busy(void)
{
    const uint32_t now = now_ms();
    net_ms = now;
    return sounded_ms != 0 && now - sounded_ms < NET_MS;
}

// The speed no voice may pass, for a time of us a block; much more than any where all is well
static float top_speed(int vid, float us, bool two)
{
    const voice_t *v = &voice[vid], *o = &voice[1 - vid];
    const float a = cost[vid][v->window_mode], b = two && o->window_mode >= 0 ? cost[1 - vid][o->window_mode] : 0.0f;
    float top = 0.0f;
    for (int normal = 0; normal < 2; normal++)
    {
        const float room = us * (normal ? NORMAL : 1.0f) - (two ? 0.0f : other_mean);
        if (a * v->ask + b * o->ask <= room) return normal && (v->ask > 1.0f || o->ask > 1.0f) ? 1.0f : 1e9f;
        top = room / (a + b);
        if (v->ask < top) top = (room - a * v->ask) / b;        // (what it leaves is the other's)
        else if (b > 0.0f && o->ask < top) top = (room - b * o->ask) / a;
        if (top >= 1.0f) return normal ? 1.0f : top;
    }
    return top > SLOWEST ? top : SLOWEST;
}

static void hold_speed(int vid, worm_params_t *p, bool trigger, bool two)
{
    voice_t *v = &voice[vid];
    const float max = worm_max_speed(p->mode, two);
    v->ask = p->speed < max ? p->speed : max;
    if (p->mode != v->window_mode)          // (another mode's time says nothing of this one's)
    {
        v->window_mode = p->mode;
        v->window_us = v->window_other = v->window_n = 0;
        v->window_speed = 0.0f;
        v->window_asked = false;
        v->mean_us = UINT32_MAX;
        trigger = true;
    }
    const float limit = busy_limit();
    if (trigger) v->top = top_speed(vid, AIM * limit, two);
    else if (top_speed(vid, limit, two) < v->top)       // within a note only where the limit itself is passed
    {
        const float top = top_speed(vid, AIM * limit, two);
        if (top < v->top) v->top = top;
    }
    p->speed = v->ask < v->top ? v->ask : v->top;
}

// towards a new mean: soon up, slowly down (what is dear now and then stays held)
static float follow(float x, float mean) { return x == 0.0f ? mean : x + (mean - x) * (mean > x ? 0.5f : 0.125f); }

// one block's time: us its own, other the other task's since the last one
static void time_block(int vid, const worm_params_t *p, uint32_t us, uint32_t other, bool two)
{
    voice_t *v = &voice[vid];
    const uint32_t now = now_ms();
    sounded_ms = now;
    if (net_ms != 0 && now - net_ms < NET_MS)       // (the page opened: WORMs at 4 times fell to half of it)
    {
        v->window_us = v->window_other = v->window_n = 0;
        v->window_speed = 0.0f;
        v->window_asked = false;
        return;
    }
    v->window_us += us;
    v->window_other += other;
    v->window_speed += p->speed;
    if (p->speed >= v->ask) v->window_asked = true;
    if (++v->window_n < WINDOW) return;
    v->mean_us = (v->window_us + v->window_other) / WINDOW;
    // A block has a part that does not go with the speed. At a slow speed that was asked for it is most of the time,
    // and says little of what a higher one takes: only that it takes no less. (Too much at that speed already: held)
    const float mean = (float)v->window_us / WINDOW, speed = v->window_speed / WINDOW;
    float *c = &cost[vid][p->mode];
    const uint32_t other_voice = two && voice[1 - vid].mean_us != UINT32_MAX ? voice[1 - vid].mean_us : 0;
    const bool too_much = speed > SLOWEST && v->mean_us + other_voice > busy_limit();
    if (speed >= 1.0f || (speed > 0.0f && (!v->window_asked || too_much))) *c = follow(*c, mean / speed);
    else if (mean > *c) *c = follow(*c, mean);
    if (!two) other_mean = v->window_other ? follow(other_mean, (float)v->window_other / WINDOW) : 0.0f;
    v->window_us = v->window_other = v->window_n = 0;
    v->window_speed = 0.0f;
    v->window_asked = false;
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
        if (!worm_silent(vid)) time_block(vid, &s->p, us - within, since, two);    // (silence says nothing of its cost)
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
                voice[0].mean_us = voice[1].mean_us = UINT32_MAX;       // (what the modes cost stays known)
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
IRAM_ATTR void worm_voice_set(int vid, const worm_params_t *p) { voice[vid].params = *p; }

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

IRAM_ATTR __attribute__((optimize("Os"))) bool worm_voice_render(int vid, float *out, int frames)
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
    if (v->window_mode == v->params.mode && s->speed > v->top) s->speed = v->top;
    if (task) s->stack_free = uxTaskGetStackHighWaterMark(task);
#endif
    if (reset) v->renders = v->lates = v->late_run_max = v->sum_us = v->max_us = 0;
}
