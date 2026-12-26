// preview.c: plays part of a sound from the card, mixed into the output (preview.h)
//
// The UI task opens the file, fills the start of a ring and lets the audio task play; a task of
// its own reads the rest behind it and ends with the last piece. The ring is small, so that a slice
// of any length plays beside an open tape too. The reader alone writes `filled`, the audio task
// `pos` (32-bit atomic loads and stores only: see recorder.c); both count from the part's start.
#include "esp_attr.h"
#include "preview.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "ff.h"

#define RING    32768           // frames (0.74 s, 128 KB); less if there is not the memory
#define CHUNK   2048            // frames read at once (46 ms, 8 KB, by way of internal RAM)
#define SECTOR  128             // frames
#define AHEAD   (3 * CHUNK)     // read before it begins

static int16_t *buf;
static uint32_t room;           // frames that it holds: a multiple of CHUNK
static atomic_int playing;
static atomic_uint pos, len, filled;    // frames of the part: played, all of them, read
static atomic_uint gaps;        // frames that came too late (silent instead)
static uint32_t origin;         // the sound's frame at 0
static char last_file[48];      // the file played last (preview_file)

static atomic_int reading;      // the reader has the file
static SemaphoreHandle_t wake;  // for the reader: stopped
static FIL *file;
static int16_t *piece;          // CHUNK frames, for the card's DMA

// after preview_stop(): the audio task's block in progress (0.7 ms) no longer reads buf. Two ticks:
// one may end at once, and 5 ms are none (a tick is 10 ms)
static void let_block_end(void)
{
    vTaskDelay(2);
}

static void close_file(void)
{
    if (file) f_close(file);
    heap_caps_free(file);
    heap_caps_free(piece);
    file = NULL;
    piece = NULL;
}

// the next frames into the ring, up to a sector's end; false: that was the last (or the card failed:
// the part ends there)
static bool read_piece(void)
{
    const uint32_t at = atomic_load(&filled), l = atomic_load(&len), r = at % room;
    uint32_t n = CHUNK - (origin + at) % SECTOR;
    UINT br = 0;
    if (n > l - at) n = l - at;
    if (f_read(file, piece, n * 4, &br) != FR_OK) br = 0;
    const uint32_t got = br / 4, first = got < room - r ? got : room - r;
    memcpy(buf + r * 2, piece, first * 4);
    memcpy(buf, piece + first * 2, (got - first) * 4);
    if (got < n) atomic_store(&len, at + got);
    atomic_store(&filled, at + got);
    return got == n && at + got < l;
}

static void reader_task(void *arg)
{
    (void)arg;
    bool more = true;
    while (more && atomic_load(&playing)) {
        if (atomic_load(&filled) - atomic_load(&pos) > room - CHUNK) xSemaphoreTake(wake, pdMS_TO_TICKS(20));
        else more = read_piece();
    }
    close_file();
    atomic_store(&reading, 0);
    vTaskDelete(NULL);
}

// the file is closed when this returns: the sound may be deleted or renamed next
void preview_stop(void)
{
    atomic_store(&playing, 0);
    if (!atomic_load(&reading)) return;
    xSemaphoreGive(wake);
    while (atomic_load(&reading)) vTaskDelay(1);
}

void preview_release(void)
{
    preview_stop();
    let_block_end();
    heap_caps_free(buf);
    buf = NULL;
}

int preview_play(const char *name, uint32_t start, uint32_t frames)
{
    char path[96];
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    return preview_play_file(path, start, frames);
}

int preview_play_file(const char *path, uint32_t start, uint32_t frames)
{
    preview_stop();
    let_block_end();
    if (wake == NULL && (wake = xSemaphoreCreateBinary()) == NULL) return -1;
    xSemaphoreTake(wake, 0);            // (given to a reader that had just ended)
    if (buf == NULL)
        for (room = RING; (buf = heap_caps_malloc(room * 4, MALLOC_CAP_SPIRAM)) == NULL && room > 4 * CHUNK;) room /= 2;
    if (buf == NULL) return -1;
    file = heap_caps_malloc(sizeof(FIL), MALLOC_CAP_DMA);       // over 4 KB: not on the stack
    piece = heap_caps_malloc(CHUNK * 4, MALLOC_CAP_DMA);
    if (file == NULL || piece == NULL || f_open(file, path, FA_READ) != FR_OK) {
        heap_caps_free(file);
        file = NULL;
        close_file();
        return -1;
    }
    origin = start;
    atomic_store(&pos, 0);
    atomic_store(&filled, 0);
    atomic_store(&gaps, 0);
    atomic_store(&len, frames);
    bool more = f_lseek(file, (FSIZE_t)start * 4) == FR_OK;
    if (more) while ((more = read_piece()) && atomic_load(&filled) < AHEAD) {}
    if (atomic_load(&filled) == 0) {
        close_file();
        return -1;
    }
    snprintf(last_file, sizeof(last_file), "%s", path);
    atomic_store(&playing, 1);
    if (more) {
        // (below the voices' readers and the tape)
        atomic_store(&reading, 1);
        if (xTaskCreatePinnedToCore(reader_task, "preview", 4096, NULL, 9, NULL, 0) == pdPASS) return 0;
        atomic_store(&reading, 0);
        atomic_store(&len, atomic_load(&filled));       // no memory for the task: what is there
    }
    close_file();
    return 0;
}

bool preview_status(uint32_t *p)
{
    bool on = atomic_load(&playing);
    if (p) *p = origin + atomic_load(&pos);
    return on;
}

const char *preview_file(void)
{
    return last_file;
}

uint32_t preview_gaps(void)
{
    return atomic_load(&gaps);
}

// (in flash: IRAM is nearly full, and only the editor plays slices)
static __attribute__((noinline)) void mix(float *sum, int n)
{
    uint32_t p = atomic_load(&pos);
    const uint32_t l = atomic_load(&len), f = atomic_load(&filled), frames = n / 2;
    const uint32_t end = f - p < frames ? f : p + frames;
    const float k = 1.0f / 32768.0f;
    if (end < l && end - p < frames) atomic_store(&gaps, atomic_load(&gaps) + frames - (end - p));
    for (uint32_t r = p % room; p < end; p++, sum += 2) {
        sum[0] += buf[r * 2] * k;
        sum[1] += buf[r * 2 + 1] * k;
        if (++r == room) r = 0;
    }
    atomic_store(&pos, p);
    if (p >= l) atomic_store(&playing, 0);
}

IRAM_ATTR void preview_mix(float *sum, int n)
{
    if (atomic_load(&playing)) mix(sum, n);
}
