// link_sim.c: Ableton Link's stand-in: a session of this module alone, its beats counted by the clock
#include "link_sync.h"

#include <math.h>
#include <stdio.h>

#include "audio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tempo.h"
#include "net_in.h"

static volatile bool on;
static volatile float bpm_now, want;
static volatile double beat_now;

// Link Audio: one channel, "Tone / Sine", 440 Hz at a quarter of full scale, in packets of 294 frames
static int16_t store[NET_IN_PIECES][2 * (NET_IN_PIECE + NET_IN_GUARD)];
static int pieces, asked;
static net_in_mark_t marks[NET_IN_MARKS];
static net_in_t in;
static volatile int voice = -1;
static volatile bool taken;
static unsigned packets;

static void tone(int64_t us)
{
    static int64_t due;
    static double phase;
    if (!taken) { due = us; return; }
    for (; due <= us; due += 294 * 1000000LL / 44100) {
        int16_t x[588];
        for (int i = 0; i < 294; i++, phase = fmod(phase + 440 / 44100.0, 1)) x[2 * i] = x[2 * i + 1] = 8192 * sin(2 * M_PI * phase);
        net_in_beat(&in, (int64_t)((beat_now - (us - due) * bpm_now / 60e6) * 1e6), 44100 * 60 / bpm_now);
        net_in_put(&in, packets++, x, 294, 2, 44100);
    }
}

bool link_audio_channel(int i, char *name, int size)
{
    if (!on || i != 0) return false;
    snprintf(name, size, "Tone / Sine");
    return true;
}

bool link_audio_take(int i, int vid, int target_ms)
{
    taken = false;
    voice = -1;
    audioLiveIn(-1, NULL);
    if (i < 0) return true;
    if (!on || i > 0 || vid < -1 || vid > 1) return false;
    vTaskDelay(pdMS_TO_TICKS(60));
    const int beats = target_ms < 0 && target_ms >= -4 ? -target_ms : 0;
    int16_t *piece[NET_IN_PIECES];
    for (int k = 0; k < NET_IN_PIECES; k++) piece[k] = store[k];
    pieces = net_in_pieces(beats, 44100 * 60 / bpm_now);
    asked = beats;
    if (target_ms < 20 || target_ms > 500) target_ms = 250;
    net_in_init(&in, piece, pieces, target_ms * 441 / 10);
    if (beats) net_in_by_beats(&in, marks, beats);
    packets = 0;
    voice = vid;
    taken = true;
    audioLiveIn(vid, &in);
    return true;
}

bool link_audio_grow(void)
{
    const float per = 44100 * 60 / bpm_now;
    return taken && asked && !net_in_holds(pieces, asked, per) && net_in_holds(net_in_pieces(asked, per), asked, per);
}

void link_audio_status(link_audio_status_t *s)
{
    *s = (link_audio_status_t){.channels = on, .voice = voice, .packets = packets, .on = taken};
    if (!taken) return;
    snprintf(s->from, sizeof(s->from), "Tone / Sine");
    s->frames = 294, s->chans = 2, s->rate = in.rate, s->lost = in.lost, s->dropped = in.dropped, s->gaps = in.gaps;
    s->ms = (in.w - in.r) / 44.1f, s->beats = in.late, s->off_ms = in.off / 44.1f;
}

static void run(void *arg)
{
    int64_t last = esp_timer_get_time();
    bool was = false;
    for (;;) {
        const int64_t t = esp_timer_get_time();
        beat_now = fmod(beat_now + (t - last) * bpm_now / 60e6, BEATS_ROUND);
        last = t;
        tone(t);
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
    if (!to) link_audio_take(-1, -1, 0);
    on = to;
    if (to && !begun) begun = xTaskCreate(run, "link", 4096, NULL, 6, NULL) == pdPASS;
    return begun || !to;
}

void link_tempo(float bpm) { if (on) bpm_now = want = bpm; }

void link_status(link_status_t *s)
{
    *s = (link_status_t){.on = on, .bpm = bpm_now, .beat = fmod(beat_now, 4)};
}
