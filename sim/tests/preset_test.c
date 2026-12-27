// The settings into a preset and back (menu_preset_data.c, with the real menu.c and menu_matrix.c): all that is
// saved is loaded again as it was, whatever is in the file stays in range, and an older preset's settings are taken.
//   preset-test             the checks
//   preset-test dump FILE   what loading each preset of a bank gives, and what saving that gives
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "../../components/menu/menu_priv.h"
#include "audio_luts.h"
#include "distortion.h"
#include "envelope.h"
#include "lfo.h"
#include "macro_osc.h"
#include "tempo.h"
#include "vfilter.h"

// ---- what of the firmware is not here ----
static int latch[2];
static unsigned extras_no;
static worm_extras_t taken[2];
void enableTrigModeLatch(uint8_t v) { latch[v] = 1; }
void disableTrigModeLatch(uint8_t v) { latch[v] = 0; }
void audioVoicesAnew(void) {}
void assignAudioFiles(void) {}
int worm_values(int m) { return m == 4 ? 25 : m == 60 ? 48 : 0; }
uint32_t worm_extras_set(int vid, const worm_extras_t *e) { taken[vid] = *e; return ++extras_no; }
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item) { (void)q; (void)item; return pdTRUE; }
BaseType_t xQueueSendToBack(QueueHandle_t q, const void *item, TickType_t ticks) { (void)q; (void)item; (void)ticks; return pdTRUE; }
void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...) { (void)level; (void)tag; (void)format; }
char *itoa(int value, char *str, int base) { (void)base; sprintf(str, "%d", value); return str; }
cJSON *readJSONFileAsCJSON(const char *f) { (void)f; return cJSON_Parse("{\"slots\":[{\"name\":\"a\",\"file\":\"/USR/a.RAW\"},{\"name\":\"b\",\"file\":\"/RAW/b.RAW\"}]}"); }

static int failed;
#define CHECK(ok, ...) do { if (!(ok)) { failed++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

static struct { param_data_t d[2]; effect_data_t e; matrix_ui_row_t m[MTX_ROWS]; int more[4]; worm_extras_t x[2]; } was;
static void remember(void)
{
    memcpy(was.d, data, sizeof(data));
    memcpy(&was.e, &effectData, sizeof(effectData));
    memcpy(was.m, matrix, sizeof(matrix));
    const int more[4] = {pbs_state_v0, pbs_state_v1, play_state_v0, play_state_v1};
    memcpy(was.more, more, sizeof(more));
    memcpy(was.x, menu_worm_extras, sizeof(was.x));
}

static void hex(const char *name, const void *p, size_t n)
{
    printf("%s ", name);
    for (size_t i = 0; i < n; i++) printf("%02x", ((const uint8_t *)p)[i]);
    puts("");
}

static int dump(const char *file)
{
    static char text[4 << 20];
    FILE *f = fopen(file, "r");
    if (!f) return 1;
    text[fread(text, 1, sizeof(text) - 1, f)] = 0;
    fclose(f);
    cJSON *root = cJSON_Parse(text), *p;
    cJSON_ArrayForEach(p, cJSON_GetObjectItem(root, "bank")) {
        loadParams(p);
        for (int v = 0; v < 2; v++) data[v].worm.extras = 0;    // (a counter)
        printf("preset %s latch %d %d pbs %d %d play %d %d\n", current_preset_name, latch[0], latch[1], pbs_state_v0, pbs_state_v1, play_state_v0, play_state_v1);
        hex("data", data, sizeof(data));
        hex("effects", &effectData, sizeof(effectData));
        hex("matrix", matrix, sizeof(matrix));
        for (int v = 0; v < 2; v++) printf("text %s mode %d\n", taken[v].text, taken[v].mode), hex("values", taken[v].value, sizeof(taken[v].value));
        cJSON *o = buildPreset(current_preset_name);
        char *s = cJSON_PrintUnformatted(o);
        printf("json %s\n", s);
        free(s);
        cJSON_Delete(o);
    }
    initParams();
    for (int v = 0; v < 2; v++) data[v].worm.extras = 0;
    hex("new data", data, sizeof(data));
    hex("new effects", &effectData, sizeof(effectData));
    hex("new matrix", matrix, sizeof(matrix));
    cJSON_Delete(root);
    return 0;
}

