/* Simulator: the control panel next to the display (CV inputs, pots, trigger inputs). */
#pragma once
#include <stddef.h>
#include <SDL.h>

#define PANEL_W 124   /* logical pixels, at the display's scale */
#define PANEL_H 240

/* coordinates are relative to the panel's top left corner */
void panel_draw(SDL_Renderer *ren, int x0, int y0);
int panel_mouse_down(int x, int y, int button);   /* 1 if the panel took it */
void panel_mouse_up(int button);
void panel_mouse_motion(int x, int y);
int panel_wheel(int x, int y, int dy);            /* 1 if the panel took it */
/* describes the control under the mouse ("CV 2: 3.0 V"); empty if none */
void panel_hover_text(int x, int y, char *buf, size_t len);
/* changes whenever what the panel shows changes */
unsigned panel_signature(void);
