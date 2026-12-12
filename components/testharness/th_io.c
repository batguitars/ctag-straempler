/*
 * Test harness: the audio engine's inputs and output, shared by the firmware's test builds
 * and the simulator. The audio task calls the hooks (testharness.h: TH_TRIG_LEVEL, TH_CV,
 * TH_AUDIO_TAP), which compile to nothing in release builds.
 *
 * - Trigger inputs: while the harness drives a trigger, its level replaces the input's.
 * - CV inputs and pots: a value set by the harness replaces the ADC's, until released.
 * - Audio: "rec:MS" records the output (16 bit stereo, in PSRAM on the module) while the
 *   following commands run; "audio" waits for the end and sends a summary per 50 ms:
 *
 *     TH> audio <frames> <window frames> <onset frame>
 *     TH> audiowin <start ms> <rms L> <rms R> <peak> <Hz L> <Hz R>     (repeated)
 *     TH> audioend
 *
 *   The windows start at the onset, the first sample above ONSET_LEVEL (none: at 0), so
 *   recordings of the same sound line up whatever the delay before it. Hz: rising zero
 *   crossings per second, a rough pitch for simple sounds.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "testharness.h"

#define SAMPLE_RATE 44100
#define WINDOW_FRAMES (SAMPLE_RATE / 20)   /* 50 ms */
#define MAX_REC_MS 10000
#define ONSET_LEVEL 64          /* of 32767: -54 dBFS */

/* ------------------------------------------------------------------ triggers and CV */

static atomic_int trig_override[2] = { -1, -1 };          /* -1: the input; 0/1: gate low/high */
static atomic_int cv_override[TH_CV_CHANNELS] = { -1, -1, -1, -1, -1, -1, -1, -1 };

void th_trig_set(int n, int high) { if (n >= 0 && n < 2) trig_override[n] = high; }
void th_cv_set(int ch, int value)
{
    if (ch < 0 || ch >= TH_CV_CHANNELS) return;
    cv_override[ch] = value < 0 ? -1 : value > 4095 ? 4095 : value;
}

/* the input is inverted on the board: a high gate reads 0 */
int th_trig_hook(int vid, int level)
{
    int o = (vid == 0 || vid == 1) ? trig_override[vid] : -1;
    return o < 0 ? level : !o;
}

void th_cv_hook(uint16_t *ctrl)
{
    for (int ch = 0; ch < TH_CV_CHANNELS; ch++) {
        int v = cv_override[ch];
        if (v >= 0) ctrl[ch] = (uint16_t)v;
    }
}

/* ------------------------------------------------------------------ audio recording */

static int16_t *rec;            /* interleaved L/R */
static size_t rec_frames;       /* length of the recording */
static atomic_size_t rec_pos;   /* frames recorded; the audio task writes, rec_frames ends it */
static atomic_bool recording;

void th_audio_hook(const int32_t *out, int n_samples)
{
    if (!recording) return;
    size_t pos = rec_pos, n = (size_t)n_samples / 2;
    if (pos + n > rec_frames) n = rec_frames - pos;
    for (size_t i = 0; i < n; i++) {
        /* 24 bit, left-justified in 32: keep the top 16 */
        rec[2 * (pos + i)] = (int16_t)(out[2 * i] >> 16);
        rec[2 * (pos + i) + 1] = (int16_t)(out[2 * i + 1] >> 16);
    }
    rec_pos = pos + n;
    if (pos + n >= rec_frames) recording = false;
}

int th_rec_start(int ms)
{
    if (ms <= 0 || ms > MAX_REC_MS) {
        th_reply("err rec: 1-%d ms", MAX_REC_MS);
        return -1;
    }
    recording = false;
    vTaskDelay(pdMS_TO_TICKS(10));   /* the audio task may still be in th_audio_hook */
    free(rec);
    rec_frames = (size_t)ms * SAMPLE_RATE / 1000;
    rec = heap_caps_malloc(rec_frames * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!rec) {
        th_reply("err rec: no memory for %d ms", ms);
        return -1;
    }
    rec_pos = 0;
    recording = true;
    return 0;
}

void th_audio_report(void)
{
    if (!rec) {
        th_reply("err audio: nothing recorded (rec:MS first)");
        return;
    }
    /* wait for the end of the recording (the audio task runs in real time) */
    int waited = 0;
    while (recording && waited < MAX_REC_MS + 2000) {
        vTaskDelay(pdMS_TO_TICKS(20));
        waited += 20;
    }
    size_t frames = rec_pos;
    if (recording) th_reply("err audio: the recording did not finish (is the audio engine running?)");
    size_t onset = 0;
    while (onset < frames && abs(rec[2 * onset]) <= ONSET_LEVEL && abs(rec[2 * onset + 1]) <= ONSET_LEVEL)
        onset++;
    if (onset == frames) onset = 0;
    printf("TH> audio %u %d %u\n", (unsigned)frames, WINDOW_FRAMES, (unsigned)onset);
    for (size_t a = onset; a < frames; a += WINDOW_FRAMES) {
        size_t b = a + WINDOW_FRAMES < frames ? a + WINDOW_FRAMES : frames;
        double sl = 0, sr = 0;
        int peak = 0, zl = 0, zr = 0;
        for (size_t i = a; i < b; i++) {
            int l = rec[2 * i], r = rec[2 * i + 1];
            sl += (double)l * l;
            sr += (double)r * r;
            if (abs(l) > peak) peak = abs(l);
            if (abs(r) > peak) peak = abs(r);
            if (i > a) {
                if (rec[2 * (i - 1)] < 0 && l >= 0) zl++;
                if (rec[2 * (i - 1) + 1] < 0 && r >= 0) zr++;
            }
        }
        size_t n = b - a;
        double secs = (double)n / SAMPLE_RATE;
        printf("TH> audiowin %u %d %d %d %d %d\n", (unsigned)(a * 1000 / SAMPLE_RATE),
               (int)lround(sqrt(sl / (double)n)), (int)lround(sqrt(sr / (double)n)), peak,
               (int)lround(zl / secs), (int)lround(zr / secs));
    }
    printf("TH> audioend\n");
    fflush(stdout);
}
