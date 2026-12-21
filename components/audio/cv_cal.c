#include "esp_attr.h"
#include <stdio.h>
#include "cv_cal.h"
#include "cJSON.h"
#include "fileio.h"
#include "esp_log.h"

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

IRAM_ATTR float cv_volts(int ch, uint16_t reading)
{
    if (ch < 0 || ch >= CV_CAL_JACKS || cv_cal.counts_per_volt[ch] <= 0.0f) return 0.0f;
    return ((float)reading - cv_cal.zero[ch]) / cv_cal.counts_per_volt[ch];
}

static int from_file;

int cv_cal_from_file(void) { return from_file; }

static float default_cpv(int ch) { return ch < 2 ? CV_CAL_PITCH_CPV : CV_CAL_OTHER_CPV; }

bool cv_cal_valid(const cv_cal_t *c, int ch)
{
    if (ch < 0 || ch >= CV_CAL_JACKS) return false;
    float d = default_cpv(ch), cpv = c->counts_per_volt[ch];
    return c->zero[ch] >= 0.0f && c->zero[ch] <= 4095.0f &&
           cpv >= d * (1.0f - CV_CAL_CPV_TOLERANCE) && cpv <= d * (1.0f + CV_CAL_CPV_TOLERANCE);
}

/* CVCAL.JSN: {"jacks": [{"zero": 2012.3, "counts_per_volt": 583.1}, ... four]} */
int cv_cal_load(void)
{
    cv_cal_t c;
    cv_cal_defaults(&c);
    int taken = 0;
    FILE *f = fopen(CV_CAL_FILE, "r");
    if (f) {
        fclose(f);
        cJSON *root = readJSONFileAsCJSON(CV_CAL_FILE);
        const cJSON *jacks = cJSON_GetObjectItemCaseSensitive(root, "jacks");
        for (int ch = 0; ch < CV_CAL_JACKS; ch++) {
            const cJSON *j = cJSON_GetArrayItem(jacks, ch);
            const cJSON *z = cJSON_GetObjectItemCaseSensitive(j, "zero");
            const cJSON *k = cJSON_GetObjectItemCaseSensitive(j, "counts_per_volt");
            if (!cJSON_IsNumber(z) || !cJSON_IsNumber(k)) continue;
            cv_cal_t t = c;
            t.zero[ch] = (float)z->valuedouble;
            t.counts_per_volt[ch] = (float)k->valuedouble;
            if (cv_cal_valid(&t, ch)) {
                c = t;
                taken++;
            } else {
                ESP_LOGW("CVCAL", "CV %d: zero %.1f, %.1f counts/V out of range: the default kept", ch + 1,
                         z->valuedouble, k->valuedouble);
            }
        }
        cJSON_Delete(root);
    }
    cv_cal = c;
    from_file = taken;
    ESP_LOGI("CVCAL", "CV calibration: %d of %d jacks from %s", taken, CV_CAL_JACKS, CV_CAL_FILE);
    return taken;
}

int cv_cal_save(void)
{
    cJSON *root = cJSON_CreateObject(), *jacks = cJSON_AddArrayToObject(root, "jacks");
    for (int ch = 0; ch < CV_CAL_JACKS; ch++) {
        cJSON *j = cJSON_CreateObject();
        cJSON_AddNumberToObject(j, "zero", (double)((int)(cv_cal.zero[ch] * 100.0f)) / 100.0);
        cJSON_AddNumberToObject(j, "counts_per_volt", (double)((int)(cv_cal.counts_per_volt[ch] * 100.0f)) / 100.0);
        cJSON_AddItemToArray(jacks, j);
    }
    writeJSONObject(CV_CAL_FILE, root);
    cJSON_Delete(root);
    FILE *f = fopen(CV_CAL_FILE, "r");          /* writeJSONObject does not say whether it worked */
    if (!f) return -1;
    fclose(f);
    from_file = CV_CAL_JACKS;
    return 0;
}

int cv_cal_reset(void)
{
    cv_cal_t c;
    cv_cal_defaults(&c);
    cv_cal = c;
    from_file = 0;
    if (remove(CV_CAL_FILE) != 0) {
        FILE *f = fopen(CV_CAL_FILE, "r");
        if (f) { fclose(f); return -1; }        /* still there */
    }
    return 0;
}
