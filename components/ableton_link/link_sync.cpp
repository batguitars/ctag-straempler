// link_sync.cpp: Ableton Link for the audio task (link_sync.h)
//
// Link's timeline is read by a task of its own on core 0 and handed on as "beat b at time t, so many
// BPM" (audioFollow); the audio task goes on from there with its own clock, so it never waits for Link,
// and a core 0 without time for this changes nothing while the tempo stays.
#include <ableton/LinkAudio.hpp>

#include "link_sync.h"
#include "link_hook.h"

#include <atomic>
#include <cmath>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/pbuf.h"

extern "C" {
#include "tempo.h"
#include "net_in.h"
#include "link_packet.h"
}

// (Link asks this of its atomics; the compiler leaves it to a libatomic that is not there. A core's words are)
extern "C" bool lock_free(size_t size, const volatile void *) __asm__("__atomic_is_lock_free");
extern "C" bool lock_free(size_t size, const volatile void *) { return size == 1 || size == 2 || size == 4; }

static const char *TAG = "LINK";
static constexpr int PERIOD_MS = 50;
static constexpr double QUANTUM = 4;            // beats: peers agree on the place in the bar

static ableton::LinkAudio *session;
static std::atomic<bool> on;
static std::atomic<float> want_bpm;             // to be given to the session; 0: nothing
static std::atomic<float> now_bpm, now_beat;
static std::atomic<unsigned> late;
// Link Audio's packets count the session's beats; this module's beat at their 0 (millionths)
static std::atomic<int32_t> beat_zero;
static std::atomic<bool> beat_known, sender_known;
static ableton::link_audio::Id sender_session;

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
        if (sender_known) {
            ableton::LinkAudioSource::BufferHandle::Info info{};
            info.sessionId = sender_session;
            const auto zero = info.beginBeats(state, QUANTUM);
            if (zero) beat_zero = (int32_t)(std::fmod(*zero, BEATS_ROUND) * 1e6);
            beat_known = zero.has_value();
        }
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
            session = new ableton::LinkAudio(bpm, "Straempler");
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
    if (!want) link_audio_take(-1, -1, 0);
    session->enableLinkAudio(want);
    session->enable(want);
    on = want;
    xTaskNotifyGive(task);
    return true;
}

extern "C" void link_tempo(float bpm)
{
    if (!on) return;
    want_bpm = bpm;
    now_bpm = bpm;          // (the next turn goes on from it)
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

// ---- Link Audio. Its thread hands over each packet as it comes; it goes into a buffer in PSRAM (net_in.c)
static net_in_t in;
static ableton::LinkAudioSource *source;
static char from[64];
static int voice = -1;
static std::atomic<unsigned> packets, last_frames, last_chans;
static std::atomic<bool> taking;
static uint8_t wanted[8];

// what comes by Link Audio's socket, in Link's task (platforms/asio/Socket.hpp); true: sound, which link_packet_in
// would have had (one that came in parts: too late for it, and only one task may put packets into the store)
extern "C" bool link_sound(const uint8_t *p, size_t n) { return link_packet_is(p, n); }

// each packet of sound as it comes, in lwIP's task
static void sound_in(const uint8_t *p, size_t n)
{
    static int16_t tmp[LINK_PACKET_SAMPLES];
    int chans = 0;
    const int64_t zero = beat_zero;
    const int frames = taking ? link_packet_put(&in, p, n, wanted, tmp, &chans, beat_known ? &zero : nullptr) : 0;
    if (frames > 0 && (!sender_known || !std::equal(sender_session.begin(), sender_session.end(), p + 28))) {
        sender_known = beat_known = false;
        std::copy(p + 28, p + 36, sender_session.begin());
        sender_known = true;
    }
    if (frames > 0) {
        packets++;
        last_frames = frames;
        last_chans = chans;
    }
}

// (link_hook.h) an IPv4 packet, in lwIP's task
extern "C" int link_packet_in(struct pbuf *p)
{
    size_t n;
    if (!on || p->next != nullptr) return 0;            // (WiFi's are in one piece)
    const uint8_t *sound = link_packet_ip((const uint8_t *)p->payload, p->len, &n);
    if (sound == nullptr) return 0;
    sound_in(sound, n);
    pbuf_free(p);
    return 1;
}

static void name_of(const ableton::LinkAudio::Channel &c, char *to, size_t n)
{
    snprintf(to, n, "%s / %s", c.peerName.c_str(), c.name.c_str());
}

extern "C" bool link_audio_channel(int i, char *name, int size)
{
    if (!on) return false;
    const auto all = session->channels();
    if (i < 0 || i >= (int)all.size()) return false;
    name_of(all[i], name, size);
    return true;
}

static int16_t *piece[NET_IN_PIECES];               // PSRAM; there while a channel is taken
static int pieces;
static net_in_mark_t *marks;
static float want_beats;                            // so many late as was asked for
constexpr size_t SPARE = 48 * 1024;                 // of PSRAM: left for the rest of the module

static float per_beat()
{
    const unsigned rate = atomic_load(&in.rate);
    const float bpm = now_bpm;
    return (rate ? rate : 44100) * 60.0f / (bpm > 20 ? bpm : 120.0f);
}

static int room_for()                               // pieces there is memory for, with those it has
{
    const size_t left = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) + pieces * NET_IN_PIECE_BYTES;
    return left > SPARE ? (int)((left - SPARE) / (NET_IN_PIECE_BYTES + 16)) : 0;
}

