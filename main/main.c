#include <stdlib.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "ui.h"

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
}

