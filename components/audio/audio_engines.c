// The voices' other sources: the Macro Osc, the WORM and sound from the network (Link), the choice between them
// (Voice > Source), and their live waveform on the play screen. The sampler: audio_sampler.c. What it shares
// with the audio engine's other files: audio_priv.h
#include "audio_priv.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "cv_cal.h"
#include "esp_heap_caps.h"
#include "fast_math.h"
#include "macro_osc.h"
#include "net_in.h"
#include "ui_events.h"
#include "vfilter.h"
#include "worm.h"

// ---- the Macro Osc (components/macro_osc): Plaits' models, mono. Its note follows what
// sets the sampler's speed: speed 1 (the sample at its own pitch: Pitch 0 st, or +2 V on
// Pitch CV) is C4; Pitch, Pitch CV, Playback Speed and the matrix's PB Speed move it as
// they move a sample's pitch, without the sampler's limits.
bool macro_osc_ok[2];
static float macro_note[2] = {60.0f, 60.0f};

// ---- the play screen's live waveform of a Macro Osc voice: the audio task keeps the last
// AUDIO_SCOPE_LEN samples of Plaits' output and, while the voice sounds, tells the screen
// about every SCOPE_POST_BLOCKS blocks (one frame waiting at a time; a frame not drawn in
// SCOPE_STALE_BLOCKS, as when the play screen is not showing, is posted again)
#define SCOPE_POST_BLOCKS 276       // about 0.2 s (5 frames a second: the screen shares core 0)
#define SCOPE_STALE_BLOCKS 690      // about 0.5 s
// (16 KB: in PSRAM, allocated in scope_init, not in the scarce internal RAM; the audio task
// writes 64 bytes a voice a block into it, through the cache. None: no live waveform.)
static int16_t *scope_buf[2];
static volatile uint32_t scope_pos[2];          // samples written (the next index, mod LEN)
static volatile bool scope_on[2], scope_pending[2];
static volatile bool scope_flat[2];             // it fell silent: the flat line is still to be drawn
static uint32_t scope_blocks[2], scope_posted_at[2];

void scope_init(void)
{
    for (int v = 0; v < 2; v++) {
        scope_buf[v] = heap_caps_calloc(AUDIO_SCOPE_LEN, sizeof(int16_t), MALLOC_CAP_SPIRAM);
        if (!scope_buf[v]) scope_buf[v] = calloc(AUDIO_SCOPE_LEN, sizeof(int16_t));
    }
}

// once a block, also while the voice is silent and not rendered: else its flat line never came
void scope_tell(int vid, bool sounding)
{
    const uint32_t b = ++scope_blocks[vid];
    if (scope_on[vid] && !sounding) scope_flat[vid] = true;
    scope_on[vid] = sounding;
    // a frame every ~0.2 s while sounding, and one after it fell silent (the flat line; short notes: not
    // one for each)
    const bool due = (sounding || scope_flat[vid]) && b - scope_posted_at[vid] >= SCOPE_POST_BLOCKS;
    const bool stale = scope_pending[vid] && b - scope_posted_at[vid] >= SCOPE_STALE_BLOCKS;
    if (due && (!scope_pending[vid] || stale) && audio_ui_queue) {
        ui_ev_ts_t ev = {.event = EV_SCOPE_READY, .event_data = (void *)(intptr_t)vid};
        if (xQueueSend(audio_ui_queue, &ev, 0) == pdTRUE) {
            scope_pending[vid] = true;
            scope_flat[vid] = false;
            scope_posted_at[vid] = b;
        }
    }
}

SMALL_HOT static void scope_push(int vid, const float *x, int frames, bool sounding)
{
    if (!scope_buf[vid]) return;
    uint32_t p = scope_pos[vid];
    for (int i = 0; i < frames; i++) {
        float v = x[i] * 32767.0f;
        if (v > 32767.0f) v = 32767.0f;
        if (v < -32768.0f) v = -32768.0f;
        scope_buf[vid][(p + i) % AUDIO_SCOPE_LEN] = (int16_t)v;
    }
    scope_pos[vid] = p + frames;
    scope_tell(vid, sounding);
}

