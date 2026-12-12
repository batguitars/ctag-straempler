/*
 * Simulator: replaces the TFT library's tftspi.c. The library's drawing code (tft.c, fonts)
 * is compiled unchanged and calls these low-level functions with screen coordinates; they
 * write into a framebuffer, the panel, which the SDL window shows (sim/src/main.c). As on
 * the module, the library's calls pass through components/display first (linker --wrap),
 * which keeps a copy and holds the menus off the panel while the screensaver shows.
 */
#include <string.h>
#include "tftspi.h"
#include "tft_sim.h"
#include <stdatomic.h>

/* globals the TFT library expects from tftspi.c */
uint8_t gray_scale = 0;
uint32_t max_rdclock = 8000000;
int _width = DEFAULT_TFT_DISPLAY_WIDTH;
int _height = DEFAULT_TFT_DISPLAY_HEIGHT;
uint8_t tft_disp_type = DEFAULT_DISP_TYPE;
spi_lobo_device_handle_t disp_spi = NULL;
spi_lobo_device_handle_t ts_spi = NULL;

static color_t fb[SIM_FB_MAX * SIM_FB_MAX];
static atomic_uint fb_generation;

static inline void put(int x, int y, color_t c)
{
    if (x < 0 || y < 0 || x >= _width || y >= _height) return;
    fb[y * SIM_FB_MAX + x] = c;
}

/* writes len pixels into the window (x1,y1)-(x2,y2), row by row like the panel's GRAM */
static void window_fill(int x1, int y1, int x2, int y2, uint32_t len, const color_t *buf, color_t rep)
{
    int x = x1, y = y1;
    for (uint32_t i = 0; i < len; i++) {
        put(x, y, buf ? buf[i] : rep);
        if (++x > x2) {
            x = x1;
            if (++y > y2) y = y1;
        }
    }
    atomic_fetch_add(&fb_generation, 1);
}

void drawPixel(int16_t x, int16_t y, color_t color, uint8_t sel)
{
    (void)sel;
    put(x, y, color);
    atomic_fetch_add(&fb_generation, 1);
}

void send_data(int x1, int y1, int x2, int y2, uint32_t len, color_t *buf)
{
    window_fill(x1, y1, x2, y2, len, buf, (color_t){0, 0, 0});
}

void TFT_pushColorRep(int x1, int y1, int x2, int y2, color_t data, uint32_t len)
{
    window_fill(x1, y1, x2, y2, len, NULL, data);
}

static color_t panel_get(int x, int y)
{
    if (x < 0 || y < 0 || x >= _width || y >= _height) return (color_t){0, 0, 0};
    return fb[y * SIM_FB_MAX + x];
}

int read_data(int x1, int y1, int x2, int y2, int len, uint8_t *buf, uint8_t set_sp)
{
    (void)set_sp;
    /* buf[0] is the dummy byte the panel sends first, then color_t values */
    memset(buf, 0, (size_t)len * sizeof(color_t) + 1);
    int x = x1, y = y1;
    for (int i = 0; i < len; i++) {
        color_t c = panel_get(x, y);
        memcpy(buf + 1 + i * sizeof(color_t), &c, sizeof(color_t));
        if (++x > x2) { x = x1; if (++y > y2) y = y1; }
    }
    return 0;
}

color_t readPixel(int16_t x, int16_t y) { return panel_get(x, y); }

void _tft_setRotation(uint8_t rot)
{
    /* the panel rotates in hardware; here only the logical size changes */
    int landscape = rot & 1;
    if ((landscape && _width < _height) || (!landscape && _width > _height)) {
        int t = _width;
        _width = _height;
        _height = t;
    }
}

void TFT_PinsInit(void) {}

void TFT_display_init(void)
{
    _tft_setRotation(PORTRAIT);
    TFT_pushColorRep(0, 0, _width - 1, _height - 1, (color_t){0, 0, 0}, (uint32_t)(_height * _width));
}

uint32_t find_rd_speed(void) { return 8000000; }
esp_err_t disp_select(void) { return ESP_OK; }
esp_err_t disp_deselect(void) { return ESP_OK; }
esp_err_t wait_trans_finish(uint8_t free_line) { (void)free_line; return ESP_OK; }
void disp_spi_transfer_cmd(int8_t cmd) { (void)cmd; }
void disp_spi_transfer_cmd_data(int8_t cmd, uint8_t *data, uint32_t len) { (void)cmd; (void)data; (void)len; }
int touch_get_data(uint8_t type) { (void)type; return 0; }
void stmpe610_Init(void) {}
int stmpe610_get_touch(uint16_t *x, uint16_t *y, uint16_t *z) { (void)x; (void)y; (void)z; return 0; }
uint32_t stmpe610_getID(void) { return 0; }

/* the SPI bus driver, as used by ui.c's configDisplay() */
esp_err_t spi_lobo_bus_add_device(spi_lobo_host_device_t host, spi_lobo_bus_config_t *bus,
                                  spi_lobo_device_interface_config_t *dev, spi_lobo_device_handle_t *handle)
{
    (void)host; (void)bus; (void)dev;
    static int dummy;
    *handle = (spi_lobo_device_handle_t)&dummy;
    return ESP_OK;
}
esp_err_t spi_lobo_device_select(spi_lobo_device_handle_t h, int force) { (void)h; (void)force; return ESP_OK; }
esp_err_t spi_lobo_device_deselect(spi_lobo_device_handle_t h) { (void)h; return ESP_OK; }
static uint32_t spi_speed = 8000000;
uint32_t spi_lobo_get_speed(spi_lobo_device_handle_t h) { (void)h; return spi_speed; }
uint32_t spi_lobo_set_speed(spi_lobo_device_handle_t h, uint32_t speed) { (void)h; spi_speed = speed; return speed; }
bool spi_lobo_uses_native_pins(spi_lobo_device_handle_t h) { (void)h; return true; }

/* ---- for the window and screenshots ---- */

unsigned sim_display_generation(void) { return atomic_load(&fb_generation); }

void sim_display_size(int *w, int *h)
{
    *w = _width;
    *h = _height;
}

void sim_display_copy_rgb(uint8_t *out, int w, int h)
{
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            color_t c = panel_get(x, y);
            uint8_t *p = out + (y * w + x) * 3;
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
        }
    }
}
