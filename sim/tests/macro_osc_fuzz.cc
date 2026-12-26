// the Macro Osc with random settings, for the sanitizers. It found reads behind the ends of tables, two of them crashes
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

// every model sounds when struck, in its middle settings, within 0.6 s
static int all_sound()
{
    if (!macro_osc_init(0)) return 2;
    float out[32], aux[32];
    int quiet = 0;
    for (int m = 0; m < MACRO_OSC_MODELS; m++) {
        macro_osc_params_t p = {};
        p.model = m;
        // (6-Op FM 3: Harmonics picks its patch; at 50 % one that stays near silent when struck)
        p.harmonics = m == 4 ? 0.0f : 0.5f;
        p.timbre = p.morph = p.decay = p.lpg_colour = 0.5f;
        p.lpg = true;
        macro_osc_set(0, &p);
        for (int b = 0; b < 140; b++) macro_osc_render(0, 60.0f, false, out, aux, 32);
        macro_osc_trigger(0);
        float loud = 0.0f;
        for (int b = 0; b < 830; b++) {
            macro_osc_render(0, 60.0f, true, out, aux, 32);
            for (int k = 0; k < 32; k++) loud = fmaxf(loud, fabsf(out[k]));
        }
        if (loud < 0.01f) { printf("FAIL model %d (%s) is silent: %.4f\n", m, macro_osc_model_name(m), loud); quiet++; }
    }
    printf("%d models, %d silent\n", MACRO_OSC_MODELS, quiet);
    return quiet != 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "sound")) return all_sound();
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