bool audioScopeRead(int vid, int16_t *dst, int n, float *period)
{
    if (vid < 0 || vid > 1 || n <= 0 || n > AUDIO_SCOPE_LEN || !scope_buf[vid]) return false;
    const uint32_t end = scope_pos[vid];
    for (int i = 0; i < n; i++)
        dst[i] = scope_buf[vid][(end - n + i) % AUDIO_SCOPE_LEN];
    if (period) {
        // (the WORM's speech has no note: 0)
        const float hz = voice_engine_is_worm(vid) || voice_engine_is_link(vid) ? 0.0f : 440.0f * powf(2.0f, (macro_note[vid] - 69.0f) / 12.0f);
        *period = hz > 1.0f ? 44100.0f / hz : 0.0f;
    }
    return scope_on[vid];
}

bool audioScopeSounds(int vid) { return scope_on[vid]; }

void audioScopeFlat(int vid, bool wanted) { if (!scope_on[vid]) scope_flat[vid] = wanted; }

void audioScopeDone(int vid)
{
    if (vid >= 0 && vid < 2) scope_pending[vid] = false;
}

static IRAM_ATTR float macro_osc_note(int vid)
{
    float semis = ui_params[vid].is_pitch_cv_active ? pitch_cv_free[vid]
                                                    : 12.0f * fast_log2f(voice[vid].playback_engine.pitch_increment);
    const float m = speed_mod_factor(vid);
    semis += m > 0.0f ? 12.0f * fast_log2f(m) : -120.0f;   // (log2f: logf from flash)
    if (!(semis > -120.0f)) semis = -120.0f;    // speed 0 (and NaN): far below hearing
    return 60.0f + semis;
}

// The CV matrix on the Macro Osc: the CV (-1..1, 0 at 0 V or a pot's middle) times the
// row's amount, added to what the menu sets. The model is taken at each trigger: a CV
// wavering between two models would otherwise start the model afresh again and again.
static macro_osc_data_t macro_applied[2];       // the menu's settings
static bool macro_applied_once[2];
static macro_osc_params_t macro_sent[2];        // what plays: with the matrix
static int macro_model_off[2];                  // the model CV's, in models

static IRAM_ATTR float macro_value(int vid, matrix_param_t v0, uint8_t percent)
{
    return clampf(percent * 0.01f + mod_add[mtx_dst(vid, v0)], 0.0f, 1.0f);
}

// once a block, and at a trigger (struck): sent on only when something changed
static IRAM_ATTR void macro_update(int vid, bool struck)
{
    const macro_osc_data_t *m = &macro_applied[vid];
    if (!macro_applied_once[vid])
        return;
    const int by = mtx_dst(vid, MTX_V0_MO_MODEL);
    if (!mod_n[by])
        macro_model_off[vid] = 0;
    else if (struck)
        macro_model_off[vid] = (int)lroundf(mod_add[by] * (MACRO_OSC_MODELS - 1));
    int model = m->model + macro_model_off[vid];
    model = model < 0 ? 0 : model >= MACRO_OSC_MODELS ? MACRO_OSC_MODELS - 1 : model;
    macro_osc_params_t p;
    memset(&p, 0, sizeof(p));                   // (compared below, padding included)
    p.model = model;
    p.harmonics = macro_value(vid, MTX_V0_MO_HARMONICS, m->harmonics);
    p.timbre = macro_value(vid, MTX_V0_MO_TIMBRE, m->timbre);
    p.morph = macro_value(vid, MTX_V0_MO_MORPH, m->morph);
    p.decay = macro_value(vid, MTX_V0_MO_DECAY, m->decay);
    p.lpg_colour = m->lpg_colour * 0.01f;
    p.lpg = m->lpg;
    p.aux = m->aux;
    if (memcmp(&p, &macro_sent[vid], sizeof(p)) == 0)
        return;
    macro_sent[vid] = p;
    macro_osc_set(vid, &p);
}

int audioMacroModel(int vid) { return vid >= 0 && vid < 2 ? macro_sent[vid].model : 0; }
void audioMacroValues(int vid, float v[4])
{
    const macro_osc_params_t *p = &macro_sent[vid & 1];
    v[0] = p->harmonics;
    v[1] = p->timbre;
    v[2] = p->morph;
    v[3] = p->decay;
}

void macro_start(int vid)
{
    macro_update(vid, true);
    macro_osc_trigger(vid);
}

