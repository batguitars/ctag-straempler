// recorder.c: records the codec input or the module's output to the SD card (recorder.h)
//
// Who changes the state (so no locks are needed):
//   recorder_arm()  (menu)       IDLE/DONE/ERROR -> ARMED or RECORDING
//   audio task                   ARMED -> RECORDING, ARMED -> IDLE (disarmed),
//                                ARMED/RECORDING -> SAVING
//   writer task                  SAVING -> DONE, ERROR or IDLE (nothing recorded)
// The ring buffer has one producer (the audio task: head) and one consumer (the writer:
// tail). Only loads and stores of 32-bit atomics: an exchange, or any 1-byte atomic, calls
// a helper that ESP-IDF places in IRAM, which is full. Requests to the audio task (stop,
// meter reset) are counters it acknowledges. Measured on the module (PROGRESS.md, sdbench): 8 KB writes take at most 15 ms
// while both voices play, so the 1 MB buffer (5.9 s of stereo) is a wide margin.
#include "esp_attr.h"
#include "recorder.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <time.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "ff.h"
#include "cJSON.h"
#include "fileio.h"
#include "close_file.h"
#include "wave.h"

static const char *TAG = "REC";

#define RING_SAMPLES   (128 * 1024)     // int16: 256 KB, 1.5 s (the card's slowest write beside two voices: 13 ms)
#define WRITE_SAMPLES  4096             // 8 KB per card write
#define TMP_PATH       "/USR/REC.TMP"   // FatFS paths
#define WRITER_PERIOD_MS 20

static int16_t *ring;
// the recording's peak file (wave.h), filled in by the audio task: min/max per block
#define REC_MAX_S 300
#define PEAK_BLOCKS ((REC_MAX_S * REC_SAMPLE_RATE + WAVE_BLOCK_FRAMES - 1) / WAVE_BLOCK_FRAMES)
static int16_t *peaks;
static atomic_uint head, tail;          // in samples, wrapping at 2^32 (RING_SAMPLES divides it)
static atomic_int state = REC_IDLE;
static atomic_uint stop_seq, stop_ack;  // recorder_stop() counts up; the audio task acknowledges
static atomic_int write_failed, monitor_on, listen_on;
static atomic_int monitor_src = REC_SRC_INPUT;
static atomic_uint rec_frames;          // audio task: frames recorded so far
static atomic_uint peak_l, peak_r;      // 0..32767
static atomic_uint peak_seq, peak_ack;  // recorder_get_peaks() counts up: start a new peak
static rec_cfg_t cfg;                   // written by recorder_arm() before the state changes
static uint32_t max_frames;
static int32_t threshold;               // 0..32767
static bool cut_short;

// written by the writer before it sets DONE/ERROR
static uint32_t saved_frames;
static char saved_name[16];
static const char *error_msg;

const char *recorder_state_name(rec_state_t s)
{
    static const char *const names[] = {"idle", "armed", "recording", "saving", "done", "error"};
    return (unsigned)s < sizeof(names) / sizeof(names[0]) ? names[s] : "?";
}

const char *recorder_source_name(rec_source_t s)
{
    static const char *const names[] = {"input", "output", "voice 1", "voice 2", "voice 1 raw", "voice 2 raw"};
    return (unsigned)s < REC_SRC_COUNT ? names[s] : "?";
}

int recorder_arm(const rec_cfg_t *c)
{
    int st = atomic_load(&state);
    if (ring == NULL || st == REC_ARMED || st == REC_RECORDING || st == REC_SAVING) return -1;
    cfg = *c;
    if (cfg.max_s < 1) cfg.max_s = 1;
    if (cfg.max_s > REC_MAX_S) cfg.max_s = REC_MAX_S;
    max_frames = (uint32_t)cfg.max_s * REC_SAMPLE_RATE;
    threshold = (int32_t)(32767.0f * powf(10.0f, cfg.threshold_db / 20.0f));
    atomic_store(&head, 0);
    atomic_store(&tail, 0);
    atomic_store(&rec_frames, 0);
    atomic_store(&stop_ack, atomic_load(&stop_seq));    // an earlier stop does not count
    atomic_store(&write_failed, 0);
    cut_short = false;
    error_msg = NULL;
    saved_name[0] = '\0';
    const bool now = cfg.start == REC_START_PRESS || cfg.start == REC_START_PLAY;
    ESP_LOGI(TAG, "%s: %s, %s, max %d s%s", now ? "Recording" : "Armed", recorder_source_name(cfg.source),
             cfg.mono ? "mono" : "stereo", cfg.max_s, cfg.start == REC_START_PLAY ? ", playing the voice" : "");
    atomic_store(&state, now ? REC_RECORDING : REC_ARMED);
    return 0;
}

