// More > Calibrate CV: the CV inputs' V/oct calibration, after Mutable Instruments' modules
// (Plaits, Braids, Rings...): every CV input unplugged (their 0 V), then each pitch input
// at 1 V (C1) and 3 V (C3) from a keyboard or a MIDI-to-CV interface. The two notes give
// the counts per volt and the 0 V point; nothing changes until Save.
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "ui_events.h"
#include "menu_types.h"
#include "menutft.h"
#include "menutft_utils.h"
#include "menu_cvcal.h"
#include "cv_cal.h"

#define MEASURE_US 500000       // each measurement: half a second of readings
#define STEADY_SD 6.0f          // counts (about 10 mV on CV 1/2): more is an unsteady input
#define ZERO_WINDOW_V 0.5f      // an unplugged jack must read within this of its default 0 V
#define LINE_WINDOW_V 0.25f     // the 1 V/3 V line must pass this close to the unplugged 0 V
#define CLIP_LOW 16             // readings this close to the ADC's ends may be clipped
#define CLIP_HIGH 4080

enum { ST_START, ST_ZERO, ST_C1, ST_C3, ST_RESULT, ST_SAVE, ST_DONE };
static const char *const st_name[] = {"start", "zero", "c1", "c3", "result", "save", "done"};

static int st, jack, choice;            // the step, the pitch jack (0, 1), the choice turned to
static int measuring;
static int64_t meas_t0;
static cv_cal_t pend;                   // the new calibration, saved only at the end
static float unplugged[CV_CAL_JACKS], c1[2];
static int done_jack[2];                // a pitch jack measured in this run
static char msg[64];
static int msg_error;

static float default_zero(int ch) { return ch < 2 ? CV_CAL_PITCH_ZERO : CV_CAL_OTHER_ZERO; }
static float default_cpv(int ch) { return ch < 2 ? CV_CAL_PITCH_CPV : CV_CAL_OTHER_CPV; }

static void set_msg(int error, const char *fmt, float a, float b)
{
    snprintf(msg, sizeof(msg), fmt, a, b);
    msg_error = error;
    if (msg[0]) ESP_LOGI("CVCAL", "%s", msg);
}

// rows: 0 title, 1-4 instructions, 5 the live reading, 7-8 choices, 10 a message
static void line(int row, const char *s) { menuTFTPrintLine(row, s, 0); }

static char live_last[64];              // the live reading's row as drawn (redrawn when it changes)

static void live(void)
{
    char buf[64] = "";
    if (measuring) {
        snprintf(buf, sizeof(buf), "Measuring...");
    } else if (st == ST_ZERO) {
        snprintf(buf, sizeof(buf), "Now: %.2f  %.2f  %.2f  %.2f V", cv_volts(0, audioCVReading(0)),
                 cv_volts(1, audioCVReading(1)), cv_volts(2, audioCVReading(2)), cv_volts(3, audioCVReading(3)));
    } else if (st == ST_C1 || st == ST_C3) {
        snprintf(buf, sizeof(buf), "CV %d now: %.3f V (reading %u)", jack + 1, cv_volts(jack, audioCVReading(jack)),
                 audioCVReading(jack));
    }
    if (strcmp(buf, live_last) == 0) return;
    snprintf(live_last, sizeof(live_last), "%s", buf);
    line(5, buf);
}

static void choices(const char *a, const char *b)
{
    if (a) menuTFTPrintChoice(7, a, choice == 0);
    else line(7, "");
    if (b) menuTFTPrintChoice(8, b, choice == 1);
    else line(8, "");
}