static IRAM_ATTR void macro_block(int vid)
{
    macro_note[vid] = macro_osc_note(vid);
    voice_pitch_oct[vid] = (macro_note[vid] - 60.0f) * (1.0f / 12.0f);
    macro_update(vid, false);
}

// the gate: from a trigger until then
static inline bool voice_gate(int vid)
{
    const int st = voice[vid].adsr.adsr_state;
    return st != OFF && st != R && !let_go[vid];
}

static IRAM_ATTR void macro_render(int vid, float *left, float *right, int frames)
{
    (void)right;
    macro_osc_render(vid, macro_note[vid], voice_gate(vid), left, NULL, frames);
    scope_push(vid, left, frames, voice[vid].adsr.adsr_state != OFF);       // the live waveform while it sounds
}

// Aux on: OUT on the left, AUX on the right (the chain in stereo, Pan balances them)
static IRAM_ATTR void macro_render_aux(int vid, float *left, float *right, int frames)
{
    macro_osc_render(vid, macro_note[vid], voice_gate(vid), left, right, frames);
    scope_push(vid, left, frames, voice[vid].adsr.adsr_state != OFF);       // its OUT
}

static const voice_engine_t macro_engine = {
    .name = "Macro Osc",
    .mono = true,
    .start = macro_start,
    .block = macro_block,
    .render = macro_render,
};

static const voice_engine_t macro_engine_aux = {
    .name = "Macro Osc",
    .mono = false,
    .start = macro_start,
    .block = macro_block,
    .render = macro_render_aux,
};

// ---- the WORM (components/worm): speech synthesizers. What sets a sample's speed sets its
// speed (Pitch, Pitch CV, Playback Speed), times its own Speed; the matrix as on the Macro Osc.
static worm_data_t worm_applied[2];             // the menu's settings
static worm_params_t worm_sent[2];              // what plays: with the matrix
static int worm_mode_off[2];                    // the mode CV's, in modes
volatile bool worm_wanted;               // its task is started by audio_monitor_task

SMALL_HOT static void worm_update(int vid, bool struck)
{
    const worm_data_t *w = &worm_applied[vid];
    const int by = mtx_dst(vid, MTX_V0_WORM_MODE);
    if (!mod_n[by])
        worm_mode_off[vid] = 0;
    else if (struck)
        worm_mode_off[vid] = (int)lroundf(mod_add[by] * (WORM_MODES - 1));
    const int mode = w->mode + worm_mode_off[vid];
    worm_params_t p = {.mode = mode < 0 ? 0 : mode >= WORM_MODES ? WORM_MODES - 1 : mode,
                       .once = w->once, .extras = w->extras};
    p.x = macro_value(vid, MTX_V0_WORM_X, w->x);
    p.y = macro_value(vid, MTX_V0_WORM_Y, w->y);
    p.z = macro_value(vid, MTX_V0_WORM_Z, w->z);
    // Speed 0..1: 1/8 to 4 times
    const float oct = macro_value(vid, MTX_V0_WORM_SPEED, w->speed) * 5.0f - 3.0f + voice_pitch_oct[vid];
    const float speed = oct > 4.0f ? 16.0f : oct < -10.0f ? 0.0f : fast_exp2f(oct), max = worm_max_speed(p.mode, voice_engine_is_worm(1 - vid));
    p.speed = speed > max ? max : speed;
    worm_sent[vid] = p;
    worm_voice_set(vid, &p);
}

int audioWormMode(int vid) { return vid >= 0 && vid < 2 ? worm_sent[vid].mode : 0; }
void audioWormValues(int vid, float v[4])
{
    const worm_params_t *p = &worm_sent[vid & 1];
    v[0] = p->x;
    v[1] = p->y;
    v[2] = p->z;
    v[3] = p->speed;
}

static void worm_start(int vid)
{
    worm_update(vid, true);
    worm_voice_trigger(vid);
}

SMALL_HOT static void worm_block(int vid)
{
    // normal speed at 0 V, not at +2 V as a sample: with no cable in Pitch CV it speaks as recorded
    const float zero = ui_params[vid].is_pitch_cv_active ? CV_PITCH_ROOT_V : 0.0f;
    voice_pitch_oct[vid] = (macro_osc_note(vid) - 60.0f) * (1.0f / 12.0f) + zero;
    worm_update(vid, false);
}

