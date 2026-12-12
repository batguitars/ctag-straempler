#pragma once
#include <stdint.h>

/* writes packed RGB888 pixels as a PNG file; 0 on success */
int png_write_rgb(const char *path, const uint8_t *rgb, int w, int h);
