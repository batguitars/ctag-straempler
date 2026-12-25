// preview.c: plays part of a sound from memory, mixed into the output (preview.h)
//
// The UI task stops the player, fills the buffer and starts it again; only then does the
// audio task read the buffer (32-bit atomic loads and stores only: see recorder.c).
#include "esp_attr.h"
#include "preview.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "ff.h"

static int16_t *buf;
static uint32_t room;           // frames that it holds
static atomic_int playing;
static atomic_uint pos, len;    // frames into the buffer
static uint32_t origin;         // the sound's frame at buf[0]
static char last_file[48];      // the file played last (preview_file)

// after preview_stop(): the audio task's block in progress (0.7 ms) no longer reads buf. Two ticks:
// one may end at once, and 5 ms are none (a tick is 10 ms)
static void let_block_end(void)
{
    vTaskDelay(2);
}

void preview_stop(void)
{
    atomic_store(&playing, 0);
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
    UINT br = 0;
    preview_stop();
    let_block_end();
    if (frames > PREVIEW_MAX_FRAMES) frames = PREVIEW_MAX_FRAMES;
    if (buf && room < frames) {
        heap_caps_free(buf);
        buf = NULL;
    }
    // (an open tape leaves about 300 KB: then the part's first second or two)
    if (buf == NULL)
        for (room = frames; (buf = heap_caps_malloc(room * 4, MALLOC_CAP_SPIRAM)) == NULL && room > 8192;) room /= 2;
    if (buf == NULL) return -1;
    if (frames > room) frames = room;
    FIL *f = heap_caps_malloc(sizeof(FIL), MALLOC_CAP_DMA);    // over 4 KB: not on the stack
    int ok = f && f_open(f, path, FA_READ) == FR_OK;
    if (ok) {
        ok = f_lseek(f, (FSIZE_t)start * 4) == FR_OK && f_read(f, buf, frames * 4, &br) == FR_OK;
        f_close(f);
    }
    heap_caps_free(f);
    if (!ok || br < 4) return -1;
    origin = start;
    snprintf(last_file, sizeof(last_file), "%s", path);
    atomic_store(&len, br / 4);
    atomic_store(&pos, 0);
    atomic_store(&playing, 1);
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

// (in flash: IRAM is nearly full, and only the editor plays slices)
static __attribute__((noinline)) void mix(float *sum, int n)
{
    uint32_t p = atomic_load(&pos), l = atomic_load(&len);
    const float k = 1.0f / 32768.0f;
    for (int i = 0; i < n && p < l; i += 2, p++) {
        sum[i] += buf[p * 2] * k;
        sum[i + 1] += buf[p * 2 + 1] * k;
    }
    atomic_store(&pos, p);
    if (p >= l) atomic_store(&playing, 0);
}

IRAM_ATTR void preview_mix(float *sum, int n)
{
    if (atomic_load(&playing)) mix(sum, n);
}
