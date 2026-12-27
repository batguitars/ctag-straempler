/*
 * Test harness: the firmware's state as JSON, for tests and for comparing the module with
 * the simulator. Fields that differ by nature between the two (uptime, heap) are under
 * "info"; everything else should match after the same commands on the same SD card.
 * Never includes the WiFi SSID, password or freesound API key.
 */
#include "menu_config.h"
#include "textentry.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "menusys.h"
#include "menu_types.h"
#include "menu.h"
#include "menu_playview.h"
#include "fileio.h"
#include "wifi.h"
#include "display.h"
#include "testharness.h"
#include "card_retry.h"
#include "recorder.h"
cJSON *th_tape_state(void);     // th_deck.c
#include "audio.h"
#include "cv_cal.h"
#include "menu_cvcal.h"
#include "preview.h"
#include "game.h"
#include "tempo.h"
#include "link_sync.h"
#include "compressor.h"

extern menusys_t *_ms;   /* menu.c */

/* names of menu_ids_t (menu_types.h), in order from M_MAIN */
static const char *const menu_names[] = {
    "main", "play", "slot_typeselect", "slot_filebrowser", "slot_decoding", "slot_user",
    "browse", "browse_tag", "browse_tag_results", "browse_search", "browse_id", "browse_id_result",
    "browse_user", "more", "settings", "settings_input", "about", "voice", "voice0", "voice1",
    "external_in", "effects", "cv_matrix", "delay", "reverb", "filter", "distortion", "adsr", "preset",
    "preset_p", "preset_b", "preset_load", "preset_store", "preset_new", "preset_reset",
    "preset_delete", "preset_bank_load", "preset_bank_new", "preset_bank_delete", "record",
    "rec_files", "rec_copy", "wave", "rec_rename", "rec_kit", "cv_cal", "macro_osc",
    "worm_text", "worm_values",
    "settings_wifi", "game", "live", "tempo", "lfos", "lfo", "envelopes", "tape", "tape_setup", "tape_list", "tape_name", "link", "tape_mixer", "compressor", "chorus",
};
_Static_assert(sizeof(menu_names) / sizeof(menu_names[0]) == M_CHORUS - M_MAIN + 1,
               "menu_names must list every menu_ids_t");

static void copy_string(cJSON *to, const char *name, const cJSON *from)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(from, name);
    if (cJSON_IsString(it)) cJSON_AddStringToObject(to, name, it->valuestring);
}

/* the file the last file browser showed (TH_BROWSER in menu.c) */
static portMUX_TYPE br_lock = portMUX_INITIALIZER_UNLOCKED;
static char br_name[96];
static int br_index = -1, br_count;

void th_browser_hook(const char *name, int index, int count)
{
    portENTER_CRITICAL(&br_lock);
    snprintf(br_name, sizeof(br_name), "%s", name ? name : "");
    br_index = index;
    br_count = count;
    portEXIT_CRITICAL(&br_lock);
}

/* the waveform view (TH_WAVE in menu.c) */
static portMUX_TYPE wv_lock = portMUX_INITIALIZER_UNLOCKED;
static char wv_name[72];
static uint32_t wv_frames, wv_start, wv_len, wv_cursor;
static int wv_zoom, wv_draw_ms, wv_on;

void th_wave_hook(const char *name, uint32_t frames, uint32_t start, uint32_t len, uint32_t cursor, int zoom_mode,
                  int draw_ms)
{
    portENTER_CRITICAL(&wv_lock);
    wv_on = name != NULL;
    snprintf(wv_name, sizeof(wv_name), "%s", name ? name : "");
    wv_frames = frames;
    wv_start = start;
    wv_len = len;
    wv_cursor = cursor;
    wv_zoom = zoom_mode;
    if (draw_ms >= 0) wv_draw_ms = draw_ms;
    portEXIT_CRITICAL(&wv_lock);
}

