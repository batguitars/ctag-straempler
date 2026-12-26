// menu_playview.c: the play screen's waveforms (the main menu). Each voice's sound is drawn
// across its panel and the playhead moves over it. The columns come from the sound's peak
// file (/USR/<name>.PKS, or /RAW/<id>.PKS for a Freesound sound: wave.h), which a background
// task makes once from the RAW when it is missing or does not match the RAW's length. The
// task works out the columns; the UI task draws them (the TFT library is not thread-safe),
// told by EV_WAVE_READY.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "tft.h"
#include "audio.h"
#include "wave.h"
#include "ui_events.h"
#include "esp_timer.h"
#include "menu_playview.h"
#include "scope_share.h"
#include "display.h"
#include "cJSON.h"
#include "fileio.h"

#define PV_X 10
#define PV_COLS PLAYVIEW_COLS             // as the playhead's positions (audio.c: position_on_bar, 0-300)
#define PV_H PLAYVIEW_H
#define SCOPE_FULL_EVERY 10     // the live waveform: every 10th frame (2 s) all columns
static const int pv_y[2] = {46, 148};

static const color_t PV_BG = {32, 32, 48};
static const color_t PV_WAVE = {90, 150, 210};
static const color_t PV_MID = {60, 70, 90};

typedef struct {
    char path[96];              // the file the columns are of ("" none)
    uint32_t fsize;
    char name[PLAYVIEW_NAME_SZ];    // the sound's, for the screen
    int ready;                  // the columns are there
    int16_t mins[PV_COLS], maxs[PV_COLS];
    int peak;                   // the largest magnitude, for the scale
    int pos;                    // where the playhead is drawn (-1 none)
    char macro[24];             // the Macro Osc's model when the voice plays it ("" a sample)
    int16_t smin[PV_COLS], smax[PV_COLS];   // the Macro Osc's live waveform (UI task)
    int scope;                  // the live waveform is there (0: the flat line)
    unsigned scope_frames;      // frames drawn (the test harness)
} pv_t;

// in PSRAM: the internal RAM is short (the screen's code only; pos set to -1 in playViewInit)
EXT_RAM_BSS_ATTR static pv_t pv[2];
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

// the name to show for the voice's file: /USR/<name>.RAW its own; /RAW/<id>.RAW, a Freesound
// sound, its title from /POOL/<id>.JSN without the ending (the id when there is none)
static void pv_sound_name(const char *path, char *name, size_t size)
{
    name[0] = '\0';
    const char *base = strrchr(path, '/');
    if (!base || !base[1]) return;
    char id[PLAYVIEW_NAME_SZ];
    snprintf(id, sizeof(id), "%s", base + 1);
    char *dot = strrchr(id, '.');
    if (dot) *dot = '\0';
    snprintf(name, size, "%s", id);
    if (strncasecmp(path, "/RAW/", 5) != 0) return;
    char jsn[96];
    snprintf(jsn, sizeof(jsn), "/sdcard/POOL/%s.JSN", id);
    cJSON *info = readJSONFileAsCJSON(jsn);
    const cJSON *title = cJSON_GetObjectItemCaseSensitive(info, "name");
    if (cJSON_IsString(title) && title->valuestring[0]) {
        size_t n = 0;
        for (const char *p = title->valuestring; *p && n + 1 < size; p++) {     // the font is ASCII
            const unsigned char c = (unsigned char)*p;
            if ((c & 0xc0) == 0x80) continue;                       // the rest of a UTF-8 character
            name[n++] = c >= 0x20 && c < 0x7f ? (char)c : '?';
        }
        name[n] = '\0';
        static const char *const ends[] = {".wav", ".mp3", ".aif", ".aiff", ".flac", ".ogg", ".m4a"};
        for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
            const size_t l = strlen(ends[i]);
            if (n > l && strcasecmp(name + n - l, ends[i]) == 0) { name[n - l] = '\0'; break; }
        }
    }
    cJSON_Delete(info);
}

static void pv_task(void *arg)
{
    EXT_RAM_BSS_ATTR static int16_t mins[PV_COLS], maxs[PV_COLS];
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
            char name[PLAYVIEW_NAME_SZ];
            pv_sound_name(path, name, sizeof(name));
            xSemaphoreTake(pv_lock, portMAX_DELAY);
            memcpy(pv[vid].name, name, sizeof(name));   // shown with the waveform, below
            xSemaphoreGive(pv_lock);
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
    pv[0].pos = pv[1].pos = -1;
    pv_lock = xSemaphoreCreateMutex();
    // below the UI (11) and the voices' readers (22): it reads a whole RAW once per sound
    xTaskCreatePinnedToCore(pv_task, "playview", 3584, NULL, 3, &pv_task_h, 0);
}

