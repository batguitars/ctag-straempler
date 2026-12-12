/* Simulator: the firmware's FatFS types (FIL, FRESULT, f_open, ...) come from ESP-IDF's
 * FatFS, compiled for the host on top of an SD card image (sim/src/sdcard_sim.c). */
#pragma once
#include "esp_err.h"
#include "ff.h"