// every number of a preset to one text, those of lists and voices too
static int set_all(cJSON *o, const char *to)
{
    int n = 0;
    cJSON *c;
    cJSON_ArrayForEach(c, o) {
        if (c->child) n += set_all(c, to);
        else if (cJSON_IsString(c) && strcmp(c->string, "text") && strcmp(c->string, "name") && strcmp(c->string, "file") && strcmp(c->string, "presetName")) cJSON_SetValuestring(c, to), n++;
    }
    return n;
}

static void in_range(const char *with)
{
    for (int v = 0; v < 2; v++) {
        const param_data_t *d = &data[v];
        CHECK(d->volume <= 200 && d->pitch <= 24 && abs(d->pan) <= 16384 && abs(d->playback_speed) <= 16384 && d->pitch_cv_active < PITCH_CV_MODES, "%s: voice", with);
        CHECK(d->dist_drive <= DIST_DRIVE_MAX && d->dist_type < DIST_TYPES && d->dist_bits <= DIST_BITS_MAX && d->dist_mix <= 100 && d->delay_send <= 100, "%s: distortion", with);
        CHECK(d->filter.type < VF_TYPES && d->filter.cutoff < 512 && d->filter.res <= 100 && d->filter.width >= 1 && d->filter.width <= FILTER_WIDTH_STEPS && d->filter.morph <= 100 && d->filter.track <= 100, "%s: filter", with);
        CHECK(d->play_state.mode <= SLICE && d->play_state.start <= 800 && d->play_state.loop_start <= 800 && d->play_state.loop_end <= 800, "%s: play mode", with);
        CHECK(d->macro.source < VOICE_SOURCES && d->macro.model < MACRO_OSC_MODELS && d->macro.decay <= 100, "%s: Macro Osc", with);
        CHECK(d->worm.mode < WORM_MODES && d->worm.x <= 100 && d->worm.speed <= 100 && d->worm.once <= 1, "%s: WORM", with);
    }
    const effect_data_t *e = &effectData;
    CHECK(e->delay.time <= 1500 && e->delay.note < TEMPO_NOTES && e->delay.pan <= 128 && e->delay.feedback <= 100 && e->tempo_bpm >= TEMPO_MIN && e->tempo_bpm <= TEMPO_MAX, "%s: delay", with);
    CHECK(e->reverb.level <= 100 && e->reverb.send[1] <= 100 && e->reverb.in_send <= 100 && abs(e->extInData.pan) <= 16384, "%s: reverb", with);
    CHECK(e->comp.amount <= 100 && e->comp.mix <= 100 && e->comp.duck <= 100 && e->comp.duck_by < COMP_DUCK_BYS && e->comp.voice_amount[1] <= 100 && e->comp.voice_mix[0] <= 100, "%s: compressor", with);
    CHECK(e->chorus.rate <= 100 && e->chorus.depth <= 100 && e->chorus.width <= 100 && e->chorus.send[1] <= 100 && e->chorus.in_send <= 100, "%s: chorus", with);
    for (int k = 0; k < LFOS; k++) CHECK(e->lfo[k].shape < LFO_SHAPES && e->lfo[k].hz100 >= LFO_HZ_MIN && e->lfo[k].hz100 <= LFO_HZ_MAX && e->lfo[k].div < LFO_DIVS && e->lfo[k].phase < LFO_PHASES && e->lfo[k].width >= 1 && e->lfo[k].width <= 99, "%s: LFO %d", with, k + 1);
    for (int k = 0; k < ENVS; k++) CHECK(e->env[k].attack <= 10000 && e->env[k].release <= 10000 && e->env[k].sustain <= 100 && e->env[k].trigger < ENV_TRIGGERS, "%s: envelope %d", with, k + 1);
    for (int i = 0; i < MTX_ROWS; i++) CHECK(matrix[i].src < MTX_SOURCES && matrix[i].dst < MTX_COUNT && abs(matrix[i].amt) <= 100, "%s: matrix row %d", with, i);
}

static int rnd(int lo, int hi) { return lo + rand() % (hi - lo + 1); }

