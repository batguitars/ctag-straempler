// How the WORM's render task holds the speed to what its core has time for (worm_voice.c), on a clock of its
// own. The cores are a stand-in: a block takes its mode's cost times the speed, with noise where asked.
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../components/worm/include/worm.h"
#undef STRAEMPLER_SIM
#include "esp_timer.h"
static long long clock_us;
#define esp_timer_get_time() clock_us
#include "../../components/worm/worm_voice.c"

static volatile uint32_t macro_us;
static float cost_of[2], noise, played[2];  // a block at speed 1; the part it varies by; the speed of the last block
static float lowest[2], highest[2], load_sum; // of the blocks looked at
static int load_n, failed;

void worm_init(void) {}
void worm_take(int vid, const worm_extras_t *e) { (void)vid; (void)e; }
bool worm_silent(int vid) { (void)vid; return false; }
float worm_max_speed(int mode, bool two) { (void)mode; (void)two; return 4.0f; }
void worm_render(int vid, const worm_params_t *p, bool trigger, float *out, int frames)
{
    (void)trigger; (void)out; (void)frames;
    // (bursts, as the modes have them: whole stretches of 100 ms dearer or cheaper)
    static float now[2];
    static int left[2];
    if (left[vid]-- <= 0) left[vid] = 140, now[vid] = 1.0f + noise * (2.0f * rand() / (float)RAND_MAX - 1.0f);
    const float us = cost_of[vid] * p->speed * now[vid];
    clock_us += (long long)us;
    load_sum += us;
    played[vid] = p->speed;
    if (p->speed < lowest[vid]) lowest[vid] = p->speed;
    if (p->speed > highest[vid]) highest[vid] = p->speed;
}

static jmp_buf idle;
uint32_t ulTaskNotifyTake(BaseType_t c, TickType_t t) { (void)c; (void)t; longjmp(idle, 1); }
BaseType_t xTaskNotifyGive(TaskHandle_t t) { (void)t; return pdPASS; }
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t f, const char *n, uint32_t s, void *a, UBaseType_t p, TaskHandle_t *h, BaseType_t c)
{ (void)f; (void)n; (void)s; (void)a; (void)p; (void)c; *h = (TaskHandle_t)&idle; return pdPASS; }
void vTaskDelete(TaskHandle_t t) { (void)t; }
void vTaskDelay(TickType_t t) { (void)t; }
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t) { (void)t; return 0; }
void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...) { (void)level; (void)tag; (void)format; }

// n audio blocks of 725 us: the Macro Osc first (other us), then the render task; a trigger every 400 (290 ms)
static void play(int n, bool two, int other)
{
    float out[BLOCK];
    for (int i = 0; i < n; i++) {
        const long long at = clock_us;
        clock_us += other;
        macro_us += other;
        for (int v = 0; v <= two; v++) {
            if (i % 400 == 0) worm_voice_trigger(v);
            worm_voice_render(v, out, BLOCK);
        }
        static bool started;
        if (setjmp(idle) == 0) {
            if (!started) { started = true; render_task(NULL); }
            for (;;) {                  // its loop, from where it waited
                const int w[2] = {waiting(0), waiting(1)}, v = w[1] > w[0];
                if (w[v] < (two ? TURN : 1)) break;
                render_slots(v, w[v], two);
            }
        }
        load_n++;
        if (clock_us < at + 725) clock_us = at + 725;
    }
}

typedef struct { float cost[2]; int other; float ask[2], noise; } case_t;
static int next_mode;                   // (each case its own mode: nothing known of it)
static void set(const case_t *c, bool two)
{
    worm_params_t p = {.mode = next_mode++};
    for (int v = 0; v < 2; v++) cost_of[v] = c->cost[v], p.speed = c->ask[v], worm_voice_set(v, &p);
    noise = c->noise;
    worm_voice_both(two);
}
static void look(int n, bool two, int other)
{
    lowest[0] = lowest[1] = 1e9f; highest[0] = highest[1] = load_sum = load_n = 0;
    worm_stats_t s;
    worm_stats(0, &s, true); worm_stats(1, &s, true);
    play(n, two, other);
}
static void check(bool ok, const char *name, int other)
{
    worm_stats_t s[2];
    worm_stats(0, &s[0], false); worm_stats(1, &s[1], false);
    printf("%s %-42s speeds %.2f (%.2f to %.2f), %.2f (%.2f to %.2f); %.0f us a block; %u late\n", ok ? "ok   " : "FAIL ", name, played[0], lowest[0], highest[0],
           played[1], lowest[1] > 1e8f ? 0 : lowest[1], highest[1], load_sum / load_n + other, s[0].lates + s[1].lates);
    failed += !ok;
}
static float load(int other) { return load_sum / load_n + other; }
static bool near(float a, float b, float part) { return a > b * (1 - part) && a < b * (1 + part); }