#define WV_MAX_SLICES 32
static char wv_action[24];
static uint32_t wv_mstart, wv_mend, wv_slices[WV_MAX_SLICES];
static int wv_n;

void th_wave_edit_hook(const char *action, uint32_t start, uint32_t end, int n, const uint32_t *slices)
{
    if (n > WV_MAX_SLICES) n = WV_MAX_SLICES;
    portENTER_CRITICAL(&wv_lock);
    snprintf(wv_action, sizeof(wv_action), "%s", action ? action : "");
    wv_mstart = start;
    wv_mend = end;
    wv_n = n;
    for (int i = 0; i < n; i++) wv_slices[i] = slices[i];
    portEXIT_CRITICAL(&wv_lock);
}

int th_at_main(void)
{
    return _ms && _ms->active_item && _ms->active_item->id == M_MAIN;
}

int th_main_tab(void)
{
    return menuMainTab();
}

char *th_state_json(void)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;

    int id = (_ms && _ms->active_item) ? _ms->active_item->id : 0;
    cJSON_AddNumberToObject(root, "menu", id);
    cJSON_AddStringToObject(root, "menu_name",
                            id >= M_MAIN && id <= M_CHORUS ? menu_names[id - M_MAIN] : "?");
    cJSON_AddNumberToObject(root, "tab", menuMainTab());
    cJSON *vs = cJSON_AddArrayToObject(root, "voice_settings");    /* as the menus hold them */
    for (int v = 0; v < 2; v++) {
        const param_data_t *p = menuVoiceSettings(v);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "volume", p->volume);
        cJSON_AddNumberToObject(o, "pitch", p->pitch);
        cJSON_AddNumberToObject(o, "pan", p->pan);
        cJSON_AddNumberToObject(o, "playback_speed", p->playback_speed);
        bool shaped = false;        /* an envelope on its Volume */
        for (int i = 0; i < MTX_ROWS; i++) shaped |= menuMatrix()[i].src >= MTX_ENVS && menuMatrix()[i].dst == (v ? MTX_V1_VOLUME : MTX_V0_VOLUME);
        cJSON_AddBoolToObject(o, "envelope", shaped);
        cJSON_AddNumberToObject(o, "drive", p->dist_drive);
        cJSON_AddNumberToObject(o, "dist_type", p->dist_type);
        cJSON_AddNumberToObject(o, "dist_bits", p->dist_bits);
        cJSON_AddBoolToObject(o, "dist_snap", p->dist_snap);
        cJSON_AddNumberToObject(o, "dist_mix", p->dist_mix);
        {   /* the filter: its settings and the cutoff the audio uses now (CVs, Track) */
            extern volatile float filter_live_hz[2];
            cJSON *f = cJSON_AddObjectToObject(o, "filter");
            cJSON_AddBoolToObject(f, "active", p->filter.is_active);
            cJSON_AddNumberToObject(f, "type", p->filter.type);
            cJSON_AddBoolToObject(f, "slope24", p->filter.slope24);
            cJSON_AddNumberToObject(f, "cutoff", p->filter.cutoff);
            cJSON_AddNumberToObject(f, "res", p->filter.res);
            cJSON_AddNumberToObject(f, "width", p->filter.width);
            cJSON_AddNumberToObject(f, "morph", p->filter.morph);
            cJSON_AddNumberToObject(f, "track", p->filter.track);
            cJSON_AddNumberToObject(f, "live_hz", (int)filter_live_hz[v]);
        }
        cJSON_AddItemToArray(vs, o);
    }
    if (te_active()) {      /* a text entry: its text and the item under the cursor */
        cJSON *te = cJSON_AddObjectToObject(root, "text_entry");
        const int at = te_at();
        char one[2] = {(char)at, 0};
        cJSON_AddStringToObject(te, "text", te_text());
        cJSON_AddStringToObject(te, "at", at == TE_SAVE ? "save" : at == TE_CANCEL ? "cancel" :
                                          at == TE_DELETE ? "delete" : at >= TE_GROUP ? "group" : one);
    }
    cJSON_AddStringToObject(root, "preset_now", menuPresetName());
    cJSON_AddBoolToObject(root, "unsaved", menuPresetUnsaved() != 0);
    cJSON_AddBoolToObject(root, "wifi", isWiFiConnected() != 0);
    cJSON_AddBoolToObject(root, "screensaver", screensaverActive());
    cJSON_AddNumberToObject(root, "long_press_ms", longPressMs());
    game_info_t gi;
    if (gameInfo(&gi)) {            /* the easter egg, while it runs */
        cJSON *ga = cJSON_AddObjectToObject(root, "game");
        cJSON_AddStringToObject(ga, "state", gi.state);
        const struct { const char *name; int v; } f[] = {
            {"level", gi.level}, {"score", gi.score}, {"best", gi.best}, {"ships", gi.ships}, {"rocks", gi.rocks},
            {"angle", gi.angle_deg}, {"x", gi.x}, {"y", gi.y}, {"shots", (int)gi.shots}, {"jumps", (int)gi.jumps},
            {"saucer", gi.saucer}, {"fps", gi.fps}, {"frame_us", gi.frame_us}, {"pixels", gi.pixels}};
        for (unsigned i = 0; i < sizeof(f) / sizeof(f[0]); i++) cJSON_AddNumberToObject(ga, f[i].name, f[i].v);
        cJSON_AddBoolToObject(ga, "alive", gi.alive);
    }
    cJSON *pv = cJSON_AddObjectToObject(root, "preview");  /* the Rec editor's or Slot's list's */
    cJSON_AddBoolToObject(pv, "playing", preview_status(NULL));
    cJSON_AddStringToObject(pv, "file", preview_file());
    cJSON_AddNumberToObject(pv, "gaps", preview_gaps());

    /* the parts of CONFIG.JSN that are not secrets */
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    if (cfg) {
        const cJSON *slots = cJSON_GetObjectItemCaseSensitive(cfg, "slots");
        cJSON *out_slots = cJSON_AddArrayToObject(root, "slots");
        const cJSON *slot;
        cJSON_ArrayForEach(slot, slots) {
            cJSON *s = cJSON_CreateObject();
            copy_string(s, "name", slot);
            copy_string(s, "file", slot);
            cJSON_AddItemToArray(out_slots, s);
        }
        const cJSON *settings = cJSON_GetObjectItemCaseSensitive(cfg, "settings");
        copy_string(root, "bank", settings);
        copy_string(root, "preset", settings);
        copy_string(root, "timezone", settings);
        cJSON_Delete(cfg);
    }

    /* the voices' play mode and, in Slice mode, the slice (-1: none played yet) */
    static const char *const modes[] = {"single", "loop", "pipo", "slice"};
    cJSON *voices = cJSON_AddArrayToObject(root, "voices");
    for (int v = 0; v < 2; v++) {
        int n, k = audioGetSlice(v, &n), m = audioGetPlayMode(v);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "mode", m >= 0 && m < 4 ? modes[m] : "?");
        cJSON_AddNumberToObject(o, "slice", k);
        cJSON_AddNumberToObject(o, "slices", n);
        uint32_t fsize, fpos, start, end;
        audioGetPlayBounds(v, &fsize, &fpos, &start, &end);
        cJSON_AddNumberToObject(o, "fsize", fsize);
        cJSON_AddNumberToObject(o, "fpos", fpos);
        cJSON_AddNumberToObject(o, "start", start);
        cJSON_AddNumberToObject(o, "end", end);
        int tl;
        uint32_t te, ts;
        th_trig_stats(v, &tl, &te, &ts);
        cJSON_AddBoolToObject(o, "trig_high", tl == 0);     /* the input is inverted on the board */
        cJSON_AddNumberToObject(o, "trig_edges", te);
        cJSON_AddNumberToObject(o, "trig_short", ts);
        cJSON_AddNumberToObject(o, "fifo_dry", audioFifoDry(v));
        cJSON_AddNumberToObject(o, "unstaged", audioUnstaged(v));
        audio_reader_diag_t d;          /* the voice's reader task and buffers */
        audioReaderDiag(v, &d);
        cJSON *rd = cJSON_AddObjectToObject(o, "reader");
        cJSON_AddStringToObject(rd, "stage", d.stage);
        cJSON_AddNumberToObject(rd, "task_state", d.task_state);
        cJSON_AddNumberToObject(rd, "wakes", d.wakes);
        cJSON_AddNumberToObject(rd, "switches", d.switches);
        cJSON_AddNumberToObject(rd, "stale", d.stale);
        cJSON_AddNumberToObject(rd, "retrigs", d.retrigs);
        cJSON_AddNumberToObject(rd, "manip_stage", d.manip_stage);
        cJSON_AddStringToObject(rd, "file_lock", d.file_lock);
        cJSON_AddStringToObject(rd, "buffer_lock", d.buffer_lock);
        cJSON_AddNumberToObject(rd, "buf", d.buf_index);
        cJSON_AddNumberToObject(rd, "buf_len", d.buf_len);
        cJSON_AddNumberToObject(rd, "buf_rpos", d.buf_rpos);
        cJSON *bl = cJSON_AddArrayToObject(rd, "bufs_len");
        for (unsigned i = 0; i < sizeof(d.bufs_len) / sizeof(d.bufs_len[0]); i++) cJSON_AddItemToArray(bl, cJSON_CreateNumber(d.bufs_len[i]));
        cJSON_AddNumberToObject(rd, "b", d.b);
        cJSON_AddNumberToObject(rd, "ahead", d.ahead);
        cJSON_AddNumberToObject(rd, "ahead_want", d.ahead_want);
        cJSON_AddNumberToObject(rd, "fifo_free", d.fifo_free);
        cJSON_AddNumberToObject(rd, "fifo_size", d.fifo_size);
        cJSON_AddNumberToObject(rd, "adsr", d.adsr_state);
        cJSON_AddNumberToObject(rd, "fade", d.fade_state);
        cJSON_AddNumberToObject(rd, "last_fr", d.last_fr);
        cJSON_AddNumberToObject(rd, "last_n", d.last_n);
        cJSON_AddNumberToObject(rd, "reads", d.reads);
        cJSON_AddNumberToObject(rd, "read_errors", d.read_errors);
        cJSON_AddNumberToObject(rd, "reopens", d.reopens);
        cJSON_AddNumberToObject(rd, "read_max_ms", d.slow_read_us / 1000);
        cJSON_AddBoolToObject(o, "wave", playViewReady(v));   /* the play screen's waveform */
        char sound[PLAYVIEW_NAME_SZ];
        playViewName(v, sound, sizeof(sound));
        cJSON_AddStringToObject(o, "sound", sound);           /* its name on the play screen */
        cJSON_AddStringToObject(o, "panel_macro", playViewMacro(v));  /* its panel: the Macro Osc's model */
        cJSON_AddNumberToObject(o, "scope_frames", playViewScopeFrames(v));  /* its live waveforms drawn */
        cJSON_AddBoolToObject(o, "scope_shown", playViewScopeShown(v));  /* a wave, not the flat line */
        cJSON_AddStringToObject(o, "engine", audioEngineName(v));
        if (v == 0) cJSON_AddNumberToObject(root, "over_blocks", audioOverBlocks());
        if (v == 0) cJSON_AddNumberToObject(root, "out_clips", audioOutClips());   /* blocks over full scale */
        if (v == 0) cJSON_AddNumberToObject(root, "late_blocks", audioLateBlocks());
        if (v == 0) cJSON_AddNumberToObject(root, "i2s_stalls", audioI2sStalls());
        if (v == 0) cJSON_AddNumberToObject(root, "i2s_underruns", audioI2sUnderruns());
        if (v == 0) cJSON_AddNumberToObject(root, "long_gaps", audioLongGaps());
        if (v == 0) cJSON_AddNumberToObject(root, "codec_repairs", audioCodecRepairs());
        if (strcmp(audioEngineName(v), "Macro Osc") == 0) {
            cJSON_AddNumberToObject(o, "note", (double)audioMacroNote(v));
            float mv[4];                /* with the CV matrix */
            audioMacroValues(v, mv);
            cJSON *mo = cJSON_AddObjectToObject(o, "macro");
            cJSON_AddNumberToObject(mo, "model", audioMacroModel(v));
            cJSON_AddNumberToObject(mo, "harmonics", (double)mv[0]);
            cJSON_AddNumberToObject(mo, "timbre", (double)mv[1]);
            cJSON_AddNumberToObject(mo, "morph", (double)mv[2]);
            cJSON_AddNumberToObject(mo, "decay", (double)mv[3]);
        }
        if (strcmp(audioEngineName(v), "WORM") == 0) {
            float wv[4];                /* with the CV matrix */
            audioWormValues(v, wv);
            cJSON *w = cJSON_AddObjectToObject(o, "worm");
            cJSON_AddNumberToObject(w, "mode", audioWormMode(v));
            cJSON_AddNumberToObject(w, "x", (double)wv[0]);
            cJSON_AddNumberToObject(w, "y", (double)wv[1]);
            cJSON_AddNumberToObject(w, "z", (double)wv[2]);
            cJSON_AddNumberToObject(w, "speed", (double)wv[3]);
            menuWormJson(v, w);
        }
        float pv, ps, sp;
        audioPitchCV(v, &pv, &ps, &sp);
        if (sp > 0.0f) {                /* Pitch CV on: what it plays */
            cJSON_AddNumberToObject(o, "pitch_cv_volts", (double)pv);
            cJSON_AddNumberToObject(o, "pitch_cv_semis", (double)ps);
            cJSON_AddNumberToObject(o, "speed", (double)sp);
        }
        cJSON_AddItemToArray(voices, o);
    }

    /* More > Calibrate CV: its step, and the calibration in use */
    {
        const char *step, *message;
        int pj, meas;
        menuCVCalState(&step, &pj, &message, &meas);
        cJSON *o = cJSON_AddObjectToObject(root, "cvcal");
        cJSON_AddStringToObject(o, "step", step);
        cJSON_AddNumberToObject(o, "jack", pj + 1);
        cJSON_AddStringToObject(o, "message", message);
        cJSON_AddBoolToObject(o, "measuring", meas);
        cJSON_AddNumberToObject(o, "from_file", cv_cal_from_file());
        cJSON *z = cJSON_AddArrayToObject(o, "zero"), *k = cJSON_AddArrayToObject(o, "counts_per_volt");
        for (int ch = 0; ch < CV_CAL_JACKS; ch++) {
            cJSON_AddItemToArray(z, cJSON_CreateNumber((double)((int)(cv_cal.zero[ch] * 10.0f)) / 10.0));
            cJSON_AddItemToArray(k, cJSON_CreateNumber((double)((int)(cv_cal.counts_per_volt[ch] * 10.0f)) / 10.0));
        }
    }

    /* the CV inputs as the audio task read them; CV 1-4 in volts with the calibration */
    cJSON *cvs = cJSON_AddArrayToObject(root, "cv");
    for (int ch = 0; ch < 8; ch++) {
        cJSON *o = cJSON_CreateObject();
        uint16_t rd = th_cv_reading(ch);
        cJSON_AddNumberToObject(o, "reading", rd);
        if (ch < CV_CAL_JACKS) cJSON_AddNumberToObject(o, "volts", (double)((int)(cv_volts(ch, rd) * 1000.0f)) / 1000.0);
        cJSON_AddItemToArray(cvs, o);
    }

    char name[96];
    int index, count;
    portENTER_CRITICAL(&br_lock);
    snprintf(name, sizeof(name), "%s", br_name);
    index = br_index;
    count = br_count;
    portEXIT_CRITICAL(&br_lock);
    if (index >= 0) {
        cJSON *br = cJSON_AddObjectToObject(root, "browser");
        cJSON_AddStringToObject(br, "name", name);
        cJSON_AddNumberToObject(br, "index", index);
        cJSON_AddNumberToObject(br, "count", count);
    }

    char wname[72], wact[24];
    uint32_t wv[6], wsl[WV_MAX_SLICES];
    int wz, wd, won, wn;
    portENTER_CRITICAL(&wv_lock);
    snprintf(wname, sizeof(wname), "%s", wv_name);
    snprintf(wact, sizeof(wact), "%s", wv_action);
    wv[0] = wv_frames; wv[1] = wv_start; wv[2] = wv_len; wv[3] = wv_cursor;
    wv[4] = wv_mstart; wv[5] = wv_mend;
    wn = wv_n;
    for (int i = 0; i < wn; i++) wsl[i] = wv_slices[i];
    wz = wv_zoom; wd = wv_draw_ms; won = wv_on;
    portEXIT_CRITICAL(&wv_lock);
    if (won) {
        cJSON *w = cJSON_AddObjectToObject(root, "wave");
        cJSON_AddStringToObject(w, "name", wname);
        cJSON_AddNumberToObject(w, "frames", wv[0]);
        cJSON_AddNumberToObject(w, "start", wv[1]);
        cJSON_AddNumberToObject(w, "len", wv[2]);
        cJSON_AddNumberToObject(w, "cursor", wv[3]);
        cJSON_AddStringToObject(w, "mode", wz ? "zoom" : "cursor");
        cJSON_AddStringToObject(w, "action", wact);     /* "" when the action list is closed */
        cJSON_AddNumberToObject(w, "mark_start", wv[4]);
        cJSON_AddNumberToObject(w, "mark_end", wv[5]);
        cJSON *sl = cJSON_AddArrayToObject(w, "slices");
        for (int i = 0; i < wn; i++) cJSON_AddItemToArray(sl, cJSON_CreateNumber(wsl[i]));
        uint32_t ppos;
        int pon = preview_status(&ppos);
        cJSON_AddBoolToObject(w, "playing", pon);
        if (pon) cJSON_AddNumberToObject(w, "play_pos", ppos);
    }

    cJSON_AddItemToObject(root, "tape", th_tape_state());

    card_status_t cs;
    cardStatus(&cs);
    cJSON *card = cJSON_AddObjectToObject(root, "card");
    cJSON_AddNumberToObject(card, "controller", cs.helped[CARD_CONTROLLER]);
    cJSON_AddNumberToObject(card, "restarts", cs.helped[CARD_CARD] + cs.helped[CARD_ALL]);
    cJSON_AddNumberToObject(card, "failed", cs.failed);
    cJSON_AddNumberToObject(card, "longest_ms", cs.longest_ms);
    cJSON_AddBoolToObject(card, "gone", cs.gone);

    rec_status_t rs;
    recorder_get_status(&rs);
    cJSON *rec = cJSON_AddObjectToObject(root, "recorder");
    cJSON_AddStringToObject(rec, "state", recorder_state_name(rs.state));
    cJSON_AddNumberToObject(rec, "frames", rs.frames);
    cJSON_AddStringToObject(rec, "name", rs.name);
    cJSON_AddBoolToObject(rec, "cut_short", rs.cut_short);
    cJSON_AddBoolToObject(rec, "monitor", recorder_listening());
    if (rs.error) cJSON_AddStringToObject(rec, "error", rs.error);
    {   /* the Rec page's settings */
        static const char *const starts[] = {"press", "gate1", "gate2", "threshold", "play"};
        const rec_cfg_t *rc = menuRecordSettings();
        cJSON_AddStringToObject(rec, "source", recorder_source_name(rc->source));
        cJSON_AddStringToObject(rec, "start", (unsigned)rc->start < REC_START_COUNT ? starts[rc->start] : "?");
        cJSON_AddNumberToObject(rec, "max_s", rc->max_s);
        cJSON_AddNumberToObject(rec, "then_slot", rc->then_slot);
    }

    {   /* Ableton Link */
        link_status_t l;
        link_status(&l);
        cJSON *o = cJSON_AddObjectToObject(root, "link");
        cJSON_AddBoolToObject(o, "on", l.on);
        cJSON_AddNumberToObject(o, "peers", l.peers);
        cJSON_AddNumberToObject(o, "bpm", l.bpm);
        cJSON_AddNumberToObject(o, "beat", l.beat);
        cJSON_AddNumberToObject(o, "late_ms", l.late_ms);
        link_audio_status_t a;
        link_audio_status(&a);
        cJSON *in = cJSON_AddObjectToObject(o, "audio");
        cJSON_AddNumberToObject(in, "channels", a.channels);
        cJSON_AddStringToObject(in, "from", a.from);
        cJSON_AddNumberToObject(in, "voice", a.voice + 1);
        const struct { const char *key; double v; } nk[] = {{"packets", a.packets}, {"frames", a.frames}, {"chans", a.chans}, {"rate", a.rate},
            {"lost", a.lost}, {"dropped", a.dropped}, {"gaps", a.gaps}, {"ms", a.ms}, {"beats", a.beats}, {"off_ms", a.off_ms}};
        for (int i = 0; i < sizeof(nk) / sizeof(nk[0]); i++) cJSON_AddNumberToObject(in, nk[i].key, nk[i].v);
    }

    {   /* Play > Tempo, and the Delay's Time by it */
        const effect_data_t *fx = menuEffectSettings();
        int clock;
        const float bpm = audioTempo(&clock);
        cJSON *o = cJSON_AddObjectToObject(root, "tempo");
        cJSON_AddNumberToObject(o, "menu_bpm", fx->tempo_bpm);
        cJSON_AddNumberToObject(o, "bpm", bpm);
        cJSON_AddNumberToObject(o, "clock", clock);     /* 1 running, 0 not, -1 internal */
        cJSON_AddStringToObject(o, "delay_note", tempo_note_name(fx->delay.note));
        cJSON_AddNumberToObject(o, "delay_ms", fx->delay.time);
        /* the matrix's connections: source (1 to 8 the CVs, 9 on the LFOs), destination, amount */
        cJSON *mx = cJSON_AddArrayToObject(root, "matrix");
        for (int i = 2; i < MTX_ROWS; i++) {
            const matrix_ui_row_t *m = &menuMatrix()[i];
            if (m->dst != MTX_NONE) cJSON_AddItemToArray(mx, cJSON_CreateIntArray((const int[]){m->src + 1, m->dst, m->amt}, 3));
        }
        cJSON *a = cJSON_AddArrayToObject(root, "lfos");
        for (int k = 0; k < LFOS; k++) {
            const lfo_data_t *d = &fx->lfo[k];
            cJSON *q = cJSON_CreateObject();
            cJSON_AddStringToObject(q, "shape", lfo_shape_name(d->shape));
            cJSON_AddBoolToObject(q, "unipolar", d->unipolar);
            cJSON_AddNumberToObject(q, "hz100", d->clocked ? 0 : d->hz100);
            cJSON_AddStringToObject(q, "div", d->clocked ? lfo_div_name(d->div) : "");
            cJSON_AddNumberToObject(q, "phase", d->phase * LFO_PHASE_DEG);
            cJSON_AddNumberToObject(q, "width", d->width);
            cJSON_AddNumberToObject(q, "probability", d->chance);
            cJSON_AddNumberToObject(q, "restart", d->restart);
            cJSON_AddNumberToObject(q, "level", d->level);
            cJSON_AddNumberToObject(q, "reading", audioCVReading(CV_JACKS + k));
            cJSON_AddItemToArray(a, q);
        }
        a = cJSON_AddArrayToObject(root, "envelopes");
        for (int k = 0; k < ENVS; k++) {
            const env_data_t *d = &fx->env[k];
            cJSON *q = cJSON_CreateObject();
            cJSON_AddNumberToObject(q, "attack", d->attack);
            cJSON_AddNumberToObject(q, "decay", d->decay);
            cJSON_AddNumberToObject(q, "sustain", d->sustain);
            cJSON_AddNumberToObject(q, "release", d->release);
            cJSON_AddStringToObject(q, "trigger", env_trigger_name(d->trigger));
            cJSON_AddNumberToObject(q, "level", audioEnvLevel(k));
            cJSON_AddItemToArray(a, q);
        }
    }

    {   /* Effects > Reverb */
        const reverb_data_t *rv = &menuEffectSettings()->reverb;
        cJSON *o = cJSON_AddObjectToObject(root, "reverb");
        cJSON_AddBoolToObject(o, "active", rv->is_active);
        cJSON_AddNumberToObject(o, "level", rv->level);
        cJSON_AddNumberToObject(o, "time", rv->time);
        cJSON_AddNumberToObject(o, "damping", rv->damping);
        cJSON_AddNumberToObject(o, "diffusion", rv->diffusion);
        cJSON_AddNumberToObject(o, "send_v1", rv->send[0]);
        cJSON_AddNumberToObject(o, "send_v2", rv->send[1]);
        cJSON_AddNumberToObject(o, "send_in", rv->in_send);
    }
    {   /* Effects > Chorus */
        const chorus_data_t *c = &menuEffectSettings()->chorus;
        cJSON *o = cJSON_AddObjectToObject(root, "chorus");
        cJSON_AddBoolToObject(o, "active", c->is_active);
        cJSON_AddNumberToObject(o, "rate", c->rate);
        cJSON_AddNumberToObject(o, "depth", c->depth);
        cJSON_AddNumberToObject(o, "width", c->width);
        cJSON_AddNumberToObject(o, "send_v1", c->send[0]);
        cJSON_AddNumberToObject(o, "send_v2", c->send[1]);
        cJSON_AddNumberToObject(o, "send_in", c->in_send);
    }
    {   /* Effects > Compressor */
        const comp_data_t *c = &menuEffectSettings()->comp;
        cJSON *o = cJSON_AddObjectToObject(root, "compressor");
        cJSON_AddBoolToObject(o, "active", c->is_active);
        cJSON_AddNumberToObject(o, "amount", c->amount);
        cJSON_AddNumberToObject(o, "mix", c->mix);
        cJSON_AddNumberToObject(o, "duck", c->duck);
        cJSON_AddNumberToObject(o, "duck_by", c->duck_by);
        cJSON_AddNumberToObject(o, "v1_amount", c->voice_amount[0]);
        cJSON_AddNumberToObject(o, "v1_mix", c->voice_mix[0]);
        cJSON_AddNumberToObject(o, "v2_amount", c->voice_amount[1]);
        cJSON_AddNumberToObject(o, "v2_mix", c->voice_mix[1]);
        cJSON_AddNumberToObject(o, "reduction", comp_main_reduction());
    }

    cJSON *info = cJSON_AddObjectToObject(root, "info");
    cJSON_AddNumberToObject(info, "uptime_ms", (double)(esp_timer_get_time() / 1000));
    cJSON_AddNumberToObject(info, "heap_free", esp_get_free_heap_size());
    cJSON_AddNumberToObject(info, "heap_min_free", esp_get_minimum_free_heap_size());
    if (won) cJSON_AddNumberToObject(info, "wave_draw_ms", wd);   /* the waveform view's last full redraw */

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}
