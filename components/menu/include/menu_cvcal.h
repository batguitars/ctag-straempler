#pragma once

// More > Calibrate CV (menu_cvcal.c)
int cvcal_def_handler(int it_id, int event, void *event_data);
// for the test harness: the step ("start", "zero", "c1", "c3", "result", "save", "done"),
// the pitch jack (0: CV 1, 1: CV 2), the message shown ("" none) and whether it measures
void menuCVCalState(const char **step, int *pitch_jack, const char **message, int *measuring_now);
