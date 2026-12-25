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
 * - Input: "inlevel:MS" measures the codec input as it arrives (32 bit words, before any
 *   processing) for MS ms and replies, per channel (slot 0 = L, slot 1 = R as the audio
 *   code uses them): peak and RMS in dBFS, DC offset, how many words were exactly 0 and
 *   the lowest 8 bits' activity (a channel with no data at all stays exactly 0), the
 *   frequency (rising zero crossings per second) and the crest factor (peak / RMS in dB,
 *   3.0 for a clean sine; a word received one bit off is distorted and differs).
 * - Tone: "tone:LHZ/RHZ[/DBFS]" (e.g. tone:440/1000) replaces the output with a sine per channel (default
 *   -24 dBFS; 0 Hz: silence), "tone:off" ends it: with the outputs patched into the inputs,
 *   inlevel shows where each arrives and whether it arrives clean.
 *
 *   The windows start at the onset, the first sample above ONSET_LEVEL (none: at 0), so
 *   recordings of the same sound line up whatever the delay before it. Hz: rising zero
 *   crossings per second, a rough pitch for simple sounds.
 */
#include "esp_attr.h"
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
    cv_override[ch] = value == TH_CV_SWEEP ? TH_CV_SWEEP : value < 0 ? -1 : value > 4095 ? 4095 : value;
}

/* the physical inputs' edges, as the audio task polls them (once a block, 0.73 ms): how
 * many, and how many after a level that lasted under 5 ms (a glitch or contact bounce) */
static volatile int trig_level[2] = { -1, -1 };
static volatile uint32_t trig_edges[2], trig_short[2], trig_polls_same[2];
#define TRIG_SHORT_POLLS 7      /* 7 blocks of 32 frames: 5 ms */

void th_trig_stats(int vid, int *level, uint32_t *edges, uint32_t *short_pulses)
{
    *level = trig_level[vid];
    *edges = trig_edges[vid];
    *short_pulses = trig_short[vid];
}

/* the input is inverted on the board: a high gate reads 0 */
__attribute__((optimize("Os"))) IRAM_ATTR int th_trig_hook(int vid, int level)
{
#if CONFIG_STRAEMPLER_QEMU
    level = 1;      // QEMU's pins read 0, a trigger held from the start: open, so that gate: plays a voice
#endif
    if (vid == 0 || vid == 1) {
        if (trig_level[vid] >= 0 && level != trig_level[vid]) {
            trig_edges[vid]++;
            if (trig_polls_same[vid] < TRIG_SHORT_POLLS) trig_short[vid]++;
            trig_polls_same[vid] = 0;
        } else if (trig_polls_same[vid] < 0xffffffffu) {
            trig_polls_same[vid]++;
        }
        trig_level[vid] = level;
    }
    int o = (vid == 0 || vid == 1) ? trig_override[vid] : -1;
    return o < 0 ? level : !o;
}

static volatile uint16_t cv_seen[TH_CV_CHANNELS];     /* what the audio task used last */

__attribute__((optimize("Os"))) IRAM_ATTR void th_cv_hook(uint16_t *ctrl)
{
    static int sweep;               /* TH_CV_SWEEP: up and down over the range, about 1 s each way */
    sweep = (sweep + 3) % 8190;
    for (int ch = 0; ch < TH_CV_CHANNELS; ch++) {
        int v = cv_override[ch];
        if (v == TH_CV_SWEEP) v = sweep < 4095 ? sweep : 8189 - sweep;
        if (v >= 0) ctrl[ch] = (uint16_t)v;
        cv_seen[ch] = ctrl[ch];
    }
}

uint16_t th_cv_reading(int ch) { return ch >= 0 && ch < TH_CV_CHANNELS ? cv_seen[ch] : 0; }

/* ------------------------------------------------------------------ audio recording */

static int16_t *rec;            /* interleaved L/R */
static size_t rec_frames;       /* length of the recording */
static atomic_size_t rec_pos;   /* frames recorded; the audio task writes, rec_frames ends it */
static atomic_bool recording;

extern atomic_bool th_tape_running;

