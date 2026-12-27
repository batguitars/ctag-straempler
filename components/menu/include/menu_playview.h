// menu_playview.h: the play screen's waveforms with the voices' playheads (menu_playview.c)
#pragma once
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

void playViewInit(QueueHandle_t ui_queue);  // starts the task that works out the columns
void playViewRefresh(void);                 // look at the voices' files now (else once a second)
int playViewReady(int vid);                 // the voice's waveform is there to draw
#define PLAYVIEW_NAME_SZ 64
// the voice's sound for the screen: a file's name, a Freesound sound's title ("" not known yet)
void playViewName(int vid, char *name, size_t size);
// the same for the file the voice has now (just chosen; may read the card)
void playViewNameNow(int vid, char *name, size_t size);
// UI task only (they draw):
void playViewDraw(int vid);                 // the voice's panel, waveform and playhead
void playViewPlayhead(int vid, int pos);    // the playhead to pos (0-300; -1: where it was)
// Voice > Source: the voice's sample across the page from y, with its start (green) and its loop's
// start and end (red) in the columns at[], 0-300, -1: none; all: the whole, else only what moved
#define PLAYVIEW_COLS 301
#define PLAYVIEW_H 76
#define PLAYVIEW_MARKS 3
void playViewMarks(int vid, int y, const int at[PLAYVIEW_MARKS], bool all);
// the same in Slice mode: the slices between the start (green) and the end (red), the one played last
// lit. all: the whole, else what changed. True if anything was drawn; the slices' number and the lit
// one (-1: none yet)
bool playViewSlices(int vid, int y, bool all, int *count, int *lit);
int playViewLabelY(int vid);                // y of the line above the voice's panel
// the voice plays the Macro Osc: its panel shows the model's name (NULL: the sample's
// waveform and playhead again)
void playViewSetMacro(int vid, const char *model);
const char *playViewMacro(int vid);         // what it shows ("" the sample's waveform)
// EV_SCOPE_READY: the Macro Osc voice's live waveform drawn from the audio's last samples
// (on_screen 0: only taken, as when the play screen is not showing)
void playViewScope(int vid, int on_screen);
bool playViewScopeShown(int vid);           // it shows a wave, not the flat line (the test harness)
unsigned playViewScopeFrames(int vid);      // live waveforms drawn (the test harness)
