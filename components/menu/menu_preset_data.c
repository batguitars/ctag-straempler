// The settings to and from a preset (JSON), their defaults, and the sounds in the slots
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

void initParams(){
    sourcesDefaults();

    //Init Volume, Pitch & Delay parameter
    for(int i = 0; i < 2; i++)
    {
        data[i].trig_mode_latch = false;
        disableTrigModeLatch(i);
        data[i].volume = 100;               
        data[i].pan = 0;                    //Q2.14 -1.0 = -16384  +1.0 = 16384 -100 = 100L; 100 = 100R; 0 = C
        data[i].pitch = 12;                 //Shifted +12
        data[i].pitch_cv_active = 0;        //0 = OFF, 1 = ON
        data[i].playback_speed = 16384;       //-1/1
        if(i){
            pbs_state_v1 = 1;
            play_state_v1 = SINGLE;
        }
        else{
            pbs_state_v0 = 1;
            play_state_v0 = SINGLE;
        }
        data[i].dist_drive = 0;            
        data[i].dist_type = DIST_OFF;
        data[i].dist_level = false;
        data[i].dist_bits = 0;
        data[i].dist_snap = false;
        data[i].delay_send = 0;
        filterDefaults(&data[i].filter);
        data[i].play_state.mode = SINGLE;     // 0 = SINGLE, 1 = LOOP, 2 = PIPO
        data[i].play_state.start = 0;       // 0 = 0%, 800 = 100% Q13.3, INCR: 0.125
        data[i].play_state.loop_start = 0;  // 0 = 0%, 800 = 100% Q13.3, INCR: 0.125
        data[i].play_state.loop_end = 800;  // 0 = 0%, 800 = 100% Q13.3, INCR: 0.125
        data[i].play_state.loop_position = 0;
        data[i].play_state.loop_length = data[i].play_state.loop_end - data[i].play_state.loop_start;
        macroDefaults(&data[i].macro);
        wormDefaults(i);

    }

    effectData.delay.is_active = 0;         //0 = OFF, 1 = ON
    effectData.delay.mode = 0;
    effectData.delay.time = 250; // 0 - 1000ms
    effectData.delay.note = TEMPO_NOTE_OFF;
    effectData.tempo_bpm = TEMPO_DEFAULT;
    effectData.delay.pan = 64;  // center
    effectData.delay.feedback = 32;    // percent
    effectData.delay.volume = 50;      // percent

    effectData.extInData.is_active = 0;    // default values ext in off
    effectData.extInData.volume = 100;     // percent
    effectData.extInData.pan = 0;         // center
    effectData.extInData.delay_send = 0;   // don't send anything into delay
    reverbDefaults(&effectData.reverb);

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

// a voice's Macro Osc settings in a preset ("macro_osc": strings, as the other values)
static void macroToJson(cJSON *voice, const macro_osc_data_t *m){
    char buf[12];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(voice, "macro_osc", o);
    cJSON_AddItemToObject(o, "source", cJSON_CreateString(itoa(m->source, buf, 10)));
    cJSON_AddItemToObject(o, "model", cJSON_CreateString(itoa(m->model, buf, 10)));
    cJSON_AddItemToObject(o, "harmonics", cJSON_CreateString(itoa(m->harmonics, buf, 10)));
    cJSON_AddItemToObject(o, "timbre", cJSON_CreateString(itoa(m->timbre, buf, 10)));
    cJSON_AddItemToObject(o, "morph", cJSON_CreateString(itoa(m->morph, buf, 10)));
    cJSON_AddItemToObject(o, "decay", cJSON_CreateString(itoa(m->decay, buf, 10)));
    cJSON_AddItemToObject(o, "lpg_colour", cJSON_CreateString(itoa(m->lpg_colour, buf, 10)));
    cJSON_AddItemToObject(o, "lpg", cJSON_CreateString(itoa(m->lpg, buf, 10)));
    cJSON_AddItemToObject(o, "aux", cJSON_CreateString(itoa(m->aux, buf, 10)));
}

// its text, and the values if any were edited: a string, two hex digits each
void menuWormJson(int vid, cJSON *o){
    const worm_extras_t *e = &menu_worm_extras[vid ? 1 : 0];
    cJSON_AddItemToObject(o, "once", cJSON_CreateString(data[vid ? 1 : 0].worm.once ? "1" : "0"));
    cJSON_AddItemToObject(o, "text", cJSON_CreateString(e->text));
    const int n = worm_values(e->mode);
    if(!n) return;
    char buf[12];
    EXT_RAM_BSS_ATTR static char hex[2 * WORM_VALUES + 1];
    for(int i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", e->value[i]);
    cJSON_AddItemToObject(o, "values_mode", cJSON_CreateString(itoa(e->mode, buf, 10)));
    cJSON_AddItemToObject(o, "values", cJSON_CreateString(hex));
}

// the WORM's ("worm"), the same way
static void wormToJson(cJSON *voice, int vid){
    const worm_data_t *w = &data[vid].worm;
    char buf[12];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(voice, "worm", o);
    cJSON_AddItemToObject(o, "mode", cJSON_CreateString(itoa(w->mode, buf, 10)));
    cJSON_AddItemToObject(o, "x", cJSON_CreateString(itoa(w->x, buf, 10)));
    cJSON_AddItemToObject(o, "y", cJSON_CreateString(itoa(w->y, buf, 10)));
    cJSON_AddItemToObject(o, "z", cJSON_CreateString(itoa(w->z, buf, 10)));
    cJSON_AddItemToObject(o, "speed", cJSON_CreateString(itoa(w->speed, buf, 10)));
    menuWormJson(vid, o);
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

static void macroFromJson(const cJSON *voice, macro_osc_data_t *m){
    macroDefaults(m);
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(voice, "macro_osc");
    if(!cJSON_IsObject(o)) return;      // saved before presets held them: the defaults
    m->source = macroJsonInt(o, "source", VOICE_SOURCES - 1, m->source);
    m->model = macroJsonInt(o, "model", MACRO_OSC_MODELS - 1, m->model);
    m->harmonics = macroJsonInt(o, "harmonics", 100, m->harmonics);
    m->timbre = macroJsonInt(o, "timbre", 100, m->timbre);
    m->morph = macroJsonInt(o, "morph", 100, m->morph);
    m->decay = macroJsonInt(o, "decay", 100, m->decay);
    m->lpg_colour = macroJsonInt(o, "lpg_colour", 100, m->lpg_colour);
    m->lpg = macroJsonInt(o, "lpg", 1, m->lpg);
    m->aux = macroJsonInt(o, "aux", 1, m->aux);
}

static int hexDigit(char c){
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static void wormFromJson(const cJSON *voice, int vid){
    worm_data_t *w = &data[vid].worm;
    wormDefaults(vid);
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(voice, "worm");
    if(!cJSON_IsObject(o)) return;
    w->mode = macroJsonInt(o, "mode", WORM_MODES - 1, w->mode);
    w->x = macroJsonInt(o, "x", 100, w->x);
    w->y = macroJsonInt(o, "y", 100, w->y);
    w->z = macroJsonInt(o, "z", 100, w->z);
    w->speed = macroJsonInt(o, "speed", 100, w->speed);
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
    char buf[20];
    cJSON *val;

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
        val = cJSON_CreateString (itoa((int)data[i].trig_mode_latch, buf, 10));
        cJSON_AddItemToObject(paramObject, "trig_mode_latch", val); 
        val = cJSON_CreateString (itoa(data[i].volume, buf, 10));
        cJSON_AddItemToObject(paramObject, "volume", val);  
        val = cJSON_CreateString (itoa(data[i].pan, buf, 10));
        cJSON_AddItemToObject(paramObject, "pan", val);
        val = cJSON_CreateString (itoa(data[i].pitch, buf, 10));
        cJSON_AddItemToObject(paramObject, "pitch", val);
        val = cJSON_CreateString (itoa(data[i].pitch_cv_active, buf, 10));
        cJSON_AddItemToObject(paramObject, "pitch_cv_active", val);
        val = cJSON_CreateString (itoa(data[i].playback_speed, buf, 10));
        cJSON_AddItemToObject(paramObject, "playback_speed", val);
        val = cJSON_CreateString (itoa(data[i].delay_send, buf, 10));
        cJSON_AddItemToObject(paramObject, "delay_send", val);
        if(i){
            val = cJSON_CreateString (itoa(pbs_state_v1, buf, 10));
            cJSON_AddItemToObject(paramObject, "pbs_state", val);
            val = cJSON_CreateString (itoa(play_state_v1, buf, 10));
            cJSON_AddItemToObject(paramObject, "play_state", val);
        }else{
            val = cJSON_CreateString (itoa(pbs_state_v0, buf, 10));
            cJSON_AddItemToObject(paramObject, "pbs_state", val);
            val = cJSON_CreateString (itoa(play_state_v0, buf, 10));
            cJSON_AddItemToObject(paramObject, "play_state", val);
        }
        // dist_drive and dist_active as ever (255 at most: older firmware reads a table of 256
        // with it), the rest in keys of its own
        cJSON_AddItemToObject(paramObject, "dist_drive", cJSON_CreateString(itoa(data[i].dist_drive > 255 ? 255 : data[i].dist_drive, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_active", cJSON_CreateString(itoa(data[i].dist_type != DIST_OFF, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_type", cJSON_CreateString(itoa(data[i].dist_type, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_more", cJSON_CreateString(itoa(data[i].dist_drive > 255 ? data[i].dist_drive - 255 : 0, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_level", cJSON_CreateString(itoa(data[i].dist_level, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_bits", cJSON_CreateString(itoa(data[i].dist_bits, buf, 10)));
        cJSON_AddItemToObject(paramObject, "dist_snap", cJSON_CreateString(itoa(data[i].dist_snap, buf, 10)));
        // the filter (2026-12; the old filter_base, filter_width and filter_q are not kept)
        cJSON_AddItemToObject(paramObject, "filter_is_active", cJSON_CreateString(itoa(data[i].filter.is_active, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_type", cJSON_CreateString(itoa(data[i].filter.type, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_slope24", cJSON_CreateString(itoa(data[i].filter.slope24, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_cutoff", cJSON_CreateString(itoa(data[i].filter.cutoff, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_res", cJSON_CreateString(itoa(data[i].filter.res, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_width_oct", cJSON_CreateString(itoa(data[i].filter.width, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_morph", cJSON_CreateString(itoa(data[i].filter.morph, buf, 10)));
        cJSON_AddItemToObject(paramObject, "filter_track", cJSON_CreateString(itoa(data[i].filter.track, buf, 10)));
        val = cJSON_CreateString (itoa(data[i].play_state.mode, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_mode", val);
        val = cJSON_CreateString (itoa(data[i].play_state.start, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_start", val);
        val = cJSON_CreateString (itoa(data[i].play_state.loop_start, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_start", val);
        val = cJSON_CreateString (itoa(data[i].play_state.loop_end, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_end", val);
        val = cJSON_CreateString (itoa(data[i].play_state.loop_position, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_position", val);
        val = cJSON_CreateString (itoa(data[i].play_state.loop_length, buf, 10));
        cJSON_AddItemToObject(paramObject, "play_state_loop_length", val);
        macroToJson(paramObject, &data[i].macro);
        wormToJson(paramObject, i);
        // the envelope on its volume as firmware 0.2 and older has it, a voice's own; this one reads "envelopes" below
        int n;
        const int k = voice_env(i, &n);
        const env_data_t *e = &effectData.env[k < 0 ? i : k];
        const struct { const char *key; int v; } ak[] = {{"adsr_attack", e->attack}, {"adsr_decay", e->decay}, {"adsr_sustain", e->sustain}, {"adsr_release", e->release}, {"adsr_active", k >= 0}};
        for(size_t a = 0; a < sizeof(ak) / sizeof(ak[0]); a++) cJSON_AddItemToObject(paramObject, ak[a].key, cJSON_CreateString(itoa(ak[a].v, buf, 10)));

        cJSON_AddItemToArray(voiceParamArray, paramObject);
    }

    cJSON *efx = cJSON_CreateObject();
    cJSON_AddItemToObject(paramData, "effectsParameters", efx);

    //delay parameters
    val = cJSON_CreateString (itoa(effectData.delay.is_active, buf, 10));
    cJSON_AddItemToObject(efx, "delay_is_active", val);
    val = cJSON_CreateString (itoa(effectData.delay.time, buf, 10));
    cJSON_AddItemToObject(efx, "delay_time", val);
    cJSON_AddItemToObject(efx, "delay_note", cJSON_CreateString(itoa(effectData.delay.note, buf, 10)));
    cJSON_AddItemToObject(efx, "tempo_bpm", cJSON_CreateString(itoa(effectData.tempo_bpm, buf, 10)));
    val = cJSON_CreateString (itoa(effectData.delay.pan, buf, 10));
    cJSON_AddItemToObject(efx, "delay_pan", val);
    val = cJSON_CreateString (itoa(effectData.delay.mode, buf, 10));
    cJSON_AddItemToObject(efx, "delay_mode", val);
    val = cJSON_CreateString (itoa(effectData.delay.feedback, buf, 10));
    cJSON_AddItemToObject(efx, "delay_feedback", val);
    val = cJSON_CreateString (itoa(effectData.delay.volume, buf, 10));
    cJSON_AddItemToObject(efx, "delay_volume", val);

    //extin parameters
    val = cJSON_CreateString (itoa(effectData.extInData.is_active, buf, 10));
    cJSON_AddItemToObject(efx, "extin_is_active", val);
    val = cJSON_CreateString (itoa(effectData.extInData.volume, buf, 10));
    cJSON_AddItemToObject(efx, "extin_volume", val);
    val = cJSON_CreateString (itoa(effectData.extInData.pan, buf, 10));
    cJSON_AddItemToObject(efx, "extin_pan", val);
    val = cJSON_CreateString (itoa(effectData.extInData.delay_send, buf, 10));
    cJSON_AddItemToObject(efx, "extin_delay_send", val);

    //reverb parameters
    {
        const reverb_data_t *rv = &effectData.reverb;
        const struct { const char *key; int v; } rk[] = {
            {"reverb_is_active", rv->is_active}, {"reverb_level", rv->level}, {"reverb_time", rv->time},
            {"reverb_damping", rv->damping}, {"reverb_diffusion", rv->diffusion},
            {"reverb_send_v1", rv->send[0]}, {"reverb_send_v2", rv->send[1]}, {"reverb_send_in", rv->in_send}};
        for(size_t k = 0; k < sizeof(rk) / sizeof(rk[0]); k++)
            cJSON_AddItemToObject(efx, rk[k].key, cJSON_CreateString(itoa(rk[k].v, buf, 10)));
    }

    // the LFOs
    cJSON *lfos = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "lfos", lfos);
    for(int k = 0; k < LFOS; k++){
        const lfo_data_t *d = &effectData.lfo[k];
        const struct { const char *key; int v; } lk[] = {{"shape", d->shape}, {"unipolar", d->unipolar}, {"clocked", d->clocked},
            {"hz100", d->hz100}, {"div", d->div}, {"phase", d->phase * LFO_PHASE_DEG}, {"width", d->width}, {"probability", d->chance}, {"restart", d->restart}, {"level", d->level}};
        cJSON *o = cJSON_CreateObject();
        for(size_t i = 0; i < sizeof(lk) / sizeof(lk[0]); i++)
            cJSON_AddItemToObject(o, lk[i].key, cJSON_CreateString(itoa(lk[i].v, buf, 10)));
        cJSON_AddItemToArray(lfos, o);
    }

    // the envelopes (until 2026-12-26 each voice had its own: envFromVoice)
    cJSON *envs = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "envelopes", envs);
    for(int k = 0; k < ENVS; k++){
        const env_data_t *d = &effectData.env[k];
        const struct { const char *key; int v; } ek[] = {{"attack", d->attack}, {"decay", d->decay}, {"sustain", d->sustain}, {"release", d->release}, {"trigger", d->trigger}};
        cJSON *o = cJSON_CreateObject();
        for(size_t i = 0; i < sizeof(ek) / sizeof(ek[0]); i++) cJSON_AddItemToObject(o, ek[i].key, cJSON_CreateString(itoa(ek[i].v, buf, 10)));
        cJSON_AddItemToArray(envs, o);
    }

    cJSON *modMatrixArray = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "modMatrixParameters", modMatrixArray);
    for(int i = 0; i < MTX_SOURCES; i++)       // (older firmware takes the first 8, the CVs)
    {
        cJSON* matrixObject = cJSON_CreateObject();
        val = cJSON_CreateString (itoa(matrix[i].amt, buf, 10));
        cJSON_AddItemToObject(matrixObject, "amount", val);  
        val = cJSON_CreateString (itoa(matrix[i].dst, buf, 10));
        cJSON_AddItemToObject(matrixObject, "destination", val);  
        cJSON_AddItemToArray(modMatrixArray, matrixObject);
    }
    // what a source moves beside its own row's (firmware before 2026-12-25 does not know them)
    cJSON *more = cJSON_CreateArray();
    cJSON_AddItemToObject(paramData, "modMatrixMore", more);
    for(int i = MTX_SOURCES; i < MTX_ROWS; i++){
        if(matrix[i].dst == MTX_NONE) continue;
        const struct { const char *key; int v; } mk[] = {{"source", matrix[i].src}, {"amount", matrix[i].amt}, {"destination", matrix[i].dst}};
        cJSON *o = cJSON_CreateObject();
        for(size_t k = 0; k < sizeof(mk) / sizeof(mk[0]); k++) cJSON_AddItemToObject(o, mk[k].key, cJSON_CreateString(itoa(mk[k].v, buf, 10)));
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
        data[i].trig_mode_latch = macroJsonInt(voiceParams, "trig_mode_latch", 1, 0);
        // Set trig mode
        if(data[i].trig_mode_latch)
            enableTrigModeLatch(i);
        else
            disableTrigModeLatch(i);
        data[i].volume = macroJsonInt(voiceParams, "volume", 200, 100);
        data[i].pan = presetInt(cJSON_GetObjectItemCaseSensitive(voiceParams, "pan"), -16384, 16384, 0);
        data[i].pitch = macroJsonInt(voiceParams, "pitch", 24, 12);
        data[i].pitch_cv_active = macroJsonInt(voiceParams, "pitch_cv_active", 255, PITCH_CV_OFF);  // "1" (the old On): Semitones
        if(data[i].pitch_cv_active >= PITCH_CV_MODES) data[i].pitch_cv_active = PITCH_CV_SEMITONES;
        data[i].playback_speed = presetInt(cJSON_GetObjectItemCaseSensitive(voiceParams, "playback_speed"), -16384, 16384, 16384);
        data[i].delay_send = macroJsonInt(voiceParams, "delay_send", 100, 0);
        if(i){
            pbs_state_v1 = macroJsonInt(voiceParams, "pbs_state", 1, 1);
            play_state_v1 = macroJsonInt(voiceParams, "play_state", SLICE, SINGLE);
        }else{
            pbs_state_v0 = macroJsonInt(voiceParams, "pbs_state", 1, 1);
            play_state_v0 = macroJsonInt(voiceParams, "play_state", SLICE, SINGLE);
        }
        data[i].dist_drive = macroJsonInt(voiceParams, "dist_drive", 255, 0);
        // (before 2026-12-20: on or off only, which is Soft)
        data[i].dist_type = macroJsonInt(voiceParams, "dist_type", DIST_TYPES - 1, macroJsonInt(voiceParams, "dist_active", 1, 0) ? DIST_SOFT : DIST_OFF);
        data[i].dist_drive += macroJsonInt(voiceParams, "dist_more", DIST_DRIVE_MAX - 255, 0);
        data[i].dist_level = macroJsonInt(voiceParams, "dist_level", 1, 0);
        data[i].dist_bits = macroJsonInt(voiceParams, "dist_bits", DIST_BITS_MAX, 0);
        data[i].dist_snap = macroJsonInt(voiceParams, "dist_snap", 1, 0);
        // the filter: a preset from before 2026-12 (filter_base, _width, _q) gets the defaults
        filterDefaults(&data[i].filter);
        data[i].filter.is_active = macroJsonInt(voiceParams, "filter_is_active", 1, 0);
        data[i].filter.type = macroJsonInt(voiceParams, "filter_type", VF_TYPES - 1, data[i].filter.type);
        data[i].filter.slope24 = macroJsonInt(voiceParams, "filter_slope24", 1, data[i].filter.slope24);
        data[i].filter.cutoff = macroJsonInt(voiceParams, "filter_cutoff", 511, data[i].filter.cutoff);
        data[i].filter.res = macroJsonInt(voiceParams, "filter_res", 100, data[i].filter.res);
        data[i].filter.width = macroJsonInt(voiceParams, "filter_width_oct", FILTER_WIDTH_STEPS, data[i].filter.width);
        if(data[i].filter.width < 1) data[i].filter.width = 1;
        data[i].filter.morph = macroJsonInt(voiceParams, "filter_morph", 100, data[i].filter.morph);
        data[i].filter.track = macroJsonInt(voiceParams, "filter_track", 100, data[i].filter.track);
        data[i].play_state.mode = macroJsonInt(voiceParams, "play_state_mode", 255, SINGLE);
        if(data[i].play_state.mode > SLICE) data[i].play_state.mode = SINGLE;   // a damaged preset
        data[i].play_state.start = macroJsonInt(voiceParams, "play_state_start", 800, 0);
        data[i].play_state.loop_start = macroJsonInt(voiceParams, "play_state_loop_start", 800, 0);
        data[i].play_state.loop_end = macroJsonInt(voiceParams, "play_state_loop_end", 800, 800);
        data[i].play_state.loop_position = macroJsonInt(voiceParams, "play_state_loop_position", 800, 0);
        data[i].play_state.loop_length = macroJsonInt(voiceParams, "play_state_loop_length", 800, 800);
        macroFromJson(voiceParams, &data[i].macro);
        wormFromJson(voiceParams, i);
    }

    //delay
    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "effectsParameters");
    effectData.delay.is_active = macroJsonInt(paramObject, "delay_is_active", 1, 0);
    effectData.delay.time = macroJsonInt(paramObject, "delay_time", 1500, 250);
    effectData.delay.note = macroJsonInt(paramObject, "delay_note", TEMPO_NOTES - 1, TEMPO_NOTE_OFF);
    effectData.tempo_bpm = presetInt(cJSON_GetObjectItemCaseSensitive(paramObject, "tempo_bpm"), TEMPO_MIN, TEMPO_MAX, TEMPO_DEFAULT);
    effectData.delay.pan = macroJsonInt(paramObject, "delay_pan", 128, 64);
    effectData.delay.mode = macroJsonInt(paramObject, "delay_mode", 1, 0);
    effectData.delay.feedback = macroJsonInt(paramObject, "delay_feedback", 100, 32);
    effectData.delay.volume = macroJsonInt(paramObject, "delay_volume", 200, 50);

    //extin
    effectData.extInData.is_active = macroJsonInt(paramObject, "extin_is_active", 1, 0);
    effectData.extInData.volume = macroJsonInt(paramObject, "extin_volume", 200, 100);
    effectData.extInData.pan = presetInt(cJSON_GetObjectItemCaseSensitive(paramObject, "extin_pan"), -16384, 16384, 0);
    effectData.extInData.delay_send = macroJsonInt(paramObject, "extin_delay_send", 100, 0);

    //reverb (presets from before it: off, its defaults)
    {
        reverb_data_t *rv = &effectData.reverb;
        reverbDefaults(rv);
        rv->is_active = macroJsonInt(paramObject, "reverb_is_active", 1, 0);
        rv->level = macroJsonInt(paramObject, "reverb_level", 100, rv->level);
        rv->time = macroJsonInt(paramObject, "reverb_time", 100, rv->time);
        rv->damping = macroJsonInt(paramObject, "reverb_damping", 100, rv->damping);
        rv->diffusion = macroJsonInt(paramObject, "reverb_diffusion", 100, rv->diffusion);
        rv->send[0] = macroJsonInt(paramObject, "reverb_send_v1", 100, 0);
        rv->send[1] = macroJsonInt(paramObject, "reverb_send_v2", 100, 0);
        rv->in_send = macroJsonInt(paramObject, "reverb_send_in", 100, 0);
    }


    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "lfos");
    for(int k = 0; k < LFOS; k++){              // (a preset without them: as new)
        const cJSON *o = cJSON_GetArrayItem(paramObject, k);
        lfo_data_t *d = &effectData.lfo[k];
        lfo_defaults(d);
        d->shape = presetInt(cJSON_GetObjectItemCaseSensitive(o, "shape"), 0, LFO_SHAPES - 1, d->shape);
        d->unipolar = presetInt(cJSON_GetObjectItemCaseSensitive(o, "unipolar"), 0, 1, d->unipolar);
        d->clocked = presetInt(cJSON_GetObjectItemCaseSensitive(o, "clocked"), 0, 1, d->clocked);
        d->hz100 = presetInt(cJSON_GetObjectItemCaseSensitive(o, "hz100"), LFO_HZ_MIN, LFO_HZ_MAX, d->hz100);
        d->div = presetInt(cJSON_GetObjectItemCaseSensitive(o, "div"), 0, LFO_DIVS - 1, d->div);
        d->phase = presetInt(cJSON_GetObjectItemCaseSensitive(o, "phase"), 0, 360 - LFO_PHASE_DEG, 0) / LFO_PHASE_DEG;
        d->width = presetInt(cJSON_GetObjectItemCaseSensitive(o, "width"), 1, 99, d->width);
        d->chance = presetInt(cJSON_GetObjectItemCaseSensitive(o, "probability"), 0, 100, d->chance);
        d->restart = presetInt(cJSON_GetObjectItemCaseSensitive(o, "restart"), 0, 2, d->restart);
        d->level = presetInt(cJSON_GetObjectItemCaseSensitive(o, "level"), 0, 100, d->level);
    }

    paramObject = cJSON_GetObjectItemCaseSensitive(paramData, "envelopes");
    for(int k = 0; k < ENVS; k++){
        const cJSON *o = cJSON_GetArrayItem(paramObject, k);
        env_data_t *d = &effectData.env[k];
        env_defaults(d, k);
        d->attack = macroJsonInt(o, "attack", msLut[255], d->attack);
        d->decay = macroJsonInt(o, "decay", msLut[255], d->decay);
        d->sustain = macroJsonInt(o, "sustain", 100, d->sustain);
        d->release = macroJsonInt(o, "release", msLut[255], d->release);
        d->trigger = macroJsonInt(o, "trigger", ENV_TRIGGERS - 1, d->trigger);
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
