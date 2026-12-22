/*
 * The display: a copy of what the menus draw, and the screensaver.
 *
 * All drawing of the TFT library passes through display.c (linker --wrap of its low-level
 * functions). Normally a pixel goes to the panel and into the copy. While the screensaver
 * shows, the menus' drawing goes only into the copy; on wake-up the copy is sent to the
 * panel, so the screen is exactly as the menus left it. The test harness's screenshots
 * are taken from the copy.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "tftspi.h"

#define DISPLAY_FB_MAX 320   /* the panel is 320 x 240, in either orientation */

/* ---- the copy (display.c) ---- */
color_t display_fb_get(int x, int y);
void display_fb_size(int *w, int *h);
unsigned display_fb_generation(void);     /* changes with every write to the copy */
int64_t display_fb_last_write_us(void);   /* esp_timer time of the last write to the copy */

/* held: the menus draw only into the copy */
void display_hold(bool hold);
bool display_held(void);
/* between begin and end, drawing goes only to the panel (the screensaver's own drawing) */
void display_direct_begin(void);
void display_direct_end(void);
/* sends the copy to the panel */
void display_restore(void);
/* the window x1..x2, y1..y2 from buf, row by row (the panel and the copy, as the library's
 * drawing): one transfer instead of many small fills. buf in internal RAM (DMA), the
 * window on the screen. */
void display_blit(int x1, int y1, int x2, int y2, color_t *buf);

/* test builds (and the simulator: zeros): where drawing's time goes, since the last reset.
 * Panel: the TFT library's sending (it waits for each SPI transfer); copy: the copy's
 * writes. Calls of each low-level function, and the pixels they carry. */
typedef struct {
    uint64_t panel_us, copy_us;
    uint32_t pixel_calls, data_calls, rep_calls;
    uint64_t pixels;
} display_stats_t;
void display_stats(display_stats_t *s, bool reset);

/* ---- screensaver (screensaver.c); all calls from the UI task ---- */
/* minutes without encoder activity before it starts; 0: never */
void screensaverSetTimeout(int minutes);
int screensaverTimeout(void);
/* call for every encoder event; returns true when the event woke the screensaver up and
 * must not reach the menus */
bool screensaverInput(int ui_event);
/* something else than the encoder is in use (the game's trigger buttons): the timeout starts again */
void screensaverActivity(void);
/* call once a second */
void screensaverTick(void);
bool screensaverActive(void);
/* starts it now, whatever the timeout (test harness) */
void screensaverStart(void);
/* ends it if on, without taking the next input as its wake-up (test harness) */
void screensaverStop(void);
