// menu_playview.c: the play screen's waveforms (the main menu). Each voice's sound is drawn
// across its panel and the playhead moves over it. The columns come from the sound's peak
// file (/USR/<name>.PKS, or /RAW/<id>.PKS for a Freesound sound: wave.h), which a background
// task makes once from the RAW when it is missing or does not match the RAW's length. The
// task works out the columns; the UI task draws them (the TFT library is not thread-safe),
// told by EV_WAVE_READY.
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "tft.h"
#include "audio.h"
#include "wave.h"
#include "ui_events.h"
#include "menu_playview.h"
#include "display.h"

#define PV_X 10
#define PV_COLS 301             // as the playhead's positions (audio.c: position_on_bar, 0-300)
#define PV_H 76
static const int pv_y[2] = {46, 148};

static const color_t PV_BG = {32, 32, 48};
static const color_t PV_WAVE = {90, 150, 210};
static const color_t PV_MID = {60, 70, 90};

typedef struct {
    char path[96];              // the file the columns are of ("" none)
    uint32_t fsize;
    int ready;                  // the columns are there
    int16_t mins[PV_COLS], maxs[PV_COLS];
    int peak;                   // the largest magnitude, for the scale
    int pos;                    // where the playhead is drawn (-1 none)
    char macro[24];             // the Macro Osc's model when the voice plays it ("" a sample)
} pv_t;

static pv_t pv[2] = {{.pos = -1}, {.pos = -1}};
static SemaphoreHandle_t pv_lock;
static TaskHandle_t pv_task_h;
static QueueHandle_t pv_ui_queue;
static const char *TAG = "PLAYVIEW";

// ---- the background task

static void pv_post(int vid)
{
    ui_ev_ts_t ev = {.event = EV_WAVE_READY, .event_data = (void *)(intptr_t)vid};
    if (pv_ui_queue) xQueueSend(pv_ui_queue, &ev, 0);
}

// the columns of path (fsize bytes) into mins/maxs; 0 on success
static int pv_columns(const char *path, uint32_t fsize, int16_t *mins, int16_t *maxs)
{
    size_t n = strlen(path);
    if (n < 5 || n >= 96 || strcasecmp(path + n - 4, ".RAW") != 0) return -1;
    char pks[96];
    snprintf(pks, sizeof(pks), "%.*s.PKS", (int)(n - 4), path);
    uint32_t frames = fsize / 4;
    wave_peaks_t p;
    if (wave_peaks_load_path(pks, &p) != 0 || p.frames != frames) {
        wave_peaks_free(&p);
        ESP_LOGI(TAG, "Making the peaks of %s", path);
        if (wave_peaks_build_path(path, pks, NULL) != 0 || wave_peaks_load_path(pks, &p) != 0) return -1;
    }
    int r = wave_columns_path(path, &p, 0, frames, PV_COLS, mins, maxs);
    wave_peaks_free(&p);
    return r;
}

static void pv_task(void *arg)
{
    static int16_t mins[PV_COLS], maxs[PV_COLS];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));     // asked, or once a second: a slot changed
        for (int vid = 0; vid < 2; vid++) {
            char path[96];
            uint32_t fsize = 0;
            if (audioVoiceFile(vid, path, sizeof(path), &fsize) != 0 || fsize < 4) path[0] = '\0';
            xSemaphoreTake(pv_lock, portMAX_DELAY);
            int same = strcmp(path, pv[vid].path) == 0 && fsize == pv[vid].fsize;
            xSemaphoreGive(pv_lock);
            if (same) continue;
            int ok = path[0] && pv_columns(path, fsize, mins, maxs) == 0;
            int peak = 1024;            // a quiet sound is drawn larger, noise not to full height
            for (int c = 0; ok && c < PV_COLS; c++) {
                if (mins[c] > maxs[c]) continue;
                if (-mins[c] > peak) peak = -mins[c];
                if (maxs[c] > peak) peak = maxs[c];
            }
            xSemaphoreTake(pv_lock, portMAX_DELAY);
            snprintf(pv[vid].path, sizeof(pv[vid].path), "%s", path);
            pv[vid].fsize = fsize;
            pv[vid].ready = ok;
            pv[vid].peak = peak;
            if (ok) {
                memcpy(pv[vid].mins, mins, sizeof(mins));
                memcpy(pv[vid].maxs, maxs, sizeof(maxs));
            }
            xSemaphoreGive(pv_lock);
            pv_post(vid);
        }
    }
}

void playViewInit(QueueHandle_t ui_queue)
{
    pv_ui_queue = ui_queue;
    pv_lock = xSemaphoreCreateMutex();
    // below the UI (11) and the voices' readers (22): it reads a whole RAW once per sound
    xTaskCreatePinnedToCore(pv_task, "playview", 4096, NULL, 3, &pv_task_h, 0);
}

