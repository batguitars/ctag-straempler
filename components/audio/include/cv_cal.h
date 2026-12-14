#pragma once
#include <stdint.h>

// The CV inputs' calibration: each jack's reading at 0 V and its counts per volt (the
// ADC is 12 bit, already inverted by the ULP). CV 1/2 are the voices' pitch inputs (V/oct);
// CV 5-8 are the pots and have none.
#define CV_CAL_JACKS 4

typedef struct {
    float zero[CV_CAL_JACKS];               // the reading at 0 V
    float counts_per_volt[CV_CAL_JACKS];
} cv_cal_t;

// what an uncalibrated module uses: for CV 1/2 the values the firmware always assumed
// (0 V at 2012, 49 counts a semitone; the schematic gives about 583 counts/V), for CV 3/4
// the ADC's middle and the schematic's gain (0.33: about 410 counts/V)
#define CV_CAL_PITCH_ZERO 2012.0f
#define CV_CAL_PITCH_CPV 588.0f
#define CV_CAL_OTHER_ZERO 2048.0f
#define CV_CAL_OTHER_CPV 410.0f

extern cv_cal_t cv_cal;

void cv_cal_defaults(cv_cal_t *c);
// jack ch's reading in volts (0 for the pots)
float cv_volts(int ch, uint16_t reading);