static void show(void)
{
    char buf[64], buf2[64];
    menuTFTFlushMenuDataRect();
    live_last[0] = 1;                   // the row was cleared: draw it again
    live_last[1] = 0;
    switch (st) {
    case ST_START:
        line(0, "Calibrate the CV inputs");
        line(1, "Needs a keyboard or MIDI-to-CV:");
        line(2, "C1 = 1 V and C3 = 3 V.");
        snprintf(buf, sizeof(buf), "Now: %s", cv_cal_from_file() ? "calibrated (CVCAL.JSN)" : "the defaults");
        line(3, buf);
        choices("Start", "Reset to the defaults");
        break;
    case ST_ZERO:
        line(0, "Step 1: 0 V");
        line(1, "Unplug CV 1, 2, 3 and 4.");
        line(2, "Press to measure.");
        choices("Measure", NULL);
        break;
    case ST_C1:
    case ST_C3:
        snprintf(buf, sizeof(buf), "Step %d: CV %d at %s", st == ST_C1 ? 2 + 2 * jack : 3 + 2 * jack, jack + 1,
                 st == ST_C1 ? "1 V" : "3 V");
        line(0, buf);
        snprintf(buf, sizeof(buf), "Patch the pitch CV into CV %d.", jack + 1);
        line(1, buf);
        line(2, st == ST_C1 ? "Play C1 (1 V) and hold it." : "Play C3 (3 V) and hold it.");
        line(3, "Press to measure.");
        snprintf(buf, sizeof(buf), "Skip CV %d", jack + 1);
        choices("Measure", st == ST_C1 ? buf : NULL);
        break;
    case ST_RESULT: {
        float cpv = pend.counts_per_volt[jack], d = default_cpv(jack);
        snprintf(buf, sizeof(buf), "CV %d calibrated", jack + 1);
        line(0, buf);
        snprintf(buf, sizeof(buf), "%.1f counts/V (%+.1f %%)", cpv, (cpv / d - 1.0f) * 100.0f);
        line(1, buf);
        snprintf(buf, sizeof(buf), "0 V reads %.1f", pend.zero[jack]);
        line(2, buf);
        snprintf(buf, sizeof(buf), "Unplugged: %+.0f cents from it",
                 (unplugged[jack] - pend.zero[jack]) / cpv * 1200.0f);
        line(3, buf);
        snprintf(buf2, sizeof(buf2), jack == 0 ? "Next: CV 2" : "Next: save");
        choices(buf2, NULL);
        break;
    }
    case ST_SAVE:
        line(0, "Save the calibration?");
        for (int ch = 0; ch < CV_CAL_JACKS; ch++) {
            if (ch < 2 && !done_jack[ch])
                snprintf(buf, sizeof(buf), "CV %d: not measured (kept)", ch + 1);
            else
                snprintf(buf, sizeof(buf), "CV %d: 0 V %.1f, %.1f counts/V", ch + 1, pend.zero[ch],
                         pend.counts_per_volt[ch]);
            line(1 + ch, buf);
        }
        choices("Save", "Cancel");
        break;
    case ST_DONE:
        line(0, "Calibrate the CV inputs");
        line(2, "Press: back to More.");
        choices(NULL, NULL);
        break;
    }
    live();
    menuTFTPrintLine(10, msg, msg_error);
}

static int steady(const cv_measure_t *m, int ch)
{
    return m->n > 0 && m->sd[ch] <= STEADY_SD;
}

// a measurement ended: check it and move on
static void measured(void)
{
    cv_measure_t m;
    measuring = 0;
    if (audioCVMeasureEnd(&m) < 10) {
        set_msg(1, "No readings: the audio is not running", 0, 0);
        return;
    }
    if (st == ST_ZERO) {
        for (int ch = 0; ch < CV_CAL_JACKS; ch++) {
            if (!steady(&m, ch)) { set_msg(1, "CV %.0f is not steady: unplug it", ch + 1, 0); return; }
            if (fabsf(m.mean[ch] - default_zero(ch)) > ZERO_WINDOW_V * default_cpv(ch)) {
                set_msg(1, "CV %.0f is not at 0 V (%.2f V): unplug it", ch + 1,
                        (m.mean[ch] - default_zero(ch)) / default_cpv(ch));
                return;
            }
        }
        for (int ch = 0; ch < CV_CAL_JACKS; ch++) unplugged[ch] = m.mean[ch];
        for (int ch = 2; ch < CV_CAL_JACKS; ch++) {     // CV 3/4: their 0 V only
            pend.zero[ch] = m.mean[ch];
            pend.counts_per_volt[ch] = default_cpv(ch);
        }
        jack = 0;
        st = ST_C1;
        set_msg(0, "", 0, 0);
        return;
    }
    float v = m.mean[jack];
    if (!steady(&m, jack)) { set_msg(1, "CV %.0f is not steady: hold the note", jack + 1, 0); return; }
    if (m.min[jack] <= CLIP_LOW || m.max[jack] >= CLIP_HIGH) {
        set_msg(1, "CV %.0f is out of range (clipped)", jack + 1, 0);
        return;
    }
    if (st == ST_C1) {
        c1[jack] = v;
        st = ST_C3;
        set_msg(0, "", 0, 0);
        return;
    }
    float cpv = (v - c1[jack]) / 2.0f, zero = c1[jack] - cpv, d = default_cpv(jack);
    if (cpv < d * (1.0f - CV_CAL_CPV_TOLERANCE) || cpv > d * (1.0f + CV_CAL_CPV_TOLERANCE)) {
        set_msg(1, "%.1f counts/V is not plausible (C1, C3?)", cpv, 0);
        st = ST_C1;
        return;
    }
    if (fabsf(zero - unplugged[jack]) > LINE_WINDOW_V * cpv) {
        set_msg(1, "Off the unplugged 0 V by %.2f V", (zero - unplugged[jack]) / cpv, 0);
        st = ST_C1;
        return;
    }
    pend.zero[jack] = zero;
    pend.counts_per_volt[jack] = cpv;
    done_jack[jack] = 1;
    st = ST_RESULT;
    set_msg(0, "", 0, 0);
}

