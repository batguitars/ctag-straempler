// the Macro Osc with random settings, for the sanitizers. It found reads behind the ends of tables, two of them crashes
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "macro_osc.h"
// the render task is not started: nothing of FreeRTOS is needed
extern "C" {
int64_t esp_timer_get_time(void) { return 0; }
uint32_t ulTaskNotifyTake(BaseType_t, TickType_t) { return 0; }
BaseType_t xTaskNotifyGive(TaskHandle_t) { return pdPASS; }
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t, const char *, uint32_t, void *, UBaseType_t, TaskHandle_t *, BaseType_t) { return pdFAIL; }
void esp_log_write(esp_log_level_t, const char *, const char *, ...) {}
}

static float r() { return rand() % 10 == 0 ? 0.0f : rand() % 10 == 0 ? 1.0f : rand() / (float)RAND_MAX; }
int main(int argc, char **argv)
{
    const int seed = argc > 1 ? atoi(argv[1]) : 1, n = argc > 2 ? atoi(argv[2]) : 20000;
    srand(seed);
    if (!macro_osc_init(0) || !macro_osc_init(1)) return 2;
    macro_osc_params_t p[2] = {};
    float note[2] = {60, 60}, out[32], aux[32];
    int bad = 0; float top = 0; int top_model = 0;
    for (int i = 0; i < n; i++) {
        const int v = rand() & 1;
        if (rand() % 25 == 0) p[v].model = rand() % MACRO_OSC_MODELS;
        if (rand() % 3 == 0) { p[v].harmonics = r(); p[v].timbre = r(); p[v].morph = r(); p[v].decay = r(); p[v].lpg_colour = r(); p[v].lpg = rand() & 1; p[v].aux = rand() & 1; }
        if (rand() % 4 == 0) note[v] = rand() % 50 == 0 ? NAN : -70.0f + 210.0f * r();
        macro_osc_set(v, &p[v]);
        if (rand() % 5 == 0) macro_osc_trigger(v);
        const bool gate = rand() & 1;
        for (int b = 1 + rand() % 40; b > 0; b--) {
            macro_osc_render(v, note[v], gate, out, aux, 32);
            for (int k = 0; k < 32; k++) {
                if (!std::isfinite(out[k]) || !std::isfinite(aux[k])) { if (bad++ < 5) printf("seed %d model %d not finite\n", seed, p[v].model); break; }
                if (fabsf(out[k]) > top) { top = fabsf(out[k]); top_model = p[v].model; }
            }
        }
    }
    printf("seed %d done, %d bad, highest %.2f (model %d)\n", seed, bad, top, top_model);
    return bad != 0;
}