static void give_back(int down_to)
{
    while (pieces > down_to) heap_caps_free(piece[--pieces]);
}

static bool get_store(float beats)
{
    const float per = per_beat();
    int most = room_for();
    if (most > NET_IN_PIECES) most = NET_IN_PIECES;
    while (beats > 1 && !net_in_holds(most, beats, per)) beats /= 2;      // (net_in.c does the same)
    int n = net_in_pieces(beats, per);
    if (n > most) n = most;
    give_back(n);
    while (pieces < n && (piece[pieces] = (int16_t *)heap_caps_malloc(NET_IN_PIECE_BYTES, MALLOC_CAP_SPIRAM)) != nullptr) pieces++;
    if (marks == nullptr) marks = (net_in_mark_t *)heap_caps_malloc(NET_IN_MARKS * sizeof(net_in_mark_t), MALLOC_CAP_SPIRAM);
    if (pieces >= 4 && marks != nullptr) return true;
    give_back(0);
    return false;
}

extern "C" bool link_audio_grow(void)
{
    if (source == nullptr || want_beats <= 0 || net_in_holds(pieces, want_beats, per_beat())) return false;
    int most = room_for();
    if (most > NET_IN_PIECES) most = NET_IN_PIECES;
    return most > pieces && net_in_holds(most, want_beats, per_beat());
}

extern "C" bool link_audio_take(int i, int vid, int target_ms)
{
    static_assert(NET_IN_ROUND == BEATS_ROUND);
    taking = false;
    if (source != nullptr) {                        // (lwIP's task may be in sound_in: told to stop first)
        delete source;
        source = nullptr;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    voice = -1;
    from[0] = 0;
    audioLiveIn(-1, nullptr);
    if (pieces > 0) vTaskDelay(pdMS_TO_TICKS(20));  // (the audio task is through with the old one)
    if (i < 0 || !on || vid < -1 || vid > 1) {
        give_back(0);
        return i < 0;
    }
    const auto all = session->channels();
    const int beats = target_ms < 0 && target_ms >= -4 ? -target_ms : 0;
    if (i >= (int)all.size() || !get_store(beats)) {
        give_back(0);
        return false;
    }
    want_beats = beats;
    if (target_ms < 20 || target_ms > 500) target_ms = 250;
    net_in_init(&in, piece, pieces, target_ms * 441 / 10);
    if (beats) net_in_by_beats(&in, marks, beats);
    packets = 0;
    try {
        std::copy(all[i].id.begin(), all[i].id.end(), wanted);
        taking = true;
        // (it asks for the channel; the sound itself comes through link_packet_in)
        source = new ableton::LinkAudioSource(*session, all[i].id, [](ableton::LinkAudioSource::BufferHandle) {});
    } catch (const std::exception &e) {
        ESP_LOGE(TAG, "no source: %s", e.what());
        taking = false;
        return false;
    }
    name_of(all[i], from, sizeof(from));
    voice = vid;
    audioLiveIn(vid, &in);
    return true;
}

extern "C" void link_audio_status(link_audio_status_t *s)
{
    *s = {};
    s->channels = on ? (int)session->channels().size() : 0;
    snprintf(s->from, sizeof(s->from), "%s", from);
    s->voice = voice;
    s->on = source != nullptr;
    s->packets = packets;
    s->frames = last_frames;
    s->chans = last_chans;
    if (!s->on) return;
    s->rate = atomic_load(&in.rate);
    s->lost = atomic_load(&in.lost);
    s->dropped = atomic_load(&in.dropped);
    s->gaps = atomic_load(&in.gaps);
    s->ms = (atomic_load(&in.w) - atomic_load(&in.r)) / 44.1f;
    s->beats = in.late;
    s->off_ms = in.off / 44.1f;
}
