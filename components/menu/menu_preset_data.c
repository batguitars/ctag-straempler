// The settings to and from a preset (JSON), their defaults, and the sounds in the slots
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "menu_priv.h"
#include "audio.h"
#include "audio_luts.h"
#include "distortion.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "fileio.h"
#include "macro_osc.h"
#include "menu_config.h"
#include "mp3.h"
#include "preset.h"
#include "tempo.h"
#include "vfilter.h"
#include "wave.h"

// slot (0, 1) = sound in an open CONFIG.JSN; false if it has no such slot
bool slot_put(cJSON *cfg, int slot, bool fs, const char *id){
    char file[96];
    cJSON *s = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cfg, "slots"), slot);
    if(s == NULL) return false;
    snprintf(file, sizeof(file), fs ? "/RAW/%s.RAW" : "/USR/%s.RAW", id);
    cJSON_DeleteItemFromObjectCaseSensitive(s, "name");
    cJSON_DeleteItemFromObjectCaseSensitive(s, "file");
    cJSON_AddStringToObject(s, "name", id);
    cJSON_AddStringToObject(s, "file", file);
    return true;
}

// The voices' sounds by a number made from their files' names (0: none known): the ones in the
// slots now, and the ones of the preset in use (for its *)
uint32_t slot_sound[2], saved_sound[2];

static uint32_t hash_more(uint32_t h, const void *p, size_t n){     // FNV-1a
    for(const uint8_t *b = p; n--; b++) h = (h ^ *b) * 16777619u;
    return h;
}

uint32_t sound_hash(const char *file){       // (the card's names have no case)
    uint32_t h = 2166136261u;
    for(; *file; file++){
        const uint8_t c = *file >= 'a' && *file <= 'z' ? *file - 32 : *file;
        h = hash_more(h, &c, 1);
    }
    return h ? h : 1;
}

void slot_sounds_read(const cJSON *cfg){
    for(int i = 0; i < 2; i++){
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cfg, "slots"), i), "file");
        slot_sound[i] = cJSON_IsString(f) ? sound_hash(f->valuestring) : 0;
    }
}

// the same on the card; false if it did not get there
bool slot_store(int slot, bool fs, const char *id){
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    bool ok = slot_put(cfg, slot, fs, id);
    if(ok){
        char *text = cJSON_Print(cfg);
        ok = text != NULL && writeJSONFile("/sdcard/CONFIG.JSN", text);
        free(text);
    }
    if(ok) slot_sounds_read(cfg);
    cJSON_Delete(cfg);
    if(ok && cfg_open != NULL) slot_put(cfg_open, slot, fs, id);
    return ok;
}

// bank names are entered with up to 8 characters, preset names with up to 12 (see the
// *_new_def_handler input menus); names read from the SD card are truncated to fit
char current_bank[BANK_NAME_SZ] =  {"DEFAULT"};
char current_preset_name[PRESET_NAME_SZ] = {"Init"};
// the settings as last loaded or saved: while they differ, the preset's name carries a *
EXT_RAM_BSS_ATTR static struct { param_data_t data[2]; effect_data_t effects; matrix_ui_row_t matrix[MTX_ROWS]; } saved_settings;

void settings_saved(void){
    memcpy(saved_settings.data, data, sizeof(data));
    memcpy(&saved_settings.effects, &effectData, sizeof(effectData));
    memcpy(saved_settings.matrix, matrix, sizeof(matrix));
    memcpy(saved_sound, slot_sound, sizeof(saved_sound));
}

// a number for all that a preset holds, as it is now
uint32_t settings_hash(void){
    uint32_t h = hash_more(2166136261u, data, sizeof(data));
    h = hash_more(h, &effectData, sizeof(effectData));
    h = hash_more(h, matrix, sizeof(matrix));
    return hash_more(h, slot_sound, sizeof(slot_sound));
}
uint32_t reset_hash;     // right after a Reset: nothing to lose, Load does not ask

int menuPresetUnsaved(void){
    return memcmp(saved_sound, slot_sound, sizeof(slot_sound)) != 0 ||
           memcmp(saved_settings.data, data, sizeof(data)) != 0 ||
           memcmp(&saved_settings.effects, &effectData, sizeof(effectData)) != 0 ||
           memcmp(saved_settings.matrix, matrix, sizeof(matrix)) != 0;
}

