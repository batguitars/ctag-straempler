// link_sim.c: Ableton Link's stand-in: a session of this module alone, its beats counted by the clock
#include "link_sync.h"

#include <math.h>

#include "audio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tempo.h"

static volatile bool on;
static volatile float bpm_now, want;
static volatile double beat_now;

static void run(void *arg)
{
    int64_t last = esp_timer_get_time();
    bool was = false;
    for (;;) {
        const int64_t t = esp_timer_get_time();
        beat_now = fmod(beat_now + (t - last) * bpm_now / 60e6, BEATS_ROUND);
        last = t;
        if (want > 0) bpm_now = want, want = 0;
        if (on) audioFollow(true, (uint32_t)t, beat_now, bpm_now);
        else if (was) audioFollow(false, 0, 0, 0);
        was = on;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

bool link_set(bool to, float bpm)
{
    static bool begun;
    if (to && !on) want = bpm;
    on = to;
    if (to && !begun) begun = xTaskCreate(run, "link", 4096, NULL, 6, NULL) == pdPASS;
    return begun || !to;
}

void link_tempo(float bpm) { if (on) want = bpm; }

void link_status(link_status_t *s)
{
    *s = (link_status_t){.on = on, .bpm = bpm_now, .beat = fmod(beat_now, 4)};
}
