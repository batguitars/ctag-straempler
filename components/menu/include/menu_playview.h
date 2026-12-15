// menu_playview.h: the play screen's waveforms with the voices' playheads (menu_playview.c)
#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

void playViewInit(QueueHandle_t ui_queue);  // starts the task that works out the columns
void playViewRefresh(void);                 // look at the voices' files now (else once a second)
int playViewReady(int vid);                 // the voice's waveform is there to draw
// UI task only (they draw):
void playViewDraw(int vid);                 // the voice's panel, waveform and playhead
void playViewPlayhead(int vid, int pos);    // the playhead to pos (0-300; -1: where it was)
int playViewLabelY(int vid);                // y of the line above the voice's panel
// the voice plays the Macro Osc: its panel shows the model's name (NULL: the sample's
// waveform and playhead again)
void playViewSetMacro(int vid, const char *model);
const char *playViewMacro(int vid);         // what it shows ("" the sample's waveform)