void recorder_stop(void)
{
    atomic_store(&stop_seq, atomic_load(&stop_seq) + 1);
}

// audio task: whether recorder_stop() was called since the last look
static bool stop_requested(void)
{
    unsigned seq = atomic_load(&stop_seq);
    if (seq == atomic_load(&stop_ack)) return false;
    atomic_store(&stop_ack, seq);
    return true;
}

void recorder_get_status(rec_status_t *st)
{
    st->state = atomic_load(&state);
    st->max_frames = max_frames;
    st->cut_short = cut_short;
    st->error = error_msg;
    if (st->state == REC_DONE) {
        st->frames = saved_frames;
        snprintf(st->name, sizeof(st->name), "%s", saved_name);
    } else {
        st->frames = atomic_load(&rec_frames);
        st->name[0] = '\0';
    }
}

void recorder_set_listen(bool on)
{
    atomic_store(&listen_on, on);
}

IRAM_ATTR bool recorder_listening(void)
{
    return atomic_load(&listen_on) && atomic_load(&monitor_on) && atomic_load(&monitor_src) == REC_SRC_INPUT;
}

void recorder_set_monitor(bool on, rec_source_t src)
{
    atomic_store(&monitor_src, src);
    atomic_store(&monitor_on, on);
}

void recorder_get_peaks(float *l, float *r)
{
    *l = atomic_load(&peak_l) / 32767.0f;
    *r = atomic_load(&peak_r) / 32767.0f;
    atomic_store(&peak_seq, atomic_load(&peak_seq) + 1);
}

static bool active(int st)
{
    return st == REC_ARMED || st == REC_RECORDING;
}

IRAM_ATTR bool recorder_needs_input(void)
{
    int st = atomic_load(&state);
    if (active(st)) return cfg.source == REC_SRC_INPUT;
    return atomic_load(&monitor_on) && atomic_load(&monitor_src) == REC_SRC_INPUT;
}

// the source of this block: what is recorded, or else what the meter shows; -1 nothing
static int block_source(void)
{
    if (active(atomic_load(&state))) return cfg.source;
    return atomic_load(&monitor_on) ? atomic_load(&monitor_src) : -1;
}

IRAM_ATTR int recorder_voice_tap(int vid)
{
    const int s = block_source();
    if (s < 0 || rec_src_voice((rec_source_t)s) != vid) return 0;
    return rec_src_raw((rec_source_t)s) ? 2 : 1;
}

IRAM_ATTR bool recorder_play_gate(int vid)
{
    if (atomic_load(&state) != REC_RECORDING || cfg.start != REC_START_PLAY) return false;
    return cfg.source == REC_SRC_OUTPUT || rec_src_voice(cfg.source) == vid;
}

// 24 bit left-justified codec samples to 16 bit (arithmetic shift, as GCC does)
static inline int16_t to16(int32_t s)
{
    return (int16_t)(s >> 16);
}