// Voice > Macro Osc's defaults: at start-up, on Reset Preset, and loading a preset saved
// before presets held them (that voice: Sample)
void macroDefaults(macro_osc_data_t *m){
    m->source = VOICE_SOURCE_SAMPLE;
    m->model = MACRO_OSC_DEFAULT_MODEL;
    m->harmonics = 50;
    m->timbre = 50;
    m->morph = 50;
    m->decay = 50;
    m->lpg_colour = 50;
    m->lpg = true;
    m->aux = false;     // mono: cheaper
}

void wormDefaults(int vid){
    static uint8_t loads;
    worm_data_t *w = &data[vid].worm;
    w->mode = 0;
    w->x = w->y = w->z = 50;
    w->speed = WORM_SPEED_NORMAL;
    w->once = 0;
    memset(&menu_worm_extras[vid], 0, sizeof(menu_worm_extras[vid]));
    strcpy(menu_worm_extras[vid].text, WORM_TEXT_DEFAULT);
    menu_worm_extras[vid].mode = WORM_NO_VALUES;
    menu_worm_extras[vid].load = ++loads;
    w->extras = worm_extras_set(vid, &menu_worm_extras[vid]);
}

// the LFOs, the envelopes and the matrix of a new preset: an envelope on each voice's Volume
void sourcesDefaults(void){
    matrix_clear();
    for(int k = 0; k < LFOS; k++) lfo_defaults(&effectData.lfo[k]);
    for(int k = 0; k < ENVS; k++) env_defaults(&effectData.env[k], k);
    for(int v = 0; v < 2; v++) matrix[MTX_ENVS + v] = (matrix_ui_row_t){MTX_ENVS + v, v ? MTX_V1_VOLUME : MTX_V0_VOLUME, 100};
}

// ---- a preset's values ----
// One line for each: its key in the preset, where it is, the least and the most it may be. Saving
// and loading both go by these; a new value also gets its default, in the ...Defaults functions.
// (In a preset all are strings.)
typedef struct {
    const char *key;
    uint16_t at;
    uint8_t type;
    int16_t min, max;
} value_t;
enum { V_U8, V_U16, V_I16, V_ENUM };
#define VALUE(T, key, field, min, max) {key, offsetof(T, field), \
    _Generic(((T *)0)->field, bool: V_U8, uint8_t: V_U8, uint16_t: V_U16, int16_t: V_I16, unsigned: V_ENUM), min, max}
#define VALUES(t) t, sizeof(t) / sizeof(t[0])

#define V(key, field, min, max) VALUE(param_data_t, key, field, min, max)
static const value_t voice_values[] = {     // (dist_drive, pbs_state, play_state: in buildPreset and loadParams)
    V("trig_mode_latch", trig_mode_latch, 0, 1),
    V("volume", volume, 0, 200),
    V("pan", pan, -16384, 16384),
    V("pitch", pitch, 0, 24),
    V("pitch_cv_active", pitch_cv_active, 0, 255),
    V("playback_speed", playback_speed, -16384, 16384),
    V("delay_send", delay_send, 0, 100),
    V("dist_type", dist_type, 0, DIST_TYPES - 1),
    V("dist_level", dist_level, 0, 1),
    V("dist_bits", dist_bits, 0, DIST_BITS_MAX),
    V("dist_snap", dist_snap, 0, 1),
    V("dist_mix", dist_mix, 0, 100),
    // (2026-12; the old filter_base, filter_width and filter_q are not kept)
    V("filter_is_active", filter.is_active, 0, 1),
    V("filter_type", filter.type, 0, VF_TYPES - 1),
    V("filter_slope24", filter.slope24, 0, 1),
    V("filter_cutoff", filter.cutoff, 0, 511),
    V("filter_res", filter.res, 0, 100),
    V("filter_width_oct", filter.width, 1, FILTER_WIDTH_STEPS),
    V("filter_morph", filter.morph, 0, 100),
    V("filter_track", filter.track, 0, 100),
    V("play_state_mode", play_state.mode, 0, 255),
    V("play_state_start", play_state.start, 0, 800),
    V("play_state_loop_start", play_state.loop_start, 0, 800),
    V("play_state_loop_end", play_state.loop_end, 0, 800),
    V("play_state_loop_position", play_state.loop_position, 0, 800),
    V("play_state_loop_length", play_state.loop_length, 0, 800),
};
#undef V

