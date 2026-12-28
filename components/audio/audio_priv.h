#pragma once
// What the audio engine's own files share (audio.c, audio_sampler.c, audio_engines.c, audio_matrix.c,
// audio_envelopes.c); the other components use audio.h. Unless said otherwise all of it belongs to the audio task.
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "audio.h"
#include "audio_events.h"
#include "audio_types.h"
#include "menu_items.h"
#include "tempo.h"
#include "vfilter.h"
#include "voice_engine.h"

// what runs in every block belongs in IRAM: from flash it waits for the cache, and how long depends on where the linker puts it
// (measured: 50 us a block between two builds). Built for size
#define SMALL_HOT IRAM_ATTR __attribute__((optimize("Os")))

#define BUF_SZ 64
// The fastest a voice plays, in octaves up (speed 2^PB_MAX_OCTAVES): every pitch source
// (the Pitch setting, Playback speed, the matrix, Pitch CV) is clamped to it. The voice's
// FIFO holds one block at that speed. The card must keep up: both voices read
// 2^PB_MAX_OCTAVES x 176 KB/s (see PROGRESS.md, the plan for a wider Pitch CV range).
#ifndef PB_MAX_OCTAVES
#define PB_MAX_OCTAVES 2            // up to +4 V on Pitch CV (the user's choice, 2026-12-15)
#endif
#define PB_MAX_SPEED ((float)(1 << PB_MAX_OCTAVES))

// ---- audio.c ----
extern voice_t voice[2];
extern ui_param_holder_t ui_params[2];
extern QueueHandle_t audio_ui_queue;
extern atomic_bool trigModeLatch[2];    // (set by the UI task)
extern int note_release[2];
extern vfilter_t vfilter[2];
extern float voice_pitch_oct[2];
extern volatile bool game_wanted;       // the UI task's (audioGame)
extern bool game_on;

// ---- audio_sampler.c: the sounds from the card ----
extern audio_f_t audio_files[2];
extern TaskHandle_t file_manipulation_task_handle;
extern volatile uint8_t reader_stage[2];
extern volatile int64_t sd_read_at;
extern int note_wait[2];
extern const voice_engine_t sampler_engine;
void sampler_init(void);
void sampler_start_tasks(void);
void trigger_buffer_reload(int vid, TaskHandle_t *handle);
void update_direction(int vid);
void sampler_points(int vid);
void slice_trigger(int vid);

// ---- audio_engines.c: the other sources, and which one a voice has ----
extern const voice_engine_t *voice_engine[2];
extern const voice_engine_t worm_engine, link_engine;
extern bool macro_osc_ok[2];
extern volatile bool worm_wanted;
void macro_start(int vid);
void live_beat(void);
void apply_source(int vid, const macro_osc_data_t *m, const worm_data_t *w);
void scope_init(void);
void scope_tell(int vid, bool sounding);
static inline bool voice_engine_is_macro(int vid) { return voice_engine[vid]->start == macro_start; }
static inline bool voice_engine_is_worm(int vid) { return voice_engine[vid] == &worm_engine; }
static inline bool voice_engine_is_link(int vid) { return voice_engine[vid] == &link_engine; }
// a sample whose sound has not come from the card yet
static inline bool note_waits(int vid) { return voice_engine[vid] == &sampler_engine && note_wait[vid] >= 0; }

// ---- audio_matrix.c: CVs, tempo, LFOs, the CV Matrix ----
typedef struct { uint8_t src, dst, kind; bool inverted, high; float amt; } mtx_row_t;
extern mtx_row_t mtx_rows[MTX_ROWS];
extern uint8_t matrix_used[MTX_ROWS], n_matrix_used;
extern uint8_t mod_n[MTX_COUNT];
extern float mod_add[MTX_COUNT], mod_mul[MTX_COUNT];
extern uint8_t speed_cv[2];
enum { SPEED_CV = 1, SPEED_BACK = 2, SPEED_KEEP = 4 };
extern float pitch_cv_inc[2], pitch_cv_free[2];
extern volatile uint16_t cv_now[MTX_SOURCES];
extern volatile uint8_t clock_cv;
extern beat_t beats;
extern volatile float tempo_now;
extern uint8_t lfo_restart;
extern uint16_t matrix_trig;
extern bool tape_moved;
extern bool src_unipolar[LFOS + ENVS];
extern const uint8_t env_dst[ENVS];
void matrix_init(QueueHandle_t events);
void controls_block(uint16_t *cv, const effect_data_t *set);
void pitch_cv_update(int vid, uint16_t reading);
void tempo_use(int menu_bpm);
float link_beat(void);
void tape_block(void);
float speed_mod_factor(int vid);
float modulated_setting(int d, float set, float max);

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// a level (0 to most, as its setting) with the matrix on it: LFOs are added to it, then CVs cut it down
static inline float modulated_level(int d, float level, float most)
{
    if (mod_add[d] != 0.0f) level = clampf(level + mod_add[d], 0.0f, most);
    return level * mod_mul[d];
}

// A matrix destination of voice vid, from voice 0's: the voices' destinations are in the
// same order (MTX_V0_VOLUME .. MTX_V0_MODE_LEND, then voice 1's), the slices at the end
static inline int mtx_dst(int vid, matrix_param_t v0)
{
    if (v0 == MTX_V0_SLICE)
        return MTX_V0_SLICE + vid;
    if (v0 >= MTX_V0_WORM_MODE)
        return v0 + vid * (MTX_V1_WORM_MODE - MTX_V0_WORM_MODE);
    if (v0 >= MTX_V0_FLT_MORPH)
        return v0 + vid * (MTX_V1_FLT_MORPH - MTX_V0_FLT_MORPH);
    if (v0 >= MTX_V0_MO_HARMONICS)
        return v0 + vid * (MTX_V1_MO_HARMONICS - MTX_V0_MO_HARMONICS);
    return v0 + vid * (MTX_V1_VOLUME - MTX_V0_VOLUME);
}
_Static_assert(MTX_V1_MODE_LEND - MTX_V0_MODE_LEND == MTX_V1_VOLUME - MTX_V0_VOLUME &&
               MTX_V1_PB_SPEED - MTX_V0_PB_SPEED == MTX_V1_VOLUME - MTX_V0_VOLUME &&
               MTX_V1_SLICE == MTX_V0_SLICE + 1 &&
               MTX_V1_MO_MODEL - MTX_V0_MO_MODEL == MTX_V1_MO_HARMONICS - MTX_V0_MO_HARMONICS &&
               MTX_V1_WORM_SPEED - MTX_V0_WORM_SPEED == MTX_V1_WORM_MODE - MTX_V0_WORM_MODE &&
               MTX_V1_FLT_VOCT - MTX_V0_FLT_VOCT == MTX_V1_FLT_MORPH - MTX_V0_FLT_MORPH, "the matrix destinations: voice 1's follow voice 0's in the same order");

// ---- audio_envelopes.c: the envelopes, and when a voice begins and ends ----
extern bool let_go[2], rec_held[2];
void envs_route(void);
void envs_source(uint16_t *cv);
void envs_block(const env_data_t *set);
void envs_begin(int vid, int at);
void envs_off(void);
void voice_begins(int vid, int at);
void voice_up(int vid);
void voice_starts_or_ends(int vid);
bool voice_closes(int vid);
void voice_gain(int vid, float *eg, int start, int n);
int audioVoiceState(int vid);