int main(void)
{
    worm_shares_core(&macro_us);
    case_t c = {{150, 0}, 0, {1, 1}, 0};
    set(&c, false); play(3000, false, 0); look(2000, false, 0);
    check(lowest[0] == 1 && highest[0] == 1, "one voice with room: as asked", 0);
    c = (case_t){{250, 0}, 0, {4, 4}, 0};
    set(&c, false); play(3000, false, 0); look(2000, false, 0);
    check(load(0) > 0.88f * BUSY_US && load(0) <= BUSY_US, "one voice, too fast: held, the time used", 0);
    c = (case_t){{150, 0}, 130, {4, 4}, 0};
    set(&c, false); play(3000, false, 130); look(2000, false, 130);
    check(load(130) > 0.88f * BESIDE_US && load(130) <= BESIDE_US, "beside a Macro Osc: held, the time used", 130);

    c = (case_t){{350, 350}, 0, {4, 4}, 0};
    set(&c, true); play(4000, true, 0); look(2000, true, 0);
    check(load(0) > 0.88f * TWO_US && load(0) <= TWO_US && near(played[0], played[1], 0.03f), "two alike, dear: equal, the time used", 0);
    c = (case_t){{175, 175}, 0, {4, 4}, 0};
    set(&c, true); play(4000, true, 0); look(2000, true, 0);
    check(load(0) > 0.88f * TWO_US && load(0) <= TWO_US && near(played[0], played[1], 0.03f), "two alike, cheaper: equal, the time used", 0);
    c = (case_t){{100, 300}, 0, {1, 4}, 0};
    set(&c, true); play(4000, true, 0); look(2000, true, 0);
    check(played[0] == 1 && load(0) > 0.88f * TWO_US && load(0) <= TWO_US, "a slow one beside a fast one: only that held", 0);
    c = (case_t){{250, 250}, 0, {1, 1}, 0};
    set(&c, true); play(3000, true, 0); look(2000, true, 0);
    check(lowest[0] == 1 && lowest[1] == 1, "two with room: as asked", 0);

    // dearer and cheaper by a quarter from one 100 ms to the next
    c = (case_t){{300, 300}, 0, {4, 4}, 0.25f};
    set(&c, true); play(6000, true, 0); look(40000, true, 0);
    check(load(0) > 0.8f * TWO_US && load(0) <= TWO_US && near(lowest[0] + highest[0], lowest[1] + highest[1], 0.1f), "two alike with noise: near the limit", 0);
    c = (case_t){{120, 0}, 130, {4, 4}, 0.25f};
    set(&c, false); play(6000, false, 130); look(40000, false, 130);
    check(load(130) > 0.8f * BESIDE_US && load(130) <= BESIDE_US, "beside a Macro Osc with noise", 130);

    // a mode known to be dear again: no late blocks while it is found out a second time
    c = (case_t){{420, 420}, 0, {4, 4}, 0};
    set(&c, true); play(4000, true, 0);
    const int dear = next_mode - 1;
    case_t light = {{60, 60}, 0, {1, 1}, 0};
    set(&light, true); play(2000, true, 0);
    next_mode = dear; set(&c, true); look(2000, true, 0);
    worm_stats_t s[2];
    worm_stats(0, &s[0], false); worm_stats(1, &s[1], false);
    check(s[0].lates + s[1].lates == 0 && load(0) <= TWO_US, "back to a dear mode: no late block", 0);
    // what the web server takes is not the mode's
    worm_stats(0, &s[0], true);
    printf("%d failed\n", failed);
    return failed != 0;
}
