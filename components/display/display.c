/*
 * The display: a copy of what the menus draw, and holding it off the panel while the
 * screensaver shows. See display.h.
 */
#include <string.h>
#include <stdatomic.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "tftspi.h"
#include "display.h"

/* test builds: the time drawing takes (display_stats). Cycle counts: cheap enough for
 * every pixel. */
#if CONFIG_STRAEMPLER_TEST_HARNESS && !defined(STRAEMPLER_SIM)
#include "esp_cpu.h"
#include "esp_private/esp_clk.h"
#define DS_STATS 1
static uint64_t ds_panel_cyc, ds_copy_cyc, ds_pixels;
static uint32_t ds_pixel_calls, ds_data_calls, ds_rep_calls;
#define DS_T() esp_cpu_get_cycle_count()
#define DS_ADD(acc, t0) ((acc) += (uint32_t)(esp_cpu_get_cycle_count() - (t0)))
#define DS_MHZ() (esp_clk_cpu_freq() / 1000000)
#elif defined(STRAEMPLER_SIM)
/* the simulator: the counts, no times */
#define DS_STATS 1
static uint64_t ds_panel_cyc, ds_copy_cyc, ds_pixels;
static uint32_t ds_pixel_calls, ds_data_calls, ds_rep_calls;
#define DS_T() 0u
#define DS_ADD(acc, t0) ((void)(t0))
#define DS_MHZ() 1
#else
#define DS_T() 0
#define DS_ADD(acc, t0) ((void)(t0))
#endif

#define STRIDE DISPLAY_FB_MAX

static color_t *fb;   /* the copy: 300 KB, in PSRAM on the module */
static atomic_uint generation;
static _Atomic int64_t last_write_us;
static atomic_bool held, direct;

/* ------------------------------------------------------------------ the copy */

static bool fb_ready(void)
{
    if (!fb) fb = heap_caps_calloc(DISPLAY_FB_MAX * DISPLAY_FB_MAX, sizeof(color_t), MALLOC_CAP_SPIRAM);
    return fb != NULL;
}

static inline void put(int x, int y, color_t c)
{
    if (x < 0 || y < 0 || x >= _width || y >= _height || x >= DISPLAY_FB_MAX || y >= DISPLAY_FB_MAX) return;
    fb[y * STRIDE + x] = c;
}

static void touched(void)
{
    atomic_fetch_add(&generation, 1);
    last_write_us = esp_timer_get_time();
}

static void copy_pixel(int x, int y, color_t c)
{
    if (!fb_ready()) return;
    put(x, y, c);
    touched();
}

/* like the panel's memory: row by row inside the window, wrapping at its end */
static void copy_window(int x1, int y1, int x2, int y2, uint32_t len, const color_t *buf, color_t rep)
{
    if (!fb_ready()) return;
    const int w = x2 - x1 + 1, h = y2 - y1 + 1;
    if (x1 >= 0 && y1 >= 0 && w > 0 && h > 0 && x2 < _width && y2 < _height
        && x2 < DISPLAY_FB_MAX && y2 < DISPLAY_FB_MAX && len == (uint32_t)w * h) {
        /* the usual case, the window exactly filled: whole rows (a fill: its first row
         * once, then copied) */
        color_t *row0 = fb + y1 * STRIDE + x1;
        if (buf) {
            for (int r = 0; r < h; r++) memcpy(row0 + r * STRIDE, buf + r * w, w * sizeof(color_t));
        } else {
            for (int i = 0; i < w; i++) row0[i] = rep;
            for (int r = 1; r < h; r++) memcpy(row0 + r * STRIDE, row0, w * sizeof(color_t));
        }
        touched();
        return;
    }
    int x = x1, y = y1;
    for (uint32_t i = 0; i < len; i++) {
        put(x, y, buf ? buf[i] : rep);
        if (++x > x2) {
            x = x1;
            if (++y > y2) y = y1;
        }
    }
    touched();
}

color_t display_fb_get(int x, int y)
{
    if (!fb || x < 0 || y < 0 || x >= _width || y >= _height || x >= DISPLAY_FB_MAX || y >= DISPLAY_FB_MAX)
        return (color_t){ 0, 0, 0 };
    return fb[y * STRIDE + x];
}

void display_fb_size(int *w, int *h)
{
    *w = _width < DISPLAY_FB_MAX ? _width : DISPLAY_FB_MAX;
    *h = _height < DISPLAY_FB_MAX ? _height : DISPLAY_FB_MAX;
}