// all settings at random, each as its page can set it
static void random_settings(void)
{
    for (int v = 0; v < 2; v++) {
        param_data_t *d = &data[v];
        d->trig_mode_latch = rnd(0, 1); d->volume = rnd(0, 200); d->pitch = rnd(0, 24); d->pan = rnd(-16384, 16384);
        d->pitch_cv_active = rnd(0, PITCH_CV_MODES - 1); d->playback_speed = rnd(-16384, 16384); d->delay_send = rnd(0, 100);
        d->dist_drive = rnd(0, DIST_DRIVE_MAX); d->dist_type = rnd(0, DIST_TYPES - 1); d->dist_level = rnd(0, 1); d->dist_bits = rnd(0, DIST_BITS_MAX); d->dist_snap = rnd(0, 1); d->dist_mix = rnd(0, 100);
        d->filter.is_active = rnd(0, 1); d->filter.type = rnd(0, VF_TYPES - 1); d->filter.slope24 = rnd(0, 1); d->filter.cutoff = rnd(0, 511);
        d->filter.res = rnd(0, 100); d->filter.width = rnd(1, FILTER_WIDTH_STEPS); d->filter.morph = rnd(0, 100); d->filter.track = rnd(0, 100);
        d->play_state.mode = rnd(0, SLICE); d->play_state.start = rnd(0, 800); d->play_state.loop_start = rnd(0, 800);
        d->play_state.loop_end = rnd(0, 800); d->play_state.loop_position = rnd(0, 800); d->play_state.loop_length = rnd(0, 800);
        d->macro.source = rnd(0, VOICE_SOURCES - 1); d->macro.model = rnd(0, MACRO_OSC_MODELS - 1); d->macro.harmonics = rnd(0, 100); d->macro.timbre = rnd(0, 100);
        d->macro.morph = rnd(0, 100); d->macro.decay = rnd(0, 100); d->macro.lpg_colour = rnd(0, 100); d->macro.lpg = rnd(0, 1); d->macro.aux = rnd(0, 1);
        d->worm.mode = rnd(0, WORM_MODES - 1); d->worm.x = rnd(0, 100); d->worm.y = rnd(0, 100); d->worm.z = rnd(0, 100); d->worm.speed = rnd(0, 100); d->worm.once = rnd(0, 1);
        snprintf(menu_worm_extras[v].text, sizeof(menu_worm_extras[v].text), "text %d", rnd(0, 99));
        menu_worm_extras[v].mode = rnd(0, 1) ? 4 : 60;
        for (int i = 0; i < worm_values(menu_worm_extras[v].mode); i++) menu_worm_extras[v].value[i] = rnd(0, 100);
    }
    effect_data_t *e = &effectData;
    e->delay.is_active = rnd(0, 1); e->delay.time = rnd(0, 1500); e->delay.note = rnd(0, TEMPO_NOTES - 1); e->delay.pan = rnd(0, 128); e->delay.mode = rnd(0, 1);
    e->delay.feedback = rnd(0, 100); e->delay.volume = rnd(0, 200); e->tempo_bpm = rnd(TEMPO_MIN, TEMPO_MAX);
    e->extInData.is_active = rnd(0, 1); e->extInData.volume = rnd(0, 200); e->extInData.pan = rnd(-16384, 16384); e->extInData.delay_send = rnd(0, 100);
    e->reverb.is_active = rnd(0, 1); e->reverb.level = rnd(0, 100); e->reverb.time = rnd(0, 100); e->reverb.damping = rnd(0, 100); e->reverb.diffusion = rnd(0, 100);
    e->chorus = (chorus_data_t){rnd(0, 1), rnd(0, 100), rnd(0, 100), rnd(0, 100), {rnd(0, 100), rnd(0, 100)}, rnd(0, 100)};
    e->comp = (comp_data_t){rnd(0, 1), rnd(0, 100), rnd(0, 100), rnd(0, 100), rnd(0, COMP_DUCK_BYS - 1), {rnd(0, 100), rnd(0, 100)}, {rnd(0, 100), rnd(0, 100)}};
    e->reverb.send[0] = rnd(0, 100); e->reverb.send[1] = rnd(0, 100); e->reverb.in_send = rnd(0, 100);
    for (int k = 0; k < LFOS; k++) {
        lfo_data_t *l = &e->lfo[k];
        l->shape = rnd(0, LFO_SHAPES - 1); l->unipolar = rnd(0, 1); l->clocked = rnd(0, 1); l->hz100 = rnd(LFO_HZ_MIN, LFO_HZ_MAX); l->div = rnd(0, LFO_DIVS - 1);
        l->phase = rnd(0, LFO_PHASES - 1); l->width = rnd(1, 99); l->chance = rnd(0, 100); l->restart = rnd(0, 2); l->level = rnd(0, 100);
    }
    for (int k = 0; k < ENVS; k++)
        e->env[k] = (env_data_t){.attack = rnd(0, 10000), .decay = rnd(0, 10000), .release = rnd(0, 10000), .sustain = rnd(0, 100), .trigger = rnd(0, ENV_TRIGGERS - 1)};
    matrix_clear();
    for (int i = 2; i < MTX_SOURCES; i++) {
        const int dst = rnd(1, MTX_COUNT - 1);
        if (!dst_refused(i, i, dst) && dst != MTX_CLOCK) matrix[i].dst = dst, matrix[i].amt = rnd(-100, 100);
    }
    for (int i = MTX_SOURCES; i < MTX_ROWS; i++) {
        const int src = rnd(2, MTX_SOURCES - 1), dst = rnd(1, MTX_COUNT - 1);
        if (!dst_refused(i, src, dst) && dst != MTX_CLOCK) matrix[i] = (matrix_ui_row_t){src, dst, rnd(-100, 100)};
        else break;         // (a preset has the rows in use one after the other)
    }
    pbs_state_v0 = rnd(0, 1); pbs_state_v1 = rnd(0, 1); play_state_v0 = rnd(0, SLICE); play_state_v1 = rnd(0, SLICE);
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "dump")) return dump(argv[2]);

    CHECK(msLut[255] == 10000, "the longest envelope time is %d ms: ENV_MS_MAX", msLut[255]);

    // saved, all else changed, loaded: as it was
    initParams();
    for (int n = 0; n < 500; n++) {
        random_settings();
        remember();
        cJSON *p = buildPreset("A");
        if (n % 2) initParams(); else random_settings();
        loadParams(p);
        cJSON_Delete(p);
        for (int v = 0; v < 2; v++) was.d[v].worm.extras = data[v].worm.extras;
        const int more[4] = {pbs_state_v0, pbs_state_v1, play_state_v0, play_state_v1};
        CHECK(!memcmp(was.d, data, sizeof(data)), "a voice's settings differ after saving and loading (%d)", n);
        CHECK(!memcmp(&was.e, &effectData, sizeof(effectData)), "the effects, LFOs or envelopes differ (%d)", n);
        CHECK(!memcmp(was.m, matrix, sizeof(matrix)), "the matrix differs (%d)", n);
        CHECK(!memcmp(was.more, more, sizeof(more)) && latch[0] == data[0].trig_mode_latch && latch[1] == data[1].trig_mode_latch, "the play states differ (%d)", n);
        for (int v = 0; v < 2; v++)
            CHECK(!strcmp(was.x[v].text, menu_worm_extras[v].text) && was.x[v].mode == menu_worm_extras[v].mode &&
                  !memcmp(was.x[v].value, menu_worm_extras[v].value, worm_values(was.x[v].mode)), "the WORM's text or values differ (%d)", n);
        if (failed > 5) break;
    }

    // a new preset and one that has nothing in it: the same, but for the envelopes' rule for older presets
    initParams();
    remember();
    random_settings();
    cJSON *p = cJSON_Parse("{\"presetName\":\"E\",\"paramData\":{\"voiceParameters\":[{},{}],\"envelopes\":[]}}");
    loadParams(p);
    cJSON_Delete(p);
    for (int v = 0; v < 2; v++) was.d[v].worm.extras = data[v].worm.extras;
    CHECK(!memcmp(was.d, data, sizeof(data)) && !memcmp(&was.e, &effectData, sizeof(effectData)), "an empty preset is not as a new one");

    // whatever is in the file
    static const char *const bad[] = {"99999999", "-99999999", "", "x", "255", "-1", "1e9"};
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        random_settings();
        p = buildPreset("B");
        CHECK(set_all(p, bad[k]) > 200, "the preset has few values");
        loadParams(p);
        cJSON_Delete(p);
        in_range(bad[k]);
    }

    // from before 2026-12: distortion on or off, each voice's own envelope
    p = cJSON_Parse("{\"presetName\":\"OLD\",\"paramData\":{\"voiceParameters\":[{\"dist_active\":\"1\",\"dist_drive\":\"77\",\"adsr_active\":\"1\",\"adsr_attack\":\"30\"},{\"dist_active\":\"0\",\"adsr_active\":\"0\"}]}}");
    loadParams(p);
    cJSON_Delete(p);
    CHECK(data[0].dist_type == DIST_SOFT && data[0].dist_drive == 77 && data[1].dist_type == DIST_OFF && data[0].dist_mix == 100 && data[1].dist_mix == 100, "an older preset's distortion");
    CHECK(effectData.env[0].attack == 30 && matrix[MTX_ENVS].dst == MTX_V0_VOLUME && matrix[MTX_ENVS].amt == 100 && matrix[MTX_ENVS + 1].dst == MTX_NONE, "an older preset's envelopes");

    // what older firmware reads: the Drive in two parts, the envelope on each voice's Volume as the voice's own
    initParams();
    data[0].dist_type = DIST_WARM; data[0].dist_drive = 410; data[0].dist_level = 1;
    effectData.env[0].sustain = 60;
    matrix[MTX_ENVS + 1].dst = MTX_NONE;
    p = buildPreset("C");
    const cJSON *voices = cJSON_GetObjectItem(cJSON_GetObjectItem(p, "paramData"), "voiceParameters"), *v0 = cJSON_GetArrayItem(voices, 0);
    static const char *const kept[][2] = {{"dist_active", "1"}, {"dist_drive", "255"}, {"dist_more", "155"}, {"dist_level", "1"}, {"adsr_active", "1"}, {"adsr_sustain", "60"}};
    for (size_t k = 0; k < sizeof(kept) / sizeof(kept[0]); k++) {
        const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(v0, kept[k][0]));
        CHECK(s && !strcmp(s, kept[k][1]), "for older firmware: %s is %s, not %s", kept[k][0], s ? s : "missing", kept[k][1]);
    }
    const char *none = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(voices, 1), "adsr_active"));
    CHECK(none && !strcmp(none, "0"), "for older firmware: a voice without an envelope");
    cJSON_Delete(p);

    // connections that cannot be: left out, the others stay (CV 3 is row 2; an LFO is no clock)
    p = cJSON_Parse("{\"presetName\":\"M\",\"paramData\":{\"voiceParameters\":[{},{}],\"envelopes\":[],\"modMatrixParameters\":[{},{}],\"modMatrixMore\":[]}}");
    cJSON *own = cJSON_GetObjectItem(cJSON_GetObjectItem(p, "paramData"), "modMatrixParameters"), *more = cJSON_GetObjectItem(cJSON_GetObjectItem(p, "paramData"), "modMatrixMore");
    const int rows[][2] = {{100, MTX_V0_PAN}, {50, 5000}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {100, MTX_CLOCK}};     // CV 3 to 8, LFO 1
    const int others[][3] = {{99, 50, MTX_V0_VOLUME}, {3, 50, 5000}, {CV_JACKS + 1, 50, MTX_CLOCK}, {0, 50, MTX_V0_VOLUME}, {2, 70, MTX_V0_PAN}, {-4, 1, -1}, {3, 999, MTX_V0_VOLUME}};
    char s[3][12];
    for (size_t k = 0; k < sizeof(rows) / sizeof(rows[0]); k++) {
        cJSON *o = cJSON_CreateObject();
        for (int i = 0; i < 2; i++) snprintf(s[i], sizeof(s[i]), "%d", rows[k][i]), cJSON_AddStringToObject(o, i ? "destination" : "amount", s[i]);
        cJSON_AddItemToArray(own, o);
    }
    for (size_t k = 0; k < sizeof(others) / sizeof(others[0]); k++) {
        cJSON *o = cJSON_CreateObject();
        for (int i = 0; i < 3; i++) snprintf(s[i], sizeof(s[i]), "%d", others[k][i]), cJSON_AddStringToObject(o, i == 2 ? "destination" : i ? "amount" : "source", s[i]);
        cJSON_AddItemToArray(more, o);
    }
    loadParams(p);
    cJSON_Delete(p);
    int used = 0, right = 0;
    for (int i = 2; i < MTX_ROWS; i++) {
        used += matrix[i].dst != MTX_NONE;
        right += matrix[i].dst == MTX_V0_PAN && matrix[i].src == 2 && matrix[i].amt == 100;
        right += matrix[i].dst == MTX_V0_VOLUME && matrix[i].src == 3 && matrix[i].amt == 100;
    }
    CHECK(used == 2 && right == 2, "impossible connections: %d kept, %d of the 2 that can be", used, right);

    puts(failed ? "preset-test: FAILED" : "preset-test: ok");
    return failed != 0;
}
