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

/* ---- screensaver (screensaver.c); all calls from the UI task ---- */
/* minutes without encoder activity before it starts; 0: never */
void screensaverSetTimeout(int minutes);
int screensaverTimeout(void);
/* call for every encoder event; returns true when the event woke the screensaver up and
 * must not reach the menus */
bool screensaverInput(int ui_event);
/* call once a second */
void screensaverTick(void);
bool screensaverActive(void);
/* starts it now, whatever the timeout (test harness) */
void screensaverStart(void);
/* ends it if on, without taking the next input as its wake-up (test harness) */
void screensaverStop(void);