#define V(key, field, min, max) VALUE(macro_osc_data_t, key, field, min, max)
static const value_t macro_values[] = {     // a voice's "macro_osc"
    V("source", source, 0, VOICE_SOURCES - 1),
    V("model", model, 0, MACRO_OSC_MODELS - 1),
    V("harmonics", harmonics, 0, 100),
    V("timbre", timbre, 0, 100),
    V("morph", morph, 0, 100),
    V("decay", decay, 0, 100),
    V("lpg_colour", lpg_colour, 0, 100),
    V("lpg", lpg, 0, 1),
    V("aux", aux, 0, 1),
};
#undef V

#define V(key, field, min, max) VALUE(worm_data_t, key, field, min, max)
static const value_t worm_data_values[] = {     // a voice's "worm" (and menuWormJson's)
    V("mode", mode, 0, WORM_MODES - 1),
    V("x", x, 0, 100),
    V("y", y, 0, 100),
    V("z", z, 0, 100),
    V("speed", speed, 0, 100),
};
#undef V

#define V(key, field, min, max) VALUE(effect_data_t, key, field, min, max)
static const value_t effect_values[] = {    // "effectsParameters"
    V("delay_is_active", delay.is_active, 0, 1),
    V("delay_time", delay.time, 0, 1500),
    V("delay_note", delay.note, 0, TEMPO_NOTES - 1),
    V("tempo_bpm", tempo_bpm, TEMPO_MIN, TEMPO_MAX),
    V("delay_pan", delay.pan, 0, 128),
    V("delay_mode", delay.mode, 0, 1),
    V("delay_feedback", delay.feedback, 0, 100),
    V("delay_volume", delay.volume, 0, 200),
    V("extin_is_active", extInData.is_active, 0, 1),
    V("extin_volume", extInData.volume, 0, 200),
    V("extin_pan", extInData.pan, -16384, 16384),
    V("extin_delay_send", extInData.delay_send, 0, 100),
    V("reverb_is_active", reverb.is_active, 0, 1),
    V("reverb_level", reverb.level, 0, 100),
    V("reverb_time", reverb.time, 0, 100),
    V("reverb_damping", reverb.damping, 0, 100),
    V("reverb_diffusion", reverb.diffusion, 0, 100),
    V("reverb_send_v1", reverb.send[0], 0, 100),
    V("reverb_send_v2", reverb.send[1], 0, 100),
    V("reverb_send_in", reverb.in_send, 0, 100),
    V("comp_is_active", comp.is_active, 0, 1),
    V("comp_amount", comp.amount, 0, 100),
    V("comp_mix", comp.mix, 0, 100),
    V("comp_duck", comp.duck, 0, 100),
    V("comp_duck_by", comp.duck_by, 0, COMP_DUCK_BYS - 1),
    V("comp_v1_amount", comp.voice_amount[0], 0, 100),
    V("comp_v1_mix", comp.voice_mix[0], 0, 100),
    V("comp_v2_amount", comp.voice_amount[1], 0, 100),
    V("comp_v2_mix", comp.voice_mix[1], 0, 100),
    V("chorus_is_active", chorus.is_active, 0, 1),
    V("chorus_rate", chorus.rate, 0, 100),
    V("chorus_depth", chorus.depth, 0, 100),
    V("chorus_width", chorus.width, 0, 100),
    V("chorus_send_v1", chorus.send[0], 0, 100),
    V("chorus_send_v2", chorus.send[1], 0, 100),
    V("chorus_send_in", chorus.in_send, 0, 100),
};
#undef V

#define V(key, field, min, max) VALUE(lfo_data_t, key, field, min, max)
static const value_t lfo_values[] = {       // each of "lfos" (and its "phase", in degrees)
    V("shape", shape, 0, LFO_SHAPES - 1),
    V("unipolar", unipolar, 0, 1),
    V("clocked", clocked, 0, 1),
    V("hz100", hz100, LFO_HZ_MIN, LFO_HZ_MAX),
    V("div", div, 0, LFO_DIVS - 1),
    V("width", width, 1, 99),
    V("probability", chance, 0, 100),
    V("restart", restart, 0, 2),
    V("level", level, 0, 100),
};
#undef V

#define ENV_MS_MAX 10000    // msLut's last
#define V(key, field, min, max) VALUE(env_data_t, key, field, min, max)
static const value_t env_values[] = {       // each of "envelopes"
    V("attack", attack, 0, ENV_MS_MAX),
    V("decay", decay, 0, ENV_MS_MAX),
    V("sustain", sustain, 0, 100),
    V("release", release, 0, ENV_MS_MAX),
    V("trigger", trigger, 0, ENV_TRIGGERS - 1),
};
#undef V

