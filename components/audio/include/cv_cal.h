#pragma once
#include <stdint.h>
#include <stdbool.h>

// The CV inputs' calibration: each jack's reading at 0 V and its counts per volt (the
// ADC is 12 bit, already inverted by the ULP). CV 1/2 are the voices' pitch inputs (V/oct);
// CV 5-8 are the pots and have none.
#define CV_CAL_JACKS 4

typedef struct {
    float zero[CV_CAL_JACKS];               // the reading at 0 V
    float counts_per_volt[CV_CAL_JACKS];
} cv_cal_t;

// what an uncalibrated module uses: for CV 1/2 the scale the firmware always assumed (49
// counts a semitone: 588 counts/V; the schematic gives about 583) and its root, 2012, taken
// as +2 V: 0 V at 836 (the schematic's input stage puts 0 V near 856; a module measured
// 872 and 848 unplugged); for CV 3/4 the ADC's middle and the schematic's gain (0.33: about
// 410 counts/V)
#define CV_CAL_PITCH_ZERO 836.0f
#define CV_CAL_PITCH_CPV 588.0f
#define CV_CAL_OTHER_ZERO 2048.0f
#define CV_CAL_OTHER_CPV 410.0f
// Pitch CV plays the sample at its own pitch at this voltage (the old firmware's root:
// a keyboard's C2), an octave up at +1 V more
#define CV_PITCH_ROOT_V 2.0f

// a calibrated counts per volt must be within this of the default (Mutable's modules allow
// about +-50 %; the hardware here is known, so a reading this far off is a mistake)
#define CV_CAL_CPV_TOLERANCE 0.10f
#define CV_CAL_FILE "/sdcard/CVCAL.JSN"

extern cv_cal_t cv_cal;

// a measurement of CV 1-4 over a while (audioCVMeasureStart/End in audio.c)
typedef struct {
    float mean[CV_CAL_JACKS], sd[CV_CAL_JACKS];
    uint16_t min[CV_CAL_JACKS], max[CV_CAL_JACKS];
    int n;                                  // readings taken (one per audio block)
} cv_measure_t;

uint16_t audioCVReading(int ch);            // CV ch (0-7) as the audio task read it last
void audioCVSwap67(bool on);                // CV 6 and 7 exchanged (Settings > Swap CV 6/7)
void audioCVMeasureStart(void);
int audioCVMeasureEnd(cv_measure_t *m);     // the readings taken since the start

void cv_cal_defaults(cv_cal_t *c);
// jack ch's reading in volts (0 for the pots)
float cv_volts(int ch, uint16_t reading);
// is jack ch's calibration within range (zero on the ADC's scale, counts per volt within
// CV_CAL_CPV_TOLERANCE of its default)?
bool cv_cal_valid(const cv_cal_t *c, int ch);
// CV_CAL_FILE into cv_cal; a missing file or an implausible jack keeps that jack's default.
// Returns how many jacks it took from the file.
int cv_cal_load(void);
// cv_cal to CV_CAL_FILE: 0, or -1
int cv_cal_save(void);
// cv_cal back to the defaults, the file deleted: 0, or -1
int cv_cal_reset(void);
// how many jacks the calibration in use came from CVCAL.JSN (0: all defaults)
int cv_cal_from_file(void);
