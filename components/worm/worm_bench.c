// How long each WORM mode takes on the module (test builds; harness command `wormbench`).
#include <math.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_cpu.h"
#include "sdkconfig.h"
#include "worm.h"
#include "worm_two.h"

void th_reply(const char *fmt, ...);

typedef struct {
    int blocks, only;
    float speed;
    SemaphoreHandle_t done;
    int other, turn;
} bench_t;

static int by_time(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x > y ? 1 : x < y ? -1 : 0;
}

static void bench_task(void *arg)
{
    bench_t *b = arg;
    const float us = 1.0f / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    uint32_t *t = heap_caps_malloc(b->blocks * sizeof(*t), MALLOC_CAP_SPIRAM);
    float out[32];
    th_reply("wormbench internal_free=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    worm_init();
    for (int m = 0; t && m < WORM_MODES; m++)
    {
        if (b->only >= 0 && m != b->only) continue;
        worm_params_t p = {.mode = m, .speed = b->speed};
        float peak = 0;
        double sum = 0;
        for (int i = 0; i < b->blocks; i++)
        {
            // a trigger every 100 blocks (73 ms), other words and values at each
            const int k = i / 100;
            p.x = 0.5f;
            p.y = fmodf(0.31f * k + 0.1f, 1.0f);
            p.z = fmodf(0.173f * k + 0.05f, 1.0f);
            const uint32_t c = esp_cpu_get_cycle_count();
            worm_render(0, &p, i % 100 == 0, out, 32);
            t[i] = esp_cpu_get_cycle_count() - c;
            sum += t[i];
            for (int j = 0; j < 32; j++) if (fabsf(out[j]) > peak) peak = fabsf(out[j]);
            if ((i & 31) == 31) vTaskDelay(1);
        }
        qsort(t, b->blocks, sizeof(*t), by_time);
        // (the slowest include core 0's other work)
        th_reply("wormbench %2d %-14s avg_us=%.1f p50_us=%.1f p99_us=%.1f max_us=%.1f peak=%.2f", m + 1, worm_mode_name(m),
                 sum / b->blocks * us, t[b->blocks / 2] * us, t[b->blocks * 99 / 100] * us, t[b->blocks - 1] * us, peak);
        vTaskDelay(1);
    }
    heap_caps_free(t);
    xSemaphoreGive(b->done);
    vTaskDelete(NULL);
}

// Two voices: mode and other (-1: the same mode, the most to exchange) in turns of some blocks.
// Core 0's time a block for both, of 725 us, and what of it the exchanges take.
static void pair_task(void *arg)
{
    bench_t *b = arg;
    const float us = 1.0f / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    const int turns = b->blocks / b->turn;
    uint32_t *t = heap_caps_malloc(turns * sizeof(*t), MALLOC_CAP_SPIRAM);
    float out[32];
    worm_init();
    for (int m = 0; t && m < WORM_MODES; m++)
    {
        if (b->only >= 0 && m != b->only) continue;
        const int mode[2] = {m, b->other < 0 ? m : b->other};
        double sum = 0, swaps = 0;
        for (int i = 0; i < turns; i++)
        {
            t[i] = 0;
            for (int v = 0; v < 2; v++)
            {
                worm_params_t p = {.mode = mode[v], .speed = b->speed, .x = 0.5f};
                const uint32_t c = esp_cpu_get_cycle_count();
                for (int k = 0; k < b->turn; k++)
                {
                    const int n = i * b->turn + k + v * 37, phrase = n / 400;
                    p.y = fmodf(0.31f * phrase + 0.1f, 1.0f);
                    p.z = fmodf(0.173f * phrase + 0.05f, 1.0f);
                    worm_render(v, &p, n % 400 == 0, out, 32);
                }
                t[i] += esp_cpu_get_cycle_count() - c;
            }
            sum += t[i];
            // the exchanges alone: there and back again, as often as in a turn
            const uint32_t c = esp_cpu_get_cycle_count();
            worm_two_there_and_back(m);
            swaps += esp_cpu_get_cycle_count() - c;
            if (i % 4 == 3) vTaskDelay(1);
        }
        qsort(t, turns, sizeof(*t), by_time);
        const float each = us / b->turn;
        th_reply("wormpair %2d+%-2d turn=%d avg_us=%.1f p99_us=%.1f max_us=%.1f swap_us=%.1f", mode[0] + 1, mode[1] + 1, b->turn,
                 sum / turns * each, t[turns * 99 / 100] * each, t[turns - 1] * each, swaps / turns * each);
        vTaskDelay(1);
    }
    heap_caps_free(t);
    xSemaphoreGive(b->done);
    vTaskDelete(NULL);
}

void worm_bench_pair(int blocks, float speed, int only, int other, int turn)
{
    bench_t b = {.blocks = blocks < 100 ? 100 : blocks > 20000 ? 20000 : blocks, .only = only, .other = other,
                 .turn = turn < 1 ? 1 : turn > 16 ? 16 : turn, .speed = speed, .done = xSemaphoreCreateBinary()};
    if (xTaskCreatePinnedToCore(pair_task, "wormpair", 8192, &b, 21, NULL, 0) != pdPASS)
        th_reply("err wormpair: no memory");
    else xSemaphoreTake(b.done, portMAX_DELAY);
    vSemaphoreDelete(b.done);
}

void worm_bench(int blocks, float speed, int only)
{
    bench_t b = {.blocks = blocks < 100 ? 100 : blocks > 20000 ? 20000 : blocks, .only = only, .speed = speed,
                 .done = xSemaphoreCreateBinary()};
    // as macro_osc_bench: core 0, under the card readers, over the UI
    if (xTaskCreatePinnedToCore(bench_task, "wormbench", 8192, &b, 21, NULL, 0) != pdPASS)
        th_reply("err wormbench: no task");
    else
    {
        xSemaphoreTake(b.done, portMAX_DELAY);
        th_reply("wormbench done blocks=%d speed=%.2f", b.blocks, speed);
    }
    vSemaphoreDelete(b.done);
}
