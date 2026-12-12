#pragma once
#include <stdint.h>

#define SIM_FB_MAX 320   /* the panel is 240x320, either way round */

/* increases whenever the firmware draws something */
unsigned sim_display_generation(void);
/* current logical size (after rotation), e.g. 320x240 */
void sim_display_size(int *w, int *h);
/* copies the screen as packed RGB888, w*h*3 bytes */
void sim_display_copy_rgb(uint8_t *out, int w, int h);