static void put(cJSON *o, const char *key, int v){
    char buf[12];
    cJSON_AddItemToObject(o, key, cJSON_CreateString(itoa(v, buf, 10)));
}

static void values_save(cJSON *o, const value_t *v, int n, const void *data){
    for(; n--; v++){
        const void *p = (const char *)data + v->at;
        put(o, v->key, v->type == V_U8 ? *(const uint8_t *)p : v->type == V_U16 ? *(const uint16_t *)p :
                       v->type == V_I16 ? *(const int16_t *)p : (int)*(const unsigned *)p);
    }
}

// a preset's value as a number, whatever is in the file: held to min..max, def when it is
// missing or not a number (a damaged or hand-edited bank must not stop the module starting)
static int presetInt(const cJSON *v, int min, int max, int def){
    long n;
    if(cJSON_IsString(v) && v->valuestring){
        char *end;
        n = strtol(v->valuestring, &end, 10);
        if(end == v->valuestring) return def;
    }else if(cJSON_IsNumber(v)) n = v->valueint;
    else return def;
    return n < min ? min : (n > max ? max : n);
}

// the value of that name in o, held to 0..max (o may be missing too)
static int macroJsonInt(const cJSON *o, const char *key, int max, int def){
    return presetInt(cJSON_GetObjectItemCaseSensitive(o, key), 0, max, def);
}

// those that are missing keep what is there: the defaults (o may be missing too)
static void values_load(const cJSON *o, const value_t *v, int n, void *data){
    for(; n--; v++){
        void *p = (char *)data + v->at;
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, v->key);
        switch(v->type){
            case V_U8: *(uint8_t *)p = presetInt(j, v->min, v->max, *(uint8_t *)p); break;
            case V_U16: *(uint16_t *)p = presetInt(j, v->min, v->max, *(uint16_t *)p); break;
            case V_I16: *(int16_t *)p = presetInt(j, v->min, v->max, *(int16_t *)p); break;
            default: *(unsigned *)p = presetInt(j, v->min, v->max, *(unsigned *)p); break;
        }
    }
}

// a voice's settings but its Macro Osc and WORM; the effects' and the tempo. (New preset, and what
// a loaded one does not have)
static void voiceDefaults(int vid){
    param_data_t *d = &data[vid];
    d->trig_mode_latch = false;
    d->volume = 100;
    d->pan = 0;                     // Q2.14: -16384 left, 16384 right
    d->pitch = 12;                  // shifted: 12 is none
    d->pitch_cv_active = PITCH_CV_OFF;
    d->playback_speed = 16384;      // Q2.14: 1
    d->dist_drive = 0;
    d->dist_type = DIST_OFF;
    d->dist_level = false;
    d->dist_bits = 0;
    d->dist_snap = false;
    d->dist_mix = 100;
    d->delay_send = 0;
    filterDefaults(&d->filter);
    d->play_state.mode = SINGLE;
    d->play_state.start = 0;        // Q13.3 percent: 800 is 100 %
    d->play_state.loop_start = 0;
    d->play_state.loop_end = 800;
    d->play_state.loop_position = 0;
    d->play_state.loop_length = 800;
}

static void effectsDefaults(void){
    effectData.delay.is_active = 0;
    effectData.delay.mode = 0;
    effectData.delay.time = 250;        // ms
    effectData.delay.note = TEMPO_NOTE_OFF;
    effectData.tempo_bpm = TEMPO_DEFAULT;
    effectData.delay.pan = 64;          // centre
    effectData.delay.feedback = 32;     // percent
    effectData.delay.volume = 50;
    effectData.extInData.is_active = 0;
    effectData.extInData.volume = 100;
    effectData.extInData.pan = 0;       // centre
    effectData.extInData.delay_send = 0;
    reverbDefaults(&effectData.reverb);
    compDefaults(&effectData.comp);
    chorusDefaults(&effectData.chorus);
}

void initParams(){
    sourcesDefaults();
    for(int i = 0; i < 2; i++){
        voiceDefaults(i);
        disableTrigModeLatch(i);
        macroDefaults(&data[i].macro);
        wormDefaults(i);
    }
    pbs_state_v0 = pbs_state_v1 = 1;
    play_state_v0 = play_state_v1 = SINGLE;
    effectsDefaults();

    //Init Audio-Thread params via. queue
    xQueueOverwrite(v1_queue, (void*) &data[1]);
    xQueueOverwrite(v0_queue, (void*) &data[0]);
    xQueueOverwrite(eff_queue, &effectData);
    xQueueOverwrite(playbackspeed_state_queue_v0, (void*)&pbs_state_v0);
    xQueueOverwrite(playbackspeed_state_queue_v1, (void*)&pbs_state_v1);
    xQueueOverwrite(mode_queue_v0, (void*)&data[0].play_state);
    xQueueOverwrite(mode_queue_v1, (void*)&data[1].play_state);

    send_matrix();
}