unsigned display_fb_generation(void) { return atomic_load(&generation); }
int64_t display_fb_last_write_us(void) { return last_write_us; }

/* ------------------------------------------------------------------ the wrapped functions */

void __real_drawPixel(int16_t x, int16_t y, color_t color, uint8_t sel);
void __real_send_data(int x1, int y1, int x2, int y2, uint32_t len, color_t *buf);
void __real_TFT_pushColorRep(int x1, int y1, int x2, int y2, color_t color, uint32_t len);

/* the panel gets it unless held (the screensaver's own drawing always); the copy gets it
 * unless it is the screensaver's */
void __wrap_drawPixel(int16_t x, int16_t y, color_t color, uint8_t sel)
{
    uint32_t t0 = DS_T();
    if (direct || !held) __real_drawPixel(x, y, color, sel);
    uint32_t t1 = DS_T();
    if (!direct) copy_pixel(x, y, color);
#ifdef DS_STATS
    DS_ADD(ds_copy_cyc, t1);
    ds_panel_cyc += (uint32_t)(t1 - t0);
    ds_pixel_calls++;
    ds_pixels++;
#else
    (void)t0; (void)t1;
#endif
}

void __wrap_send_data(int x1, int y1, int x2, int y2, uint32_t len, color_t *buf)
{
    uint32_t t0 = DS_T();
    if (direct || !held) __real_send_data(x1, y1, x2, y2, len, buf);
    uint32_t t1 = DS_T();
    if (!direct) copy_window(x1, y1, x2, y2, len, buf, (color_t){ 0, 0, 0 });
#ifdef DS_STATS
    DS_ADD(ds_copy_cyc, t1);
    ds_panel_cyc += (uint32_t)(t1 - t0);
    ds_data_calls++;
    ds_pixels += len;
#else
    (void)t0; (void)t1;
#endif
}

void __wrap_TFT_pushColorRep(int x1, int y1, int x2, int y2, color_t color, uint32_t len)
{
    uint32_t t0 = DS_T();
    if (direct || !held) __real_TFT_pushColorRep(x1, y1, x2, y2, color, len);
    uint32_t t1 = DS_T();
    if (!direct) copy_window(x1, y1, x2, y2, len, NULL, color);
#ifdef DS_STATS
    DS_ADD(ds_copy_cyc, t1);
    ds_panel_cyc += (uint32_t)(t1 - t0);
    ds_rep_calls++;
    ds_pixels += len;
#else
    (void)t0; (void)t1;
#endif
}

void display_stats(display_stats_t *s, bool reset)
{
    memset(s, 0, sizeof(*s));
#ifdef DS_STATS
    const uint32_t mhz = DS_MHZ();
    s->panel_us = ds_panel_cyc / mhz;
    s->copy_us = ds_copy_cyc / mhz;
    s->pixel_calls = ds_pixel_calls;
    s->data_calls = ds_data_calls;
    s->rep_calls = ds_rep_calls;
    s->pixels = ds_pixels;
    if (reset) ds_panel_cyc = ds_copy_cyc = ds_pixels = ds_pixel_calls = ds_data_calls = ds_rep_calls = 0;
#else
    (void)reset;
#endif
}

/* ------------------------------------------------------------------ holding and restoring */

void display_hold(bool hold) { held = hold; }
bool display_held(void) { return held; }
void display_direct_begin(void) { direct = true; }
void display_direct_end(void) { direct = false; }

void display_blit(int x1, int y1, int x2, int y2, color_t *buf)
{
    if (disp_select() != ESP_OK) return;
    send_data(x1, y1, x2, y2, (uint32_t)(x2 - x1 + 1) * (y2 - y1 + 1), buf);    /* the wrapper */
    wait_trans_finish(1);       /* the DMA reads buf: finish before the caller refills it */
    disp_deselect();
}

void display_restore(void)
{
    if (!fb_ready()) return;
    /* row by row (in PSRAM: the TFT library converts to 16 bit pixels in DMA buffers of its own) */
    EXT_RAM_BSS_ATTR static color_t row[DISPLAY_FB_MAX];
    int w, h;
    display_fb_size(&w, &h);
    for (int y = 0; y < h; y++) {
        memcpy(row, fb + y * STRIDE, w * sizeof(color_t));
        if (disp_select() != ESP_OK) return;
        __real_send_data(0, y, w - 1, y, w, row);
        wait_trans_finish(1);   /* the DMA reads row: finish before it is refilled */
        disp_deselect();
    }
}