// (for size: IRAM is nearly full)
__attribute__((optimize("Os"))) IRAM_ATTR void recorder_audio_block(const int32_t *in, const int32_t *out, const int32_t *const voice[2], int n,
                          const bool gate[2])
{
    int st = atomic_load(&state);
    rec_source_t src_sel;
    if (active(st)) src_sel = cfg.source;
    else if (atomic_load(&monitor_on)) src_sel = atomic_load(&monitor_src);
    else return;
    const int v = rec_src_voice(src_sel);
    const int32_t *src = src_sel == REC_SRC_INPUT ? in : v >= 0 ? voice[v] : out;
    if (src == NULL) return;    // the input was not read in this block (it will be next)

    int32_t pl = 0, pr = 0;
    for (int i = 0; i < n; i += 2) {
        int32_t l = to16(src[i]), r = to16(src[i + 1]);
        if (l < 0) l = -l;
        if (r < 0) r = -r;
        if (l > pl) pl = l;
        if (r > pr) pr = r;
    }
    if (pl > 32767) pl = 32767;
    if (pr > 32767) pr = 32767;
    unsigned seq = atomic_load(&peak_seq);
    if (seq != atomic_load(&peak_ack)) {        // read: a new peak from this block on
        atomic_store(&peak_ack, seq);
        atomic_store(&peak_l, pl);
        atomic_store(&peak_r, pr);
    } else {
        if ((unsigned)pl > atomic_load(&peak_l)) atomic_store(&peak_l, pl);
        if ((unsigned)pr > atomic_load(&peak_r)) atomic_store(&peak_r, pr);
    }

    if (!active(st)) return;
    bool gated = cfg.start == REC_START_GATE0 || cfg.start == REC_START_GATE1;
    bool gate_on = gated && gate[cfg.start == REC_START_GATE1];

    if (st == REC_ARMED) {
        if (stop_requested()) {                         // disarmed
            atomic_store(&state, REC_IDLE);
            return;
        }
        if (atomic_load(&write_failed)) {
            atomic_store(&state, REC_SAVING);
            return;
        }
        bool go = gated ? gate_on : (pl >= threshold || pr >= threshold);
        if (!go) return;
        atomic_store(&state, REC_RECORDING);
    }

    // recording
    bool stop = stop_requested() || atomic_load(&write_failed) || (gated && !gate_on);
    uint32_t frames = atomic_load(&rec_frames);
    if (!stop) {
        uint32_t todo = (uint32_t)n / 2;
        if (todo > max_frames - frames) todo = max_frames - frames;
        uint32_t h = atomic_load(&head);
        if (RING_SAMPLES - (h - atomic_load(&tail)) < todo * 2) {
            cut_short = true;   // the card fell too far behind: keep what is recorded
            stop = true;
        } else {
            for (uint32_t i = 0; i < todo; i++) {
                int16_t l = to16(src[i * 2]), r = to16(src[i * 2 + 1]);
                if (cfg.mono) l = r = (int16_t)(((int32_t)l + r) / 2);
                ring[(h + i * 2) % RING_SAMPLES] = l;
                ring[(h + i * 2 + 1) % RING_SAMPLES] = r;
                uint32_t fi = frames + i, b = fi / WAVE_BLOCK_FRAMES;
                int16_t lo = l < r ? l : r, hi = l < r ? r : l;
                if (fi % WAVE_BLOCK_FRAMES == 0 || lo < peaks[b * 2]) peaks[b * 2] = lo;
                if (fi % WAVE_BLOCK_FRAMES == 0 || hi > peaks[b * 2 + 1]) peaks[b * 2 + 1] = hi;
            }
            atomic_store(&head, h + todo * 2);
            frames += todo;
            atomic_store(&rec_frames, frames);
            if (frames >= max_frames) stop = true;
        }
    }
    if (stop) atomic_store(&state, REC_SAVING);
}

// ---- writer task ----

static FIL file;            // static: FIL holds a sector buffer
static FILINFO finfo;
static bool file_open;
static uint32_t file_bytes;

static void fail(const char *msg)
{
    if (!atomic_load(&write_failed)) {
        error_msg = msg;
        ESP_LOGE(TAG, "%s", msg);
        atomic_store(&write_failed, 1);
    }
}

// the highest n of the REC_nnnn.RAW files in /USR, plus one
static int next_number(void)
{
    FF_DIR dir;
    int next = 1;
    if (f_opendir(&dir, "/USR") != FR_OK) return next;
    while (f_readdir(&dir, &finfo) == FR_OK && finfo.fname[0]) {
        // no sscanf: in PSRAM builds libc's scanf code goes into IRAM, which is full
        if (strncasecmp(finfo.fname, "REC_", 4) != 0) continue;
        const char *p = finfo.fname + 4;
        int n = 0, digits = 0;
        for (; *p >= '0' && *p <= '9' && digits < 6; p++, digits++) n = n * 10 + (*p - '0');
        if (digits > 0 && strcasecmp(p, ".RAW") == 0 && n >= next) next = n + 1;
    }
    f_closedir(&dir);
    return next;
}

static void write_info(const char *name, uint32_t frames)
{
    char buf[96], date[24] = "";
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year + 1900 >= 2024) strftime(date, sizeof(date), ", %Y-%m-%d %H:%M", &tm);

    cJSON *root = cJSON_CreateObject();
    snprintf(buf, sizeof(buf), "%s.raw", name);
    cJSON_AddStringToObject(root, "name", buf);
    cJSON_AddStringToObject(root, "id", name);
    snprintf(buf, sizeof(buf), "Recorded from the %s, %.1f s%s%s", recorder_source_name(cfg.source),
             frames / (float)REC_SAMPLE_RATE, cfg.mono ? ", mono" : "", date);
    cJSON_AddStringToObject(root, "description", buf);
    cJSON_AddStringToObject(root, "tags_s", "recording");
    cJSON_AddStringToObject(root, "username", "myself");
    cJSON_AddStringToObject(root, "url", "recorded");
    cJSON_AddStringToObject(root, "license", "own license");
    cJSON_AddNumberToObject(root, "frames", frames);
    cJSON_AddStringToObject(root, "source", recorder_source_name(cfg.source));
    cJSON_AddBoolToObject(root, "mono", cfg.mono);
    snprintf(buf, sizeof(buf), "/sdcard/USR/%s.JSN", name);
    writeJSONObject(buf, root);
    cJSON_Delete(root);
}