static void start_measure(void)
{
    audioCVMeasureStart();
    meas_t0 = esp_timer_get_time();
    measuring = 1;
    set_msg(0, "", 0, 0);
}

int cvcal_def_handler(int it_id, int event, void *event_data)
{
    switch (event) {
    case EV_ENTERED_MENU:
        st = ST_START;
        choice = 0;
        measuring = 0;
        msg[0] = 0;
        show();
        break;
    case EV_FWD:
    case EV_BWD:
        if (measuring) break;
        if (st == ST_START || st == ST_SAVE || (st == ST_C1)) {
            choice = !choice;
            show();
        }
        break;
    case EV_SHORT_PRESS:
        if (measuring) break;
        switch (st) {
        case ST_START:
            if (choice == 1) {
                if (cv_cal_reset() == 0) set_msg(0, "The defaults are back", 0, 0);
                else set_msg(1, "Cannot delete CVCAL.JSN", 0, 0);
                st = ST_DONE;
                break;
            }
            pend = cv_cal;                  // a jack skipped keeps what it has
            done_jack[0] = done_jack[1] = 0;
            st = ST_ZERO;
            break;
        case ST_ZERO:
        case ST_C3:
            start_measure();
            break;
        case ST_C1:
            if (choice == 1) {              // skip this jack
                choice = 0;
                if (jack == 0) jack = 1;
                else st = ST_SAVE;
                break;
            }
            start_measure();
            break;
        case ST_RESULT:
            if (jack == 0) { jack = 1; st = ST_C1; }
            else st = ST_SAVE;
            choice = 0;
            break;
        case ST_SAVE:
            if (choice == 1) {
                set_msg(0, "Cancelled: nothing changed", 0, 0);
            } else {
                cv_cal_t old = cv_cal;
                cv_cal = pend;
                if (cv_cal_save() != 0) {
                    cv_cal = old;
                    set_msg(1, "Cannot write CVCAL.JSN", 0, 0);
                } else {
                    set_msg(0, "Saved", 0, 0);
                }
            }
            st = ST_DONE;
            break;
        case ST_DONE:
            menuTFTFlushMenuDataRect();
            return M_MORE;
        }
        choice = 0;
        show();
        break;
    case EV_TIMER_REPEATING_FAST:
        if (measuring && esp_timer_get_time() - meas_t0 >= MEASURE_US) {
            measured();
            choice = 0;
            show();
        } else {
            live();
        }
        break;
    case EV_LONG_PRESS:
        if (measuring) audioCVMeasureEnd(&(cv_measure_t){0});
        measuring = 0;
        menuTFTFlushMenuDataRect();
        return M_MORE;                      // nothing saved
    default:
        break;
    }
    return 0;
}

void menuCVCalState(const char **step, int *pitch_jack, const char **message, int *measuring_now)
{
    *step = st_name[st];
    *pitch_jack = jack;
    *message = msg;
    *measuring_now = measuring;
}
