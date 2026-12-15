// Macro Osc benchmark (test builds): how long each Plaits model takes on the ESP32, and
// how much internal RAM is free for it. Harness command `macroosc[:BLOCKS][p]`.

#include <new>
#include <cstring>
#include <cmath>
#include <algorithm>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_cpu.h"
#include "sdkconfig.h"

#include "plaits/dsp/voice.h"
#include "macro_osc.h"

extern "C" void th_reply(const char *fmt, ...);

namespace {

const char *const kModelNames[MACRO_OSC_MODELS] = {
    "va_vcf", "phase_dist", "six_op_1", "six_op_2", "six_op_3", "wave_terrain",
    "string_machine", "chiptune", "virtual_analog", "waveshaping", "fm", "grain",
    "additive", "wavetable", "chord", "speech", "swarm", "noise", "particle",
    "string", "modal", "bass_drum", "snare_drum", "hi_hat"};

const size_t kWorkBuffer = 16384;   // Plaits' shared buffer (the module's own size)
const int kHalf = 16;               // frames per render: our block of 32 in two

struct BenchArgs {
    int blocks;
    int psram;
    SemaphoreHandle_t done;
};

void bench_task(void *arg)
{
    BenchArgs *a = static_cast<BenchArgs *>(arg);
    const uint32_t caps = a->psram ? MALLOC_CAP_SPIRAM : (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

    th_reply("macroosc ram internal_free=%u internal_largest=%u voice=%u buffer=%u in=%s",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)sizeof(plaits::Voice), (unsigned)kWorkBuffer, a->psram ? "psram" : "internal");

    // every block's time, for the median and the 99th percentile: the slowest blocks
    // include the task being interrupted on core 0 (WiFi, timers), not only the model
    uint32_t *times = static_cast<uint32_t *>(heap_caps_malloc(a->blocks * sizeof(uint32_t), MALLOC_CAP_SPIRAM));
    void *vmem = heap_caps_malloc(sizeof(plaits::Voice), caps);
    char *work = static_cast<char *>(heap_caps_malloc(kWorkBuffer, caps));
    if (!vmem || !work || !times) {
        th_reply("err macroosc: no memory for the voice (%u + %u bytes)",
                 (unsigned)sizeof(plaits::Voice), (unsigned)kWorkBuffer);
        heap_caps_free(vmem);
        heap_caps_free(work);
        heap_caps_free(times);
        xSemaphoreGive(a->done);
        vTaskDelete(NULL);
        return;
    }

    for (int model = 0; model < MACRO_OSC_MODELS; model++) {
        stmlib::BufferAllocator allocator(work, kWorkBuffer);
        plaits::Voice *voice = new (vmem) plaits::Voice();
        voice->Init(&allocator);

        plaits::Patch patch;
        memset(&patch, 0, sizeof(patch));
        patch.note = 48.0f;            // C3
        patch.harmonics = 0.5f;
        patch.timbre = 0.5f;
        patch.morph = 0.5f;
        patch.engine = model;
        patch.decay = 0.5f;
        patch.lpg_colour = 0.5f;

        plaits::Modulations mod;
        memset(&mod, 0, sizeof(mod));
        mod.trigger_patched = true;    // struck by a trigger, as a voice slot would be

        plaits::Voice::Frame frames[kHalf];
        uint64_t total = 0;
        uint32_t slowest = 0;
        int peak = 0, counted = 0;
        for (int b = 0; b < a->blocks + 10; b++) {
            mod.trigger = (b % 100) < 5 ? 1.0f : 0.0f;
            uint32_t c0 = esp_cpu_get_cycle_count();
            voice->Render(patch, mod, frames, kHalf);
            voice->Render(patch, mod, frames, kHalf);       // the block's second half
            uint32_t c = esp_cpu_get_cycle_count() - c0;
            for (int i = 0; i < kHalf; i++) {
                int v = frames[i].out < 0 ? -frames[i].out : frames[i].out;
                if (v > peak) peak = v;
            }
            if (b < 10)
                continue;                  // the model's first blocks: it loads and resets
            total += c;
            if (c > slowest) slowest = c;
            times[counted++] = c;
            if ((b & 63) == 63)
                vTaskDelay(1);             // let the idle task run (watchdog)
        }
        voice->~Voice();
        const float us_per_cycle = 1.0f / (float)CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
        std::sort(times, times + counted);
        th_reply("macroosc %2d %-15s avg_us=%.1f p50_us=%.1f p99_us=%.1f max_us=%.1f peak=%d",
                 model, kModelNames[model],
                 counted ? (double)(total / counted) * us_per_cycle : 0.0,
                 (double)times[counted / 2] * us_per_cycle,
                 (double)times[(counted * 99) / 100] * us_per_cycle,
                 (double)slowest * us_per_cycle, peak);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    heap_caps_free(vmem);
    heap_caps_free(work);
    heap_caps_free(times);
    xSemaphoreGive(a->done);
    vTaskDelete(NULL);
}

}  // namespace

extern "C" void macro_osc_bench(int blocks, int psram)
{
    if (blocks < 20) blocks = 20;
    if (blocks > 20000) blocks = 20000;
    BenchArgs a = {blocks, psram, xSemaphoreCreateBinary()};
    // core 0: the audio task keeps core 1; priority 21, under the card readers (22) and
    // the audio task (23), over the UI
    if (xTaskCreatePinnedToCore(bench_task, "macroosc", 6144, &a, 21, NULL, 0) != pdPASS) {
        th_reply("err macroosc: no task");
        vSemaphoreDelete(a.done);
        return;
    }
    xSemaphoreTake(a.done, portMAX_DELAY);
    vSemaphoreDelete(a.done);
    th_reply("macroosc done blocks=%d", blocks);
}