// its text, and the values if any were edited: a string, two hex digits each
void menuWormJson(int vid, cJSON *o){
    const worm_extras_t *e = &menu_worm_extras[vid ? 1 : 0];
    put(o, "once", data[vid ? 1 : 0].worm.once ? 1 : 0);
    cJSON_AddItemToObject(o, "text", cJSON_CreateString(e->text));
    const int n = worm_values(e->mode);
    if(!n) return;
    EXT_RAM_BSS_ATTR static char hex[2 * WORM_VALUES + 1];
    for(int i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", e->value[i]);
    put(o, "values_mode", e->mode);
    cJSON_AddItemToObject(o, "values", cJSON_CreateString(hex));
}

static int hexDigit(char c){
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static void wormFromJson(const cJSON *voice, int vid){
    worm_data_t *w = &data[vid].worm;
    wormDefaults(vid);
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(voice, "worm");
    if(!cJSON_IsObject(o)) return;
    values_load(o, VALUES(worm_data_values), w);
    w->once = macroJsonInt(o, "once", 1, w->once);
    worm_extras_t *e = &menu_worm_extras[vid];
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "text");
    if(cJSON_IsString(v)) wormSetText(vid, v->valuestring);
    v = cJSON_GetObjectItemCaseSensitive(o, "values");
    const int m = macroJsonInt(o, "values_mode", 255, WORM_NO_VALUES), n = worm_values(m);
    if(n && cJSON_IsString(v)){
        e->mode = m;
        const char *s = v->valuestring;
        for(int i = 0; i < n; i++){         // (too short or damaged: what the mode starts with)
            const int hi = *s ? hexDigit(*s++) : -1, lo = *s ? hexDigit(*s++) : -1, x = hi * 16 + lo;
            e->value[i] = hi < 0 || lo < 0 || x > 100 ? WORM_VALUE_DEFAULT : x;
        }
    }
    w->extras = worm_extras_set(vid, e);
}

// a voice's own envelope, of a preset without "envelopes" (from before 2026-12-26); false: it had it off
static bool envFromVoice(const cJSON *voice, env_data_t *d){
    d->attack = macroJsonInt(voice, "adsr_attack", msLut[255], msLut[112]);
    d->decay = macroJsonInt(voice, "adsr_decay", msLut[255], msLut[138]);
    d->sustain = macroJsonInt(voice, "adsr_sustain", 100, 100);
    d->release = macroJsonInt(voice, "adsr_release", msLut[255], msLut[192]);
    return macroJsonInt(voice, "adsr_active", 1, 1);
}

cJSON* buildPreset(const char* name){
    cJSON *preset = cJSON_CreateObject();

    //add name
    cJSON* presetName =  cJSON_CreateString(name);
    cJSON_AddItemToObject(preset, "presetName", presetName);

    cJSON *paramData = cJSON_CreateObject();
    cJSON_AddItemToObject(preset, "paramData", paramData);
    cJSON *voiceParamArray = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "voiceParameters", voiceParamArray);

    for(int i=0; i<2; i++){
        cJSON* paramObject = cJSON_CreateObject();
        values_save(paramObject, VALUES(voice_values), &data[i]);
        put(paramObject, "pbs_state", i ? pbs_state_v1 : pbs_state_v0);
        put(paramObject, "play_state", i ? play_state_v1 : play_state_v0);
        // dist_drive and dist_active as ever (255 at most: older firmware reads a table of 256
        // with it), the rest in a key of its own
        const int drive = data[i].dist_drive;
        put(paramObject, "dist_drive", drive > 255 ? 255 : drive);
        put(paramObject, "dist_more", drive > 255 ? drive - 255 : 0);
        put(paramObject, "dist_active", data[i].dist_type != DIST_OFF);

        cJSON *o = cJSON_CreateObject();
        cJSON_AddItemToObject(paramObject, "macro_osc", o);
        values_save(o, VALUES(macro_values), &data[i].macro);
        o = cJSON_CreateObject();
        cJSON_AddItemToObject(paramObject, "worm", o);
        values_save(o, VALUES(worm_data_values), &data[i].worm);
        menuWormJson(i, o);
        // the envelope on its volume as firmware 0.2 and older has it, a voice's own; this one reads "envelopes" below
        int n;
        const int k = voice_env(i, &n);
        const env_data_t *e = &effectData.env[k < 0 ? i : k];
        put(paramObject, "adsr_attack", e->attack);
        put(paramObject, "adsr_decay", e->decay);
        put(paramObject, "adsr_sustain", e->sustain);
        put(paramObject, "adsr_release", e->release);
        put(paramObject, "adsr_active", k >= 0);

        cJSON_AddItemToArray(voiceParamArray, paramObject);
    }

    cJSON *efx = cJSON_CreateObject();
    cJSON_AddItemToObject(paramData, "effectsParameters", efx);

    values_save(efx, VALUES(effect_values), &effectData);

    // the LFOs
    cJSON *lfos = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "lfos", lfos);
    for(int k = 0; k < LFOS; k++){
        cJSON *o = cJSON_CreateObject();
        values_save(o, VALUES(lfo_values), &effectData.lfo[k]);
        put(o, "phase", effectData.lfo[k].phase * LFO_PHASE_DEG);
        cJSON_AddItemToArray(lfos, o);
    }

    // the envelopes (until 2026-12-26 each voice had its own: envFromVoice)
    cJSON *envs = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "envelopes", envs);
    for(int k = 0; k < ENVS; k++){
        cJSON *o = cJSON_CreateObject();
        values_save(o, VALUES(env_values), &effectData.env[k]);
        cJSON_AddItemToArray(envs, o);
    }

    cJSON *modMatrixArray = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "modMatrixParameters", modMatrixArray);
    for(int i = 0; i < MTX_SOURCES; i++)       // (older firmware takes the first 8, the CVs)
    {
        cJSON* matrixObject = cJSON_CreateObject();
        put(matrixObject, "amount", matrix[i].amt);
        put(matrixObject, "destination", matrix[i].dst);
        cJSON_AddItemToArray(modMatrixArray, matrixObject);
    }
    // what a source moves beside its own row's (firmware before 2026-12-25 does not know them)
    cJSON *more = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "modMatrixMore", more);
    for(int i = MTX_SOURCES; i < MTX_ROWS; i++){
        if(matrix[i].dst == MTX_NONE) continue;
        cJSON *o = cJSON_CreateObject();
        put(o, "source", matrix[i].src);
        put(o, "amount", matrix[i].amt);
        put(o, "destination", matrix[i].dst);
        cJSON_AddItemToArray(more, o);
    }

    // the voices' sounds, as in CONFIG.JSN's slots (firmware before 2026-12-23 ignores them)
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *sounds = cJSON_DetachItemFromObjectCaseSensitive(cfg, "slots");
    cJSON_Delete(cfg);
    if(cJSON_IsArray(sounds)) cJSON_AddItemToObject(preset, "sounds", sounds);
    else cJSON_Delete(sounds);
    return preset;
}

