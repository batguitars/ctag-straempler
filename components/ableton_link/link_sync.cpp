// link_sync.cpp: Ableton Link for the audio task (link_sync.h)
//
// Link's timeline is read by a task of its own on core 0 and handed on as "beat b at time t, so many
// BPM" (audioFollow); the audio task goes on from there with its own clock, so it never waits for Link,
// and a core 0 without time for this changes nothing while the tempo stays.
#include <ableton/Link.hpp>

#include "link_sync.h"

#include <atomic>
#include <cmath>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" {
#include "tempo.h"
}

// (Link asks this of its atomics; the compiler leaves it to a libatomic that is not there. A core's words are)
extern "C" bool lock_free(size_t size, const volatile void *) __asm__("__atomic_is_lock_free");
extern "C" bool lock_free(size_t size, const volatile void *) { return size == 1 || size == 2 || size == 4; }

static const char *TAG = "LINK";
static constexpr int PERIOD_MS = 50;
static constexpr double QUANTUM = 4;            // beats: peers agree on the place in the bar

static ableton::Link *session;
static std::atomic<bool> on;
static std::atomic<float> want_bpm;             // to be given to the session; 0: nothing
static std::atomic<float> now_bpm, now_beat;
static std::atomic<unsigned> late;

static void follow_task(void *)
{
    int64_t last = esp_timer_get_time();
    bool was = false;
    for (;;) {
        const bool is = on;
        if (!is && was) audioFollow(false, 0, 0, 0);
        was = is;
        if (!is) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            last = esp_timer_get_time();
            continue;
        }
        const float want = want_bpm.exchange(0);
        const auto t = session->clock().micros();
        auto state = session->captureAppSessionState();
        if (want > 0) {
            state.setTempo(want, t);
            session->commitAppSessionState(state);
        }
        const double bpm = state.tempo();
        double beat = std::fmod(state.beatAtTime(t, QUANTUM), BEATS_ROUND);
        if (beat < 0) beat += BEATS_ROUND;
        audioFollow(true, (uint32_t)t.count(), (float)beat, (float)bpm);
        now_bpm = (float)bpm;
        now_beat = (float)std::fmod(beat, QUANTUM);

        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(PERIOD_MS));
        const int64_t now = esp_timer_get_time();
        const int over = (int)((now - last) / 1000) - PERIOD_MS;
        if (over > (int)late.load()) late = over;
        last = now;
    }
}

static TaskHandle_t task;

extern "C" bool link_set(bool want, float bpm)
{
    if (want == on) return true;
    if (want && session == nullptr) {
        const size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        try {
            session = new ableton::Link(bpm);
        } catch (const std::exception &e) {
            ESP_LOGE(TAG, "not started: %s", e.what());
            return false;
        }
        if (xTaskCreatePinnedToCore(follow_task, "link_follow", 4096, nullptr, 6, &task, 0) != pdPASS) {
            delete session;
            session = nullptr;
            return false;
        }
        ESP_LOGI(TAG, "started, %u bytes of internal memory",
                 (unsigned)(before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
    }
    // (its packets go to all at once: a radio that sleeps between the beacons gets them late or not at all)
    esp_wifi_set_ps(want ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM);
    if (want) want_bpm = bpm;
    late = 0;
    session->enable(want);
    on = want;
    xTaskNotifyGive(task);
    return true;
}

extern "C" void link_tempo(float bpm)
{
    if (!on) return;
    want_bpm = bpm;
    xTaskNotifyGive(task);
}

extern "C" void link_status(link_status_t *s)
{
    s->on = on;
    s->peers = on ? (int)session->numPeers() : 0;
    s->bpm = now_bpm;
    s->beat = now_beat;
    s->late_ms = late;
}