void playViewRefresh(void)
{
    if (pv_task_h) xTaskNotifyGive(pv_task_h);
}

int playViewReady(int vid)
{
    return vid >= 0 && vid < 2 && pv[vid].ready;
}

// ---- drawing (UI task)

// the panel's columns are built in strips of PV_STRIP (background, centre line, waveform,
// playhead) and each strip sent once: every pixel goes out once (it was filled, then each
// column's background drawn again, then its waveform)
#define PV_STRIP 8
static color_t pv_strip[PV_STRIP * PV_H];   // internal RAM: the SPI driver sends it by DMA

// column c of voice vid into the strip's column sc, w columns wide (pv_lock held)
static void pv_build_column(int vid, int c, color_t *strip, int sc, int w)
{
    int top = PV_H, bot = -1;                       // the waveform's rows (none)
    const int mid = PV_H / 2, half = PV_H / 2 - 2;
    color_t line = PV_BG;
    if (c == pv[vid].pos) {                         // the playhead: the whole column
        top = 0;
        bot = PV_H - 1;
        line = TFT_WHITE;
    } else if (pv[vid].ready && pv[vid].mins[c] <= pv[vid].maxs[c]) {
        top = mid - pv[vid].maxs[c] * half / pv[vid].peak;
        bot = mid - pv[vid].mins[c] * half / pv[vid].peak;
        if (top < 0) top = 0;
        if (bot > PV_H - 1) bot = PV_H - 1;
        line = PV_WAVE;
    }
    for (int r = 0; r < PV_H; r++) {
        color_t px = PV_BG;
        if (r >= top && r <= bot) px = line;
        else if (r == mid) px = PV_MID;
        strip[r * w + sc] = px;
    }
}

// columns c0 .. c0+n-1 of voice vid to the panel (pv_lock held)
static void pv_send_columns(int vid, int c0, int n)
{
    for (int c = c0; c < c0 + n; c += PV_STRIP) {
        const int w = c + PV_STRIP <= c0 + n ? PV_STRIP : c0 + n - c;
        for (int i = 0; i < w; i++) pv_build_column(vid, c + i, pv_strip, i, w);
        display_blit(PV_X + c, pv_y[vid], PV_X + c + w - 1, pv_y[vid] + PV_H - 1, pv_strip);
    }
}

void playViewSetMacro(int vid, const char *model)
{
    if (vid < 0 || vid > 1 || !pv_lock) return;
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    snprintf(pv[vid].macro, sizeof(pv[vid].macro), "%s", model ? model : "");
    xSemaphoreGive(pv_lock);
}

const char *playViewMacro(int vid)
{
    return vid >= 0 && vid < 2 ? pv[vid].macro : "";
}

void playViewDraw(int vid)
{
    if (vid < 0 || vid > 1 || !pv_lock) return;
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    if (pv[vid].macro[0]) {     // the Macro Osc: its model's name in the panel, no waveform
        TFT_saveClipWin();      // the library draws relative to the clip window
        TFT_resetclipwin();
        TFT_fillRect(PV_X, pv_y[vid], PV_COLS, PV_H, PV_BG);
        color_t fg = _fg, bg = _bg;
        _fg = PV_WAVE;
        _bg = PV_BG;
        TFT_print(pv[vid].macro, PV_X + (PV_COLS - TFT_getStringWidth(pv[vid].macro)) / 2,
                  pv_y[vid] + (PV_H - TFT_getfontheight()) / 2);
        _fg = fg;
        _bg = bg;
        TFT_restoreClipWin();
        xSemaphoreGive(pv_lock);
        return;
    }
    pv_send_columns(vid, 0, PV_COLS);
    xSemaphoreGive(pv_lock);
}

void playViewPlayhead(int vid, int pos)
{
    if (vid < 0 || vid > 1 || !pv_lock) return;
    if (pos >= PV_COLS) pos = PV_COLS - 1;
    if (pos >= 0 && pos == pv[vid].pos) return;           // unchanged: nothing to draw
    if (pv[vid].macro[0]) return;                          // the Macro Osc: no playhead
    if (pos < 0) pos = pv[vid].pos < 0 ? 0 : pv[vid].pos;   // -1: draw it where it was
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    const int old = pv[vid].pos;
    pv[vid].pos = pos;
    if (old >= 0 && old != pos) pv_send_columns(vid, old, 1);     // its column without it
    pv_send_columns(vid, pos, 1);
    xSemaphoreGive(pv_lock);
}

int playViewLabelY(int vid)
{
    return pv_y[vid] - 18;
}
