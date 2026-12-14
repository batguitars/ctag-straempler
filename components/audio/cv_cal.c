#include "cv_cal.h"

cv_cal_t cv_cal = {
    .zero = { CV_CAL_PITCH_ZERO, CV_CAL_PITCH_ZERO, CV_CAL_OTHER_ZERO, CV_CAL_OTHER_ZERO },
    .counts_per_volt = { CV_CAL_PITCH_CPV, CV_CAL_PITCH_CPV, CV_CAL_OTHER_CPV, CV_CAL_OTHER_CPV },
};

void cv_cal_defaults(cv_cal_t *c)
{
    for (int i = 0; i < CV_CAL_JACKS; i++) {
        c->zero[i] = i < 2 ? CV_CAL_PITCH_ZERO : CV_CAL_OTHER_ZERO;
        c->counts_per_volt[i] = i < 2 ? CV_CAL_PITCH_CPV : CV_CAL_OTHER_CPV;
    }
}

float cv_volts(int ch, uint16_t reading)
{
    if (ch < 0 || ch >= CV_CAL_JACKS || cv_cal.counts_per_volt[ch] <= 0.0f) return 0.0f;
    return ((float)reading - cv_cal.zero[ch]) / cv_cal.counts_per_volt[ch];
}