static const char *preset_sound(const cJSON *preset, int i){       // its file, NULL: none (an older preset)
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(preset, "sounds"), i), "file");
    return cJSON_IsString(f) && f->valuestring[0] ? f->valuestring : NULL;
}

// a preset's sounds into the slots, those that differ. A sound that is not on the card (or an
// MP3 still to be decoded) leaves the voice its sound: missing gets its bit and name its name
bool load_sounds(const cJSON *preset, int *missing, char *name, size_t name_sz){
    *missing = 0;
    if(preset_sound(preset, 0) == NULL && preset_sound(preset, 1) == NULL) return true;
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    bool changed = false, ok = cfg != NULL;
    for(int i = 0; i < 2 && ok; i++){
        const char *file = preset_sound(preset, i);
        if(file == NULL || sound_hash(file) == slot_sound[i]) continue;
        const bool fs = strncasecmp(file, "/RAW/", 5) == 0;
        const size_t n = strlen(file);
        char id[USR_NAME_MAX + 1] = "", path[96];
        if((fs || strncasecmp(file, "/USR/", 5) == 0) && n > 9 && n - 9 < sizeof(id)) snprintf(id, sizeof(id), "%.*s", (int)(n - 9), file + 5);
        snprintf(path, sizeof(path), "/sdcard%s", file);
        if(id[0] == 0 || !fileExists(path) || (fs && mp3NeedsConversion(id))){
            ESP_LOGW("PRESET", "Voice %d: %s is not there", i, file);
            *missing |= 1 << i;
            snprintf(name, name_sz, "%s", id[0] ? id : file);
            continue;
        }
        if(slot_put(cfg, i, fs, id)) changed = true;
        if(cfg_open != NULL) slot_put(cfg_open, i, fs, id);
    }
    if(changed){
        char *text = cJSON_Print(cfg);
        ok = text != NULL && writeJSONFile("/sdcard/CONFIG.JSN", text);
        free(text);
        if(ok){
            slot_sounds_read(cfg);
            assignAudioFiles();         // (opens only those that changed)
        }
    }
    cJSON_Delete(cfg);
    return ok;
}

