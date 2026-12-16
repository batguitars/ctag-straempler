#include <stdlib.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "ui.h"
#include "audio.h"
#include "wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// cJSON's trees and printed text in PSRAM: plain malloc only has the internal RAM (tens of
// KB free), and a bank of presets as a tree, printed whole when one is saved, did not fit
// there (2026-12-16: "JSON char array is NULL", then every JSON reply failed). Internal RAM
// if PSRAM is full.
static void *json_malloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(n);
}

void app_main()
{
    cJSON_Hooks hooks = {.malloc_fn = json_malloc, .free_fn = free};    // (free: any heap)
    cJSON_InitHooks(&hooks);
    initUI();
    // the output fades in once the radio's first connection is over: connecting held the
    // Macro Osc up a few blocks after start-up (2026-12-16); 4 s at most (out of range, none)
    wifiWaitForConnectedTimeout(4000);
    vTaskDelay(pdMS_TO_TICKS(500));
    audioStartupDone();     // (audio.c out_ready)
}