void playViewRefresh(void)
{
    if (pv_task_h) xTaskNotifyGive(pv_task_h);
}

void playViewName(int vid, char *name, size_t size)
{
    name[0] = '\0';
    if (vid < 0 || vid > 1 || !pv_lock) return;
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    snprintf(name, size, "%s", pv[vid].name);
    xSemaphoreGive(pv_lock);
}

void playViewNameNow(int vid, char *name, size_t size)
{
    char path[96];
    uint32_t fsize;
    name[0] = '\0';
    if (vid < 0 || vid > 1 || !pv_lock || audioVoiceFile(vid, path, sizeof(path), &fsize) != 0 || fsize < 4) return;
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    const bool known = strcmp(path, pv[vid].path) == 0;
    if (known) snprintf(name, size, "%s", pv[vid].name);
    xSemaphoreGive(pv_lock);
    if (!known) pv_sound_name(path, name, size);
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
#if defined(__XTENSA__) && TFT_COLOR_BITS != 16
#error "24 bit pixels go to the panel by DMA from here: pv_strip, display.c's row, menutft.c's strip in internal RAM"
#endif
EXT_RAM_BSS_ATTR static color_t pv_strip[PV_STRIP * PV_H];   // (the library converts it into DMA buffers of its own)

// the rows a Macro Osc voice's live waveform covers in column c (none: top PV_H, bot -1)
static void pv_scope_rows(int vid, int c, int *top, int *bot)
{
    const int mid = PV_H / 2, half = PV_H / 2 - 2;
    if (!pv[vid].scope) { *top = PV_H; *bot = -1; return; }
    *top = mid - pv[vid].smax[c] * half / 32768;
    *bot = mid - pv[vid].smin[c] * half / 32768;
    if (*top < 0) *top = 0;
    if (*bot > PV_H - 1) *bot = PV_H - 1;
}

// Voice > Source with a sample: the same waveform with these over it, not the playhead
static int marks[PLAYVIEW_MARKS] = {-1, -1, -1};    // their columns (-1 none)

// in Slice mode: the slices' starts and the last one's end, as columns
static struct { int16_t at[AUDIO_SLICE_MARKS]; int n, lit; uint32_t gen; } sl;
static const color_t PV_LIT_BG = {0, 72, 88}, PV_LIT = {255, 255, 255}, PV_OUT = {64, 72, 88};

typedef enum { PV_PANEL, PV_MARKS, PV_SLICES } pv_view_t;   // the play screen; Source; Source in Slice mode

// column c of the slices' view: the waveform's colour and the background's; its marker's, if there is one
static bool pv_slice_column(int c, color_t *wave, color_t *bg, color_t *mark)
{
    const bool lit = sl.lit >= 0 && sl.lit < sl.n && c >= sl.at[sl.lit] && c <= sl.at[sl.lit + 1];
    *wave = lit ? PV_LIT : sl.n > 0 && (c < sl.at[0] || c > sl.at[sl.n]) ? PV_OUT : PV_WAVE;
    *bg = lit ? PV_LIT_BG : PV_BG;
    for (int k = 0; k <= sl.n && sl.n > 0; k++) {
        if (c != sl.at[k]) continue;
        *mark = k == 0 ? TFT_GREEN : k == sl.n ? TFT_RED : TFT_CYAN;
        return true;
    }
    return false;
}

// column c of voice vid into the strip's column sc, w columns wide (pv_lock held)
static void pv_build_column(int vid, int c, color_t *strip, int sc, int w, pv_view_t view)
{
    const bool marked = view != PV_PANEL;
    int top = PV_H, bot = -1;                       // the waveform's rows (none)
    const int mid = PV_H / 2, half = PV_H / 2 - 2;
    color_t line = PV_BG, bg = PV_BG, wave = PV_WAVE, mark = PV_BG;
    const bool slice = view == PV_SLICES && pv_slice_column(c, &wave, &bg, &mark);
    if (view == PV_MARKS && (c == marks[0] || c == marks[1] || c == marks[2])) {
        top = 0;
        bot = PV_H - 1;
        line = c == marks[0] ? TFT_GREEN : TFT_RED;
    } else if (!marked && pv[vid].macro[0]) {       // the Macro Osc: its live waveform, full scale
        pv_scope_rows(vid, c, &top, &bot);
        if (bot >= 0) line = PV_WAVE;
    } else if (!marked && c == pv[vid].pos) {                  // the playhead: the whole column
        top = 0;
        bot = PV_H - 1;
        line = TFT_WHITE;
    } else if (pv[vid].ready && pv[vid].mins[c] <= pv[vid].maxs[c]) {
        top = mid - pv[vid].maxs[c] * half / pv[vid].peak;
        bot = mid - pv[vid].mins[c] * half / pv[vid].peak;
        if (top < 0) top = 0;
        if (bot > PV_H - 1) bot = PV_H - 1;
        line = wave;
    }
    const bool dashed = slice && c != sl.at[0] && c != sl.at[sl.n];     // (as in Rec > Edit)
    for (int r = 0; r < PV_H; r++) {
        color_t px = bg;
        if (slice && !(dashed && (r & 3) == 3)) px = mark;
        else if (r >= top && r <= bot) px = line;
        else if (r == mid) px = PV_MID;
        strip[r * w + sc] = px;
    }
}

// columns c0 .. c0+n-1 of voice vid to its panel, or with the marks to y (pv_lock held)
static void pv_send_columns_to(int vid, int c0, int n, int y, pv_view_t view)
{
    for (int c = c0; c < c0 + n; c += PV_STRIP) {
        const int w = c + PV_STRIP <= c0 + n ? PV_STRIP : c0 + n - c;
        for (int i = 0; i < w; i++) pv_build_column(vid, c + i, pv_strip, i, w, view);
        display_blit(PV_X + c, y, PV_X + c + w - 1, y + PV_H - 1, pv_strip);
    }
}
static void pv_send_columns(int vid, int c0, int n) { pv_send_columns_to(vid, c0, n, pv_y[vid], PV_PANEL); }

void playViewMarks(int vid, int y, const int at[PLAYVIEW_MARKS], bool all)
{
    if (vid < 0 || vid > 1 || !pv_lock) return;
    int was[PLAYVIEW_MARKS];
    memcpy(was, marks, sizeof(was));
    memcpy(marks, at, sizeof(marks));
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    if (all) pv_send_columns_to(vid, 0, PV_COLS, y, PV_MARKS);
    for (int i = 0; i < PLAYVIEW_MARKS && !all; i++) {
        if (was[i] == at[i]) continue;
        if (was[i] >= 0) pv_send_columns_to(vid, was[i], 1, y, PV_MARKS);
        if (at[i] >= 0) pv_send_columns_to(vid, at[i], 1, y, PV_MARKS);
    }
    xSemaphoreGive(pv_lock);
}

bool playViewSlices(int vid, int y, bool all, int *count, int *lit)
{
    if (vid < 0 || vid > 1 || !pv_lock) return false;
    uint32_t at[AUDIO_SLICE_MARKS], gen;
    const int n = audioSliceMarks(vid, at, &gen);
    const int was = sl.lit;
    *count = n;
    *lit = sl.lit = audioGetSlice(vid, NULL);
    if (gen != sl.gen || n != sl.n) all = true;
    if (!all && sl.lit == was) return false;
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    if (all) {
        sl.gen = gen;
        sl.n = n;
        const uint32_t frames = pv[vid].fsize / 4;
        for (int k = 0; k <= n && n > 0; k++) {
            const int c = frames ? (int)((uint64_t)at[k] * (PV_COLS - 1) / frames) : 0;
            sl.at[k] = (int16_t)(c < PV_COLS ? c : PV_COLS - 1);
        }
        pv_send_columns_to(vid, 0, PV_COLS, y, PV_SLICES);
    } else {
        for (int i = 0; i < 2; i++) {
            const int k = i ? sl.lit : was;
            if (k >= 0 && k < n) pv_send_columns_to(vid, sl.at[k], sl.at[k + 1] - sl.at[k] + 1, y, PV_SLICES);
        }
    }
    xSemaphoreGive(pv_lock);
    return true;
}

void playViewSetMacro(int vid, const char *model)
{
    if (vid < 0 || vid > 1 || !pv_lock) return;
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    if (!model || strcmp(model, pv[vid].macro) != 0) pv[vid].scope = 0;     // flat until it sounds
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
    pv_send_columns(vid, 0, PV_COLS);       // (the Macro Osc: its live waveform)
    xSemaphoreGive(pv_lock);
}

// the Macro Osc's live waveform: eight of the note's cycles from a rising zero crossing (so
// it stands still), at most three quarters of the capture (about 70 ms: the rest leaves room
// to find the crossing); flat while the voice is silent
void playViewScope(int vid, int on_screen)
{
    static int16_t *s;      // the capture's copy (8 KB, in PSRAM: only the screen reads it)
    if (vid < 0 || vid > 1 || !pv_lock) return;
    if (!s) s = heap_caps_malloc(AUDIO_SCOPE_LEN * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!s) s = malloc(AUDIO_SCOPE_LEN * sizeof(int16_t));
    if (!s) return;
    float period = 0.0f;
    static scope_share_t share;
    const int64_t from = esp_timer_get_time();
    audioScopeDone(vid);
    if (!on_screen) return;
    const int draw = scope_share_next(&share, vid, from);
    if (draw != vid) audioScopeFlat(vid, true);
    if (draw >= 0) audioScopeFlat(draw, false);
    if (draw < 0 || !pv[draw].macro[0]) return;
    vid = draw;
    const int on = audioScopeRead(vid, s, AUDIO_SCOPE_LEN, &period);
    int win = period > 0.0f ? (int)(8.0f * period + 0.5f) : 2048;
    if (win < PV_COLS) win = PV_COLS;                  // very high notes: some cycles more
    if (win > AUDIO_SCOPE_LEN * 3 / 4) win = AUDIO_SCOPE_LEN * 3 / 4;
    int start = AUDIO_SCOPE_LEN - win;                  // the newest window
    // look back at most one cycle for the crossing, within what the window leaves
    int span = period > 1.0f ? (int)period + 1 : AUDIO_SCOPE_LEN - win;
    if (span > AUDIO_SCOPE_LEN - win - 1) span = AUDIO_SCOPE_LEN - win - 1;
    for (int i = AUDIO_SCOPE_LEN - win - 1; i > 0 && i >= AUDIO_SCOPE_LEN - win - span; i--) {
        if (s[i - 1] < 0 && s[i] >= 0) { start = i; break; }   // the newest rising crossing
    }
    // only the columns whose rows change are sent (a steady note, held still by the
    // crossing, changes few); every SCOPE_FULL_EVERY frames all of them, in case something
    // drew over the panel (the screen's time on core 0: the whole panel twice is about 30
    // ms, and core 0 also renders the Macro Osc)
    EXT_RAM_BSS_ATTR static int16_t old_top[PV_COLS], old_bot[PV_COLS];
    xSemaphoreTake(pv_lock, portMAX_DELAY);
    for (int c = 0; c < PV_COLS; c++) {
        int t, b;
        pv_scope_rows(vid, c, &t, &b);
        old_top[c] = (int16_t)t;
        old_bot[c] = (int16_t)b;
    }
    pv[vid].scope = on;
    for (int c = 0; c < PV_COLS; c++) {
        int a = start + c * win / PV_COLS, b = start + (c + 1) * win / PV_COLS;
        if (b <= a) b = a + 1;
        int16_t lo = s[a], hi = s[a];
        for (int i = a + 1; i < b && i < AUDIO_SCOPE_LEN; i++) {
            if (s[i] < lo) lo = s[i];
            if (s[i] > hi) hi = s[i];
        }
        // joined to the next column's first sample: a steep edge drawn as a line, not dots
        if (b < AUDIO_SCOPE_LEN) {
            if (s[b] < lo) lo = s[b];
            if (s[b] > hi) hi = s[b];
        }
        pv[vid].smin[c] = lo;
        pv[vid].smax[c] = hi;
    }
    const int full = pv[vid].scope_frames++ % SCOPE_FULL_EVERY == 0;
    int run = -1;                       // the first column of a run to send
    for (int c = 0; c <= PV_COLS; c++) {
        int changed = 0;
        if (c < PV_COLS) {
            int t, b;
            pv_scope_rows(vid, c, &t, &b);
            changed = full || t != old_top[c] || b != old_bot[c];
        }
        if (changed && run < 0) run = c;
        // a run ends at an unchanged column (a gap of one column is not worth a new window)
        if (!changed && run >= 0) {
            int end = c;
            if (c + 1 < PV_COLS) {
                int t, b;
                pv_scope_rows(vid, c + 1, &t, &b);
                if (t != old_top[c + 1] || b != old_bot[c + 1]) continue;   // bridge the gap
            }
            pv_send_columns(vid, run, end - run);
            run = -1;
        }
    }
    xSemaphoreGive(pv_lock);
    scope_share_drawn(&share, vid, from, esp_timer_get_time());
}

bool playViewScopeShown(int vid)
{
    return vid >= 0 && vid < 2 && pv[vid].macro[0] && pv[vid].scope;
}

unsigned playViewScopeFrames(int vid)
{
    return vid >= 0 && vid < 2 ? pv[vid].scope_frames : 0;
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