void loadParams(cJSON* preset){

    //Get param data 
    cJSON *paramData = cJSON_GetObjectItemCaseSensitive(preset, "paramData");
    if(paramData == NULL){
        ESP_LOGE("PRESET", "Couldn't fetch paramData from preset");
        return;
    } 

    //Get presetName
    cJSON *nameObject = cJSON_GetObjectItemCaseSensitive(preset, "presetName");
    if(nameObject == NULL){
        ESP_LOGE("PRESET", "Couldn't fetch nameObject from preset");
        return;
    } 
    snprintf(current_preset_name, sizeof(current_preset_name), "%s", cJSON_IsString(nameObject) ? nameObject->valuestring : "");

    //Get voice param data
    cJSON *paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "voiceParameters");
    if(paramObject == NULL){
        ESP_LOGE("PRESET", "Couldn't fetch paramObject from preset");
        return;
    } 

    for(int i=0; i<2; i++){
        cJSON *voiceParams = cJSON_GetArrayItem(paramObject, i);
        voiceDefaults(i);
        // (before 2026-12-20: on or off only, which is Soft)
        if(macroJsonInt(voiceParams, "dist_active", 1, 0)) data[i].dist_type = DIST_SOFT;
        values_load(voiceParams, VALUES(voice_values), &data[i]);
        data[i].dist_drive = macroJsonInt(voiceParams, "dist_drive", 255, 0) + macroJsonInt(voiceParams, "dist_more", DIST_DRIVE_MAX - 255, 0);
        if(data[i].pitch_cv_active >= PITCH_CV_MODES) data[i].pitch_cv_active = PITCH_CV_SEMITONES;
        if(data[i].play_state.mode > SLICE) data[i].play_state.mode = SINGLE;   // a damaged preset
        if(data[i].trig_mode_latch) enableTrigModeLatch(i);
        else disableTrigModeLatch(i);
        if(i){
            pbs_state_v1 = macroJsonInt(voiceParams, "pbs_state", 1, 1);
            play_state_v1 = macroJsonInt(voiceParams, "play_state", SLICE, SINGLE);
        }else{
            pbs_state_v0 = macroJsonInt(voiceParams, "pbs_state", 1, 1);
            play_state_v0 = macroJsonInt(voiceParams, "play_state", SLICE, SINGLE);
        }
        macroDefaults(&data[i].macro);
        values_load(cJSON_GetObjectItemCaseSensitive(voiceParams, "macro_osc"), VALUES(macro_values), &data[i].macro);
        wormFromJson(voiceParams, i);
    }

    // the effects and the tempo
    effectsDefaults();
    values_load(cJSON_GetObjectItemCaseSensitive(paramData, "effectsParameters"), VALUES(effect_values), &effectData);

    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "lfos");
    for(int k = 0; k < LFOS; k++){              // (a preset without them: as new)
        const cJSON *o = cJSON_GetArrayItem(paramObject, k);
        lfo_data_t *d = &effectData.lfo[k];
        lfo_defaults(d);
        values_load(o, VALUES(lfo_values), d);
        d->phase = presetInt(cJSON_GetObjectItemCaseSensitive(o, "phase"), 0, 360 - LFO_PHASE_DEG, 0) / LFO_PHASE_DEG;
    }

    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "envelopes");
    for(int k = 0; k < ENVS; k++){
        env_defaults(&effectData.env[k], k);
        values_load(cJSON_GetArrayItem(paramObject, k), VALUES(env_values), &effectData.env[k]);
    }

    paramObject = cJSON_GetObjectItemCaseSensitive(paramData,"modMatrixParameters");
    matrix_clear();
    for(int i = 0; i < MTX_SOURCES; i++)
    {
        cJSON *matrixParams = cJSON_GetArrayItem(paramObject, i);
        matrix[i].amt = presetInt(cJSON_GetObjectItemCaseSensitive(matrixParams, "amount"), i < 2 ? 0 : -100, 100, 0);
        // rows 1 and 2 are the voices' pitch (matrix_clear)
        const int dst = presetInt(cJSON_GetObjectItemCaseSensitive(matrixParams, "destination"), 0, MTX_COUNT, MTX_NONE);
        if(i >= 2 && dst < MTX_COUNT && !dst_refused(i, i, dst) && !(i >= CV_JACKS && dst == MTX_CLOCK)) matrix[i].dst = dst;
    }
    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "modMatrixMore");
    for(int i = MTX_SOURCES; i < MTX_ROWS; i++){
        cJSON *o = cJSON_GetArrayItem(paramObject, i - MTX_SOURCES);
        const int src = presetInt(cJSON_GetObjectItemCaseSensitive(o, "source"), 0, MTX_SOURCES, 0);
        const int dst = presetInt(cJSON_GetObjectItemCaseSensitive(o, "destination"), 0, MTX_COUNT, MTX_NONE);
        if(src < 2 || src >= MTX_SOURCES || dst == MTX_NONE || dst >= MTX_COUNT || dst_refused(i, src, dst) || (src >= CV_JACKS && dst == MTX_CLOCK)) continue;
        matrix[i] = (matrix_ui_row_t){src, dst, presetInt(cJSON_GetObjectItemCaseSensitive(o, "amount"), -100, 100, 0)};
    }

    // a preset with an envelope for each voice: Envelopes 1 and 2 on their volumes
    if(!cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(paramData, "envelopes")))
        for(int v = 0; v < 2; v++)
            if(envFromVoice(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(paramData, "voiceParameters"), v), &effectData.env[v]))
                matrix[MTX_ENVS + v] = (matrix_ui_row_t){MTX_ENVS + v, v ? MTX_V1_VOLUME : MTX_V0_VOLUME, 100};
    audioVoicesAnew();

    //pass param data to audio thread
    xQueueOverwrite(v1_queue, (void*) &data[1]);
    xQueueOverwrite(v0_queue, (void*) &data[0]);
    xQueueOverwrite(eff_queue, &effectData);
    xQueueOverwrite(playbackspeed_state_queue_v0, (void*)&pbs_state_v0);
    xQueueOverwrite(playbackspeed_state_queue_v1, (void*)&pbs_state_v1);
    xQueueOverwrite(mode_queue_v0, (void*)&data[0].play_state);
    xQueueOverwrite(mode_queue_v1, (void*)&data[1].play_state);

    send_matrix();

    settings_saved();
    // (at the start the slots keep what they had: another sound than the preset's shows as unsaved)
    for(int i = 0; i < 2; i++) if(preset_sound(preset, i) != NULL) saved_sound[i] = sound_hash(preset_sound(preset, i));
    //ESP_LOGI("UI", "Successfully loaded preset data");
}

