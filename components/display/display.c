/*
 * The display: a copy of what the menus draw, and holding it off the panel while the
 * screensaver shows. See display.h.
 */
#include <string.h>
#include <stdatomic.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "tftspi.h"
#include "display.h"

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
    if (direct || !held) __real_drawPixel(x, y, color, sel);
    if (!direct) copy_pixel(x, y, color);
}

void __wrap_send_data(int x1, int y1, int x2, int y2, uint32_t len, color_t *buf)
{
    if (direct || !held) __real_send_data(x1, y1, x2, y2, len, buf);
    if (!direct) copy_window(x1, y1, x2, y2, len, buf, (color_t){ 0, 0, 0 });
}

void __wrap_TFT_pushColorRep(int x1, int y1, int x2, int y2, color_t color, uint32_t len)
{
    if (direct || !held) __real_TFT_pushColorRep(x1, y1, x2, y2, color, len);
    if (!direct) copy_window(x1, y1, x2, y2, len, NULL, color);
}

/* ------------------------------------------------------------------ holding and restoring */

void display_hold(bool hold) { held = hold; }
bool display_held(void) { return held; }
void display_direct_begin(void) { direct = true; }
void display_direct_end(void) { direct = false; }

void display_restore(void)
{
    if (!fb_ready()) return;
    /* row by row through internal RAM: the SPI driver sends by DMA, which cannot read PSRAM */
    static color_t row[DISPLAY_FB_MAX];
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