SMALL_HOT static void worm_voice(int vid, float *left, float *right, int frames)
{
    (void)right;
    worm_voice_render(vid, left, frames);
    scope_push(vid, left, frames, voice[vid].adsr.adsr_state != OFF);
}

const voice_engine_t worm_engine = {
    .name = "WORM",
    .mono = true,
    .start = worm_start,
    .block = worm_block,
    .render = worm_voice,
};

// ---- sound that comes over the network (net_in.h, Link Audio): Source > Link of one voice or of both.
// Pitch and speed do nothing to it
static net_in_t *volatile live_in;
static volatile bool live_ready;
static volatile int live_voice = -1;            // (the harness's: this voice, whatever its Source)
static float live_buf[2][BUF_SZ / 2];           // the block, for both voices
static bool live_got;
static int live_at[2];

static void live_start(int vid) { (void)vid; if (live_ready) net_in_note(live_in); }
SMALL_HOT static void live_block(int vid) { voice_pitch_oct[vid] = 0.0f; }

// each block, the voice silent or not: which beat it is; what nobody listened to goes
SMALL_HOT __attribute__((noinline)) void live_beat(void)
{
    live_got = false;
    live_at[0] = live_at[1] = 0;
    if (!live_ready) return;
    if (clock_cv) {         // (the module goes by a clock at a CV, not by Link)
        const float at = link_beat();
        net_in_now(live_in, (int)at, at - (int)at);
    } else net_in_now(live_in, beats.beat, beats.part);
    net_in_skip(live_in);
}

SMALL_HOT static void live_render(int vid, float *left, float *right, int frames)
{
    if (!live_got) {
        if (live_ready) net_in_get(live_in, live_buf[0], live_buf[1], BUF_SZ / 2);
        else memset(live_buf, 0, sizeof(live_buf));
        live_got = true;
    }
    const int at = live_at[vid], n = at + frames > BUF_SZ / 2 ? BUF_SZ / 2 - at : frames;
    memcpy(left, live_buf[0] + at, n * sizeof(float));
    memcpy(right, live_buf[1] + at, n * sizeof(float));
    live_at[vid] = at + n;
    scope_push(vid, left, frames, voice[vid].adsr.adsr_state != OFF);
}

const voice_engine_t link_engine = {
    .name = "Link",
    .mono = false,
    .start = live_start,
    .block = live_block,
    .render = live_render,
};

void audioLiveIn(int vid, net_in_t *from)
{
    if (from) live_in = from;
    live_ready = from != NULL;
    live_voice = from ? vid : -1;
}

const voice_engine_t *voice_engine[2] = {&sampler_engine, &sampler_engine};

// Voice > Macro Osc: the voice's source and the Macro Osc's settings, from the menu's
// parameters (once a block: a comparison unless they changed). A voice that is playing
// goes on with its new source from the start (the filters cleared: the sampler's right
// channel was not run by the Macro Osc).
IRAM_ATTR void apply_source(int vid, const macro_osc_data_t *m, const worm_data_t *w)
{
    worm_applied[vid] = *w;
    if (!macro_applied_once[vid] || memcmp(m, &macro_applied[vid], sizeof(*m)) != 0)
    {
        macro_applied[vid] = *m;
        macro_applied_once[vid] = true;
        macro_update(vid, false);
    }
    const voice_engine_t *want = &sampler_engine;
    if (m->source == VOICE_SOURCE_MACRO_OSC && macro_osc_ok[vid])
        want = m->aux ? &macro_engine_aux : &macro_engine;
    if (m->source == VOICE_SOURCE_WORM)
    {
        want = &worm_engine;
        worm_wanted = true;
    }
    if (m->source == VOICE_SOURCE_LINK || live_voice == vid) want = &link_engine;
    if (want == voice_engine[vid])
        return;
    const bool same_source = want->start == voice_engine[vid]->start;   // Aux on or off: no restart
    voice_engine[vid] = want;
    worm_voice_both(voice_engine_is_worm(0) && voice_engine_is_worm(1));
    vfilter_reset(&vfilter[vid]);
    if (voice[vid].adsr.adsr_state != OFF && !same_source)
        want->start(vid);
}

const char *audioEngineName(int vid) { return vid >= 0 && vid < 2 ? voice_engine[vid]->name : "?"; }
float audioMacroNote(int vid) { return vid >= 0 && vid < 2 ? macro_note[vid] : 0.0f; }