void initParamsFromPreset(char* presetName, char* bankName){
    cJSON *root = NULL, *bank = NULL, *preset = NULL;
    if(strcasecmp(bankName, "") == 0){    
        //bankName is empty, get first available bank and load preset at index 0        
        list_t* file_list = read_banks();
        list_item_t *first = list_get_item(file_list, 0);
        if(first != NULL) snprintf(bankName, BANK_NAME_SZ, "%s", (char*)first->value);
        list_free(file_list);
    }
    root = getBankRoot(bankName);
    if(root != NULL)bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
    else ESP_LOGE("MENU", "Error loading bank from file");
    if(bank != NULL){
        if(strcmp(presetName, "") == 0){
            preset = cJSON_GetArrayItem(bank, 0);   
            //getting preset at index 0        
            cJSON *pn = cJSON_GetObjectItemCaseSensitive(preset, "presetName");
            if(cJSON_IsString(pn)) snprintf(presetName, PRESET_NAME_SZ, "%s", pn->valuestring);
            savePresetConfig(presetName, bankName);
        }
        //getPresetByName returns detached object, make sure to free, else memory leak
        preset = getPresetByName(presetName, root);         
        if(preset != NULL){
            loadParams(preset);
            cJSON_Delete(preset);
        }else ESP_LOGE("MENU", "Error preset from bank");
    }else ESP_LOGE("MENU", "Error loading bank");
    cJSON_Delete(root);
}