static void finish(void)
{
    if (!file_open) {
        atomic_store(&state, atomic_load(&write_failed) ? REC_ERROR : REC_IDLE);
        return;
    }
    file_open = false;
    file_bytes &= ~3u;      // whole frames (a failed write can stop in between)
    if (file_bytes == 0) {
        close_file(&file);
        f_unlink(TMP_PATH);
        atomic_store(&state, atomic_load(&write_failed) ? REC_ERROR : REC_IDLE);
        return;
    }
    if (atomic_load(&write_failed)) {
        cut_short = true;   // e.g. the card is full: keep what was written
        f_lseek(&file, file_bytes);
        f_truncate(&file);
    }
    if (close_file(&file) != FR_OK) {
        f_unlink(TMP_PATH);
        error_msg = "card error while closing the file";
        atomic_store(&state, REC_ERROR);
        return;
    }
    char path[32];
    int n = next_number();
    FRESULT fr = FR_EXIST;
    for (int tries = 0; tries < 20 && fr == FR_EXIST; tries++, n++) {
        snprintf(saved_name, sizeof(saved_name), "REC_%04d", n);
        snprintf(path, sizeof(path), "/USR/%s.RAW", saved_name);
        fr = f_rename(TMP_PATH, path);
    }
    if (fr != FR_OK) {
        f_unlink(TMP_PATH);
        error_msg = "cannot name the recording";
        atomic_store(&state, REC_ERROR);
        return;
    }
    saved_frames = file_bytes / 4;
    write_info(saved_name, saved_frames);
    if (wave_peaks_write(saved_name, saved_frames, peaks, (saved_frames + WAVE_BLOCK_FRAMES - 1) / WAVE_BLOCK_FRAMES) != 0)
        ESP_LOGW(TAG, "No peak file for %s (made when it is opened)", saved_name);
    ESP_LOGI(TAG, "Saved %s: %lu frames (%.1f s)%s", saved_name, (unsigned long)saved_frames,
             saved_frames / (float)REC_SAMPLE_RATE, cut_short ? ", cut short" : "");
    atomic_store(&state, REC_DONE);
}

static void writer_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(WRITER_PERIOD_MS));
        int st = atomic_load(&state);

        if (!file_open && (active(st) || st == REC_SAVING) && !atomic_load(&write_failed)) {
            f_mkdir("/USR");
            if (f_open(&file, TMP_PATH, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
                file_open = true;
                file_bytes = 0;
            } else {
                fail("cannot create the file on the card");
            }
        }

        if (file_open && !atomic_load(&write_failed)) {
            for (;;) {
                uint32_t t = atomic_load(&tail), avail = atomic_load(&head) - t;
                if (avail == 0 || (avail < WRITE_SAMPLES && st != REC_SAVING)) break;
                uint32_t chunk = avail < WRITE_SAMPLES ? avail : WRITE_SAMPLES;
                uint32_t to_end = RING_SAMPLES - t % RING_SAMPLES;
                if (chunk > to_end) chunk = to_end;
                UINT bw = 0;
                FRESULT fr = f_write(&file, &ring[t % RING_SAMPLES], chunk * 2, &bw);
                file_bytes += bw;
                if (fr != FR_OK || bw != chunk * 2) {
                    fail(fr == FR_OK ? "the card is full" : "card write error");
                    break;
                }
                atomic_store(&tail, t + chunk);
            }
        }

        if (st == REC_SAVING) {
            finish();
        } else if (st == REC_IDLE && file_open) {     // disarmed before anything was recorded
            close_file(&file);
            f_unlink(TMP_PATH);
            file_open = false;
        }
    }
}

void recorder_init(void)
{
    if (ring) return;
    ring = heap_caps_malloc(RING_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    peaks = heap_caps_malloc(PEAK_BLOCKS * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (ring == NULL || peaks == NULL) {
        heap_caps_free(ring);
        heap_caps_free(peaks);
        ring = NULL;
        ESP_LOGE(TAG, "No memory for the recording buffer: recording is off");
        return;
    }
    f_unlink(TMP_PATH);     // left over if the power went off while recording
    xTaskCreatePinnedToCore(writer_task, "rec_writer", 6144, NULL, 10, NULL, 0);
}