/* (in flash: IRAM is nearly full, and it runs only for the harness's recordings; the tone below too) */
static __attribute__((noinline)) void record(const int32_t *out, int n_samples)
{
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

IRAM_ATTR void th_audio_hook(const int32_t *out, int n_samples)
{
    if (atomic_load_explicit(&th_tape_running, memory_order_acquire)) th_tape_block(n_samples);
    if (recording) record(out, n_samples);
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

/* recsave:PATH: the recording as it is (16 bit stereo, 44.1 kHz) into a file on the card */
void th_rec_save(const char *path)
{
    for (int waited = 0; recording && waited < MAX_REC_MS + 2000; waited += 20) vTaskDelay(pdMS_TO_TICKS(20));
    char full[96];
    snprintf(full, sizeof(full), "/sdcard%s", path);
    FILE *f = rec && !recording ? fopen(full, "wb") : NULL;
    const size_t n = f ? fwrite(rec, 2 * sizeof(int16_t), rec_pos, f) : 0;
    const bool ok = f && fclose(f) == 0 && n == rec_pos;
    th_reply(ok ? "recsave %u frames" : "err recsave: not recorded or not written (%u frames)", (unsigned)n);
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

/* the frequency of each channel of the recording, precisely: the rising zero crossings
 * placed between samples (linear), after the sound's start and a settling time; the median
 * period, so one discontinuity (a dropped or repeated piece) does not move it; for a steady
 * tone a fraction of a cent. glitches: periods more than 2 % off the median */
#define FREQ_SETTLE_MS 100

static int cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

static double freq_of(int ch, size_t from, size_t frames, int *crossings, int *glitches)
{
    size_t cap = 4096, n = 0;
    float *per = malloc(cap * sizeof(float));
    double prev = -1.0;
    *crossings = 0;
    *glitches = 0;
    if (!per) return 0.0;
    for (size_t i = from + 1; i < frames; i++) {
        int a = rec[2 * (i - 1) + ch], b = rec[2 * i + ch];
        if (a < 0 && b >= 0) {
            double t = (double)(i - 1) + (double)(-a) / (double)(b - a);
            if (prev >= 0.0) {
                if (n == cap) {
                    float *more = realloc(per, 2 * cap * sizeof(float));
                    if (!more) break;
                    per = more;
                    cap *= 2;
                }
                per[n++] = (float)(t - prev);
            }
            prev = t;
            (*crossings)++;
        }
    }
    double hz = 0.0;
    if (n > 0) {
        qsort(per, n, sizeof(float), cmp_float);
        double med = n % 2 ? per[n / 2] : 0.5 * (per[n / 2 - 1] + per[n / 2]);
        /* the mean of the periods within 2 % of the median: as exact as the median, finer */
        double sum = 0.0;
        size_t used = 0;
        for (size_t k = 0; k < n; k++) {
            if (fabs(per[k] - med) <= 0.02 * med) { sum += per[k]; used++; }
            else (*glitches)++;
        }
        hz = used ? SAMPLE_RATE / (sum / used) : 0.0;
    }
    free(per);
    return hz;
}

void th_freq_report(void)
{
    if (!rec) {
        th_reply("err freq: nothing recorded (rec:MS first)");
        return;
    }
    int waited = 0;
    while (recording && waited < MAX_REC_MS + 2000) {
        vTaskDelay(pdMS_TO_TICKS(20));
        waited += 20;
    }
    size_t frames = rec_pos, onset = 0;
    while (onset < frames && abs(rec[2 * onset]) <= ONSET_LEVEL && abs(rec[2 * onset + 1]) <= ONSET_LEVEL)
        onset++;
    size_t from = onset + (size_t)FREQ_SETTLE_MS * SAMPLE_RATE / 1000;
    if (from >= frames) {
        th_reply("err freq: no sound after the first %d ms", FREQ_SETTLE_MS);
        return;
    }
    int nl, nr, gl, gr;
    double fl = freq_of(0, from, frames, &nl, &gl), fr = freq_of(1, from, frames, &nr, &gr);
    th_reply("freq L=%.4f R=%.4f crossings=%d/%d glitches=%d/%d from_ms=%u", fl, fr, nl, nr, gl, gr,
             (unsigned)(from * 1000 / SAMPLE_RATE));
}

/* ------------------------------------------------------------------ input level */

typedef struct {
    double sum, sq;
    int64_t peak;
    uint32_t zeros, n, crossings;
    int32_t or_bits, prev;
} in_stat_t;

static in_stat_t in_st[2];
static atomic_bool in_measuring;

IRAM_ATTR bool th_input_wanted(void) { return in_measuring; }

void th_input_hook(const int32_t *in, int n_samples)
{
    if (!in_measuring) return;
    for (int i = 0; i < n_samples; i++) {
        in_stat_t *s = &in_st[i & 1];
        int64_t v = in[i];
        s->sum += (double)v;
        s->sq += (double)v * (double)v;
        if (llabs(v) > s->peak) s->peak = llabs(v);
        if (v == 0) s->zeros++;
        if (s->n > 0 && s->prev < 0 && in[i] >= 0) s->crossings++;
        s->prev = in[i];
        s->or_bits |= in[i];
        s->n++;
    }
}

static double dbfs(double v) { return v > 0 ? 20.0 * log10(v / 2147483648.0) : -999.0; }

void th_inlevel(int ms)
{
    if (ms <= 0 || ms > MAX_REC_MS) {
        th_reply("err inlevel: 1-%d ms", MAX_REC_MS);
        return;
    }
    in_measuring = false;
    vTaskDelay(pdMS_TO_TICKS(10));
    memset(in_st, 0, sizeof(in_st));
    in_measuring = true;
    vTaskDelay(pdMS_TO_TICKS(ms));
    in_measuring = false;
    vTaskDelay(pdMS_TO_TICKS(10));
    if (in_st[0].n == 0) {
        th_reply("err inlevel: no input arrived (is the audio engine running?)");
        return;
    }
    for (int c = 0; c < 2; c++) {
        in_stat_t *s = &in_st[c];
        double mean = s->sum / s->n, rms = sqrt(s->sq / s->n - mean * mean);
        double secs = (double)s->n / SAMPLE_RATE;
        th_reply("inlevel %s n=%u peak=%.1f rms=%.1f dc=%.1f zeros=%u lowbits=%02x hz=%.0f crest=%.1f",
                 c ? "R" : "L", (unsigned)s->n, dbfs((double)s->peak), dbfs(rms), dbfs(fabs(mean)),
                 (unsigned)s->zeros, (unsigned)(s->or_bits & 0xff), s->crossings / secs,
                 rms > 0 ? dbfs((double)s->peak) - dbfs(rms) : 0.0);
    }
}

/* ------------------------------------------------------------------ test tone */

static volatile float tone_inc[2], tone_amp;     /* phase step per sample (cycles); 0: off */
static volatile bool tone_on;
static float tone_ph[2];

static __attribute__((noinline)) void tone(int32_t *out, int n_samples)
{
    for (int i = 0; i < n_samples; i++) {
        int c = i & 1;
        float v = tone_inc[c] > 0 ? sinf(2.0f * (float)M_PI * tone_ph[c]) * tone_amp : 0.0f;
        out[i] = (int32_t)(v * 2147483647.0f) & ~0xFF;      /* the codec takes 24 bits */
        tone_ph[c] += tone_inc[c];
        if (tone_ph[c] >= 1.0f) tone_ph[c] -= 1.0f;
    }
}

IRAM_ATTR void th_tone_hook(int32_t *out, int n_samples)
{
    if (tone_on) tone(out, n_samples);
}

void th_tone(const char *val)
{
    if (strcmp(val, "off") == 0) {
        tone_on = false;
        th_reply("tone off");
        return;
    }
    float l = -1, r = -1, db = -24;
    if (sscanf(val, "%f/%f/%f", &l, &r, &db) < 2 || l < 0 || r < 0 || l > 20000 || r > 20000 || db > 0) {
        th_reply("err tone: LHZ/RHZ[/DBFS] or off");
        return;
    }
    tone_amp = powf(10.0f, db / 20.0f);
    tone_inc[0] = l / SAMPLE_RATE;
    tone_inc[1] = r / SAMPLE_RATE;
    tone_on = true;
    th_reply("tone L=%.0f R=%.0f %.0f dBFS", l, r, db);
}
