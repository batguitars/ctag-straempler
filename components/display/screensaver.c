/*
 * Screensaver: after some minutes without encoder activity the screen goes black and shows
 * only the time, small and grey, at a new place every 30 seconds. The backlight cannot be
 * switched on this module. The menus go on working (and drawing, into the copy of the
 * screen only, see display.c); turning or pressing the encoder brings the screen back as
 * the menus left it, and that first action is not passed on to the menus.
 */
#include <stdio.h>
#include <time.h>
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "tft.h"
#include "ui_events.h"
#include "display.h"

static const char *TAG = "SCREENSAVER";

#define MOVE_EVERY_S 30
#define WAKE_GRACE_US (400 * 1000)   /* encoder turns right after waking up are ignored */

static int timeout_min = 0;
static int64_t last_activity_us;
static bool active;
static int64_t woke_at_us = -WAKE_GRACE_US;
static bool swallow_button_up;
static int64_t drawn_at_us;
static uint32_t rnd = 12345;

void screensaverSetTimeout(int minutes)
{
    timeout_min = minutes < 0 ? 0 : minutes;
    last_activity_us = esp_timer_get_time();
}

int screensaverTimeout(void) { return timeout_min; }
bool screensaverActive(void) { return active; }

static uint32_t next_random(void)
{
    rnd = rnd * 1664525u + 1013904223u;
    return rnd >> 8;
}

/* draws on the panel only, leaving the TFT library's state as it was */
static void draw(void)
{
    Font saved_font = cfont;
    color_t saved_fg = _fg, saved_bg = _bg;
    dispWin_t saved_win = dispWin;
    uint8_t saved_transparent = font_transparent, saved_wrap = text_wrap;
    uint16_t saved_rotate = font_rotate;
    int saved_x = TFT_X, saved_y = TFT_Y;

    display_direct_begin();
    TFT_resetclipwin();
    TFT_fillScreen(TFT_BLACK);
    char buf[8];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(buf, sizeof(buf), "%H:%M", &tm);
    TFT_setFont(DEJAVU24_FONT, NULL);
    font_transparent = 1;
    text_wrap = 0;
    font_rotate = 0;
    _fg = TFT_DARKGREY;
    int w = _width - TFT_getStringWidth(buf) - 8, h = _height - TFT_getfontheight() - 8;
    int x = 4 + (int)(next_random() % (uint32_t)(w > 1 ? w : 1));
    int y = 4 + (int)(next_random() % (uint32_t)(h > 1 ? h : 1));
    TFT_print(buf, x, y);
    display_direct_end();

    cfont = saved_font;
    _fg = saved_fg;
    _bg = saved_bg;
    dispWin = saved_win;
    font_transparent = saved_transparent;
    text_wrap = saved_wrap;
    font_rotate = saved_rotate;
    TFT_X = saved_x;
    TFT_Y = saved_y;
    drawn_at_us = esp_timer_get_time();
}

void screensaverStart(void)
{
    if (active) return;
    ESP_LOGI(TAG, "On (%d min without input)", timeout_min);
    rnd ^= (uint32_t)esp_timer_get_time();
    active = true;
    display_hold(true);
    draw();
}

static void wake(void)
{
    ESP_LOGI(TAG, "Off");
    active = false;
    display_hold(false);
    display_restore();
}

void screensaverStop(void)
{
    last_activity_us = esp_timer_get_time();
    if (active) wake();   /* no grace time and nothing swallowed: the next input counts */
}

void screensaverActivity(void) { last_activity_us = esp_timer_get_time(); }

void screensaverTick(void)
{
    int64_t now = esp_timer_get_time();
    if (active) {
        if (now - drawn_at_us >= MOVE_EVERY_S * 1000000LL) draw();
    } else if (timeout_min > 0 && now - last_activity_us >= timeout_min * 60 * 1000000LL) {
        screensaverStart();
    }
}

bool screensaverInput(int ui_event)
{
    int64_t now = esp_timer_get_time();
    last_activity_us = now;
    if (active) {
        wake();
        woke_at_us = now;
        /* a press that wakes it up must not reach the menus when released either */
        swallow_button_up = ui_event == EV_ENC1_BT_DWN;
        return true;
    }
    if (ui_event == EV_ENC1_BT_UP && swallow_button_up) {
        swallow_button_up = false;
        return true;
    }
    if ((ui_event == EV_ENC1_FWD || ui_event == EV_ENC1_BWD) && now - woke_at_us < WAKE_GRACE_US)
        return true;
    return false;
}
