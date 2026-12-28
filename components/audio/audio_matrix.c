// What moves the sound: the CV inputs, the tempo, the LFOs, and the CV Matrix that takes them (and the
// envelopes: audio_envelopes.c) to their destinations. Once a block: controls_block. What it shares with the
// audio engine's other files: audio_priv.h
#include "audio_priv.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "audio_utils.h"
#include "cv_cal.h"
#include "esp_timer.h"
#include "fast_math.h"
#include "lfo.h"
#include "modulation.h"
#include "tape_deck.h"
#include "tempo.h"

// The CV Matrix. Once a block matrix_block adds up, for each destination, what its connections do to it:
// mod_add, and mod_mul for what CVs scale (how, says the destination's kind); its users only read those
mtx_row_t mtx_rows[MTX_ROWS];
uint8_t matrix_used[MTX_ROWS], n_matrix_used;    // the rows that do something
uint8_t mod_n[MTX_COUNT];               // how many of them a destination has
float mod_add[MTX_COUNT], mod_mul[MTX_COUNT];    // 0 and 1 without one
uint8_t speed_cv[2];                    // CVs on a voice's Speed: SPEED_CV and which way they turn it
static int8_t clock_src = -1;           // the CV with the tempo's clock
static uint16_t lfo_triggers;           // bit k: LFO k plays a voice
static QueueHandle_t m_event_queue;

// Pitch CV (CV 1 for voice 0, CV 2 for voice 1): V/oct through the jack's calibration
// (cv_cal.h), worked out once a block. A one-pole low-pass (about 7 ms) takes out the ADC's
// noise; Semitones rounds to the nearest note with hysteresis, so a reading on a note's
// edge does not flicker. At CV_PITCH_ROOT_V (+2 V) the sample plays at its own pitch, as
// with the old firmware; the Pitch setting transposes on top. Up to PB_MAX_OCTAVES
// (two: +4 V); down to five octaves.
#define PITCH_CV_LP 0.1f            // per block of 32 frames
#define PITCH_CV_HYST 0.2f          // semitones beyond the half-way point before the note changes
#define PITCH_CV_MIN_SEMIS (-60.0f)
#define PITCH_CV_MAX_SEMIS (12.0f * PB_MAX_OCTAVES)
static float pitch_cv_semis[2];     // smoothed, unquantized
static float pitch_cv_note[2];      // the quantized note
float pitch_cv_inc[2] = {1.0f, 1.0f};
float pitch_cv_free[2];      // semitones before the sampler's limits (the Macro Osc's)
static bool pitch_cv_started[2];

IRAM_ATTR void pitch_cv_update(int vid, uint16_t reading)
{
    if (!ui_params[vid].is_pitch_cv_active) {
        pitch_cv_started[vid] = false;
        return;
    }
    float semis = (cv_volts(vid, reading) - CV_PITCH_ROOT_V) * 12.0f;
    if (!pitch_cv_started[vid]) {
        pitch_cv_started[vid] = true;
        pitch_cv_semis[vid] = semis;
        pitch_cv_note[vid] = roundf(semis);
    } else {
        pitch_cv_semis[vid] += PITCH_CV_LP * (semis - pitch_cv_semis[vid]);
    }
    float s = pitch_cv_semis[vid];
    if (ui_params[vid].is_pitch_cv_quantized) {
        if (fabsf(s - pitch_cv_note[vid]) > 0.5f + PITCH_CV_HYST) pitch_cv_note[vid] = roundf(s);
        s = pitch_cv_note[vid];
    }
    s += (float)(ui_params[vid].pitch - 12);
    pitch_cv_free[vid] = s;
    if (s < PITCH_CV_MIN_SEMIS) s = PITCH_CV_MIN_SEMIS;
    if (s > PITCH_CV_MAX_SEMIS) s = PITCH_CV_MAX_SEMIS;
    pitch_cv_inc[vid] = fast_exp2f(s * (1.0f / 12.0f));   // (exp2f: powf from flash, 15 to 40 us a block)
}

// The CV inputs as the audio task reads them, and a measurement for the calibration
// (More > Calibrate CV): the mean and spread of each jack's readings over a while
volatile uint16_t cv_now[MTX_SOURCES];
static volatile bool cv_swap67;     // Antumbra's version of the module has CV 6 and 7 the other way round
static volatile int cv_meas_on;
static uint32_t cv_meas_n;
static uint64_t cv_meas_sum[CV_CAL_JACKS], cv_meas_sq[CV_CAL_JACKS];
static uint16_t cv_meas_min[CV_CAL_JACKS], cv_meas_max[CV_CAL_JACKS];

IRAM_ATTR static void cv_take(const uint16_t *ctrl)
{
    for (int ch = 0; ch < CV_JACKS; ch++) cv_now[ch] = ctrl[ch];
    if (!cv_meas_on) return;
    for (int ch = 0; ch < CV_CAL_JACKS; ch++) {
        uint16_t v = ctrl[ch];
        cv_meas_sum[ch] += v;
        cv_meas_sq[ch] += (uint64_t)v * v;
        if (v < cv_meas_min[ch]) cv_meas_min[ch] = v;
        if (v > cv_meas_max[ch]) cv_meas_max[ch] = v;
    }
    cv_meas_n++;
}

void audioCVSwap67(bool on) { cv_swap67 = on; }

// ---- the tempo (Play > Tempo): the menu's, or a clock's at a CV jack
volatile uint8_t clock_cv, clock_pulses = 4;     // the CV Matrix's row for it (0: none), and a beat's pulses
static clock_in_t clock_in;             // the audio task's
beat_t beats;
volatile float tempo_now = TEMPO_DEFAULT;
static volatile bool clock_runs;

void audioClockPulses(int pulses) { clock_pulses = pulses; }

static struct { bool on; uint32_t at; float beat, bpm; } follow[2];    // the one in use, and the next
static atomic_int follow_i;

void audioFollow(bool on, uint32_t at_us, float beat, float bpm)
{
    const int i = !atomic_load(&follow_i);
    follow[i].on = on;
    follow[i].at = at_us;
    follow[i].beat = beat;
    follow[i].bpm = bpm;
    atomic_store(&follow_i, i);
}

float audioTempo(int *clock)
{
    if (clock) *clock = clock_cv ? clock_runs : -1;
    return tempo_now;
}

// (noinline: once a block, so they need not take IRAM within audio_task)
__attribute__((noinline)) void tempo_use(int menu_bpm)
{
    tempo_now = clock_cv && clock_in.bpm > 0.0f ? clock_in.bpm : menu_bpm;
}

// Ableton Link's beat (audioFollow), carried on from its last word to now
__attribute__((noinline)) float link_beat(void)
{
    const int f = atomic_load(&follow_i);
    float at = follow[f].beat + (uint32_t)((uint32_t)esp_timer_get_time() - follow[f].at) * follow[f].bpm * (1.0f / 60e6f);
    while (at >= BEATS_ROUND) at -= BEATS_ROUND;
    return at;
}

static __attribute__((noinline)) void tempo_follow(void)
{
    tempo_now = follow[atomic_load(&follow_i)].bpm;
    beat_follow(&beats, link_beat(), tempo_now);
}

static IRAM_ATTR __attribute__((noinline)) void tempo_block(const uint16_t *cv, int menu_bpm)
{
    static uint8_t had_cv, had_pulses;
    const uint8_t pulses = clock_pulses;
    const uint8_t in = clock_src + 1;
    clock_cv = in;
    if (in != had_cv || pulses != had_pulses) clock_in_reset(&clock_in);
    had_cv = in;
    had_pulses = pulses;
    if (in) clock_in_block(&clock_in, cv[in - 1], pulses);
    clock_runs = in && clock_in.running;
    static bool followed;
    const bool follows = follow[atomic_load(&follow_i)].on && !in;
    if (follows != followed) beats.clocked = false;     // (from the other's beats at once)
    followed = follows;
    if (follows) {
        tempo_follow();
        return;
    }
    tempo_use(menu_bpm);
    beat_block(&beats, in ? &clock_in : NULL, pulses, tempo_now);
}

// ---- the LFOs (lfo.c): the matrix's sources after the CVs. Their values go where the CVs' readings are,
// 2048 for 0, so that what moves around a CV's middle takes both alike; what a CV moves from
// 0 up (or cuts down) adds an LFO to its setting (matrix_block)
static lfo_t lfos[LFOS];
uint8_t lfo_restart;             // since the last block: bit 0, 1 the voices' triggers, 2, 3 their inputs'
uint16_t matrix_trig;            // bit 0, 1: the matrix holds the voice's trigger; 2 on: envelope's; TRIG_TAPE on: the tape's
#define TRIG_TAPE (2 + ENVS)
bool tape_moved;                 // the matrix has something of the tape's

static float lfo_level[LFOS];           // each one's Level, with the matrix on it
static uint32_t lfo_moved;              // bit k: the matrix moves a setting of LFO k
static uint32_t lfo_used;               // bit k: LFO k moves something
#define LFO_SPEED_OCT 4.0f              // LFO n Speed at 100 %: up to 16 times as fast, or as slow

static inline bool is_trigger(int dst) { return (dst >= MTX_V0_TRIGGER && dst < MTX_E0_TRIGGER + ENVS) || (dst >= MTX_TAPE_PLAY && dst <= MTX_TAPE_PREV); }

// V1 and V2 Trigger, Env n Trigger: high while a source times its amount is above about 1 V (a fifth of an LFO's
// height). An LFO counts without its glide, in which a short pulse got lost. One that rises while another
// holds the trigger lets go of it for a block, so that it strikes too
static IRAM_ATTR __attribute__((noinline)) void trigs_block(const uint16_t *cv)
{
    uint16_t held = 0, struck = 0;
    for (int k = 0; k < n_matrix_used; k++)
    {
        const int row = matrix_used[k], src = mtx_rows[row].src, dst = mtx_rows[row].dst;
        if (!is_trigger(dst)) continue;
        const uint16_t bit = 1 << (dst >= MTX_TAPE_PLAY ? TRIG_TAPE + dst - MTX_TAPE_PLAY : dst - MTX_V0_TRIGGER);
        const float x = mtx_rows[row].amt * (mtx_rows[row].inverted ? -1.0f : 1.0f) *
                        (src >= CV_JACKS && src < MTX_ENVS ? lfos[src - CV_JACKS].raw * lfo_level[src - CV_JACKS] : (cv[src] - 2048.0f) * (1.0f / 2047.0f));
        const bool was = mtx_rows[row].high;
        mtx_rows[row].high = x > 0.2f || (was && x >= 0.1f);
        if (mtx_rows[row].high) held |= bit;
        if (mtx_rows[row].high && !was) struck |= bit;
    }
    matrix_trig = held & ~(struck & matrix_trig);
}

// The tape by the matrix: Play as its button (each trigger starts or stops it), Rec while held, the parts, the tracks' levels.
// During the game no triggers, as from its buttons: Rec is let go of, and one held on to its end starts nothing
__attribute__((noinline)) void tape_block(void)
{
    static uint8_t was;
    static bool rec_held;
    const uint8_t trig = matrix_trig >> TRIG_TAPE & 15, begin = game_wanted ? 0 : trig & ~was;
    if (begin & 1) deck_button(0, true);
    const bool rec = (trig & 2) && !game_wanted && (rec_held || (begin & 2));
    if (rec != rec_held) deck_button(1, rec_held = rec);
    if (begin & 4) deck_part_trigger(1);
    if (begin & 8) deck_part_trigger(-1);
    was = trig;
    for (int k = 0; k < DECK_TRACKS; k++) deck_track_moved(k, mod_n[MTX_TAPE_L0 + k] > 0, mod_add[MTX_TAPE_L0 + k], mod_mul[MTX_TAPE_L0 + k]);
}

bool src_unipolar[LFOS + ENVS];   // an inner source goes one way from 0 (an envelope always)

// the LFOs' settings with the matrix on them (as it was a block ago)
static __attribute__((noinline)) const lfo_data_t *lfos_moved(const lfo_data_t *set, lfo_data_t *to)
{
    memcpy(to, set, LFOS * sizeof(*to));
    for (int k = 0; k < LFOS; k++)
    {
        if (!(lfo_moved >> k & 1)) continue;
        lfo_data_t *l = &to[k];
        const int d = MTX_L0_LEVEL + 4 * k;
        lfo_level[k] = modulated_level(d, l->level * 0.01f, 1.0f);
        const float by = mod_add[d + MTX_L0_SPEED - MTX_L0_LEVEL];
        l->hz100 = clampf(l->hz100 * fast_exp2f(LFO_SPEED_OCT * by), LFO_HZ_MIN, LFO_HZ_MAX);
        l->div = clampf(l->div - roundf(by * (LFO_DIVS / 2)), 0, LFO_DIVS - 1);
        l->width = clampf(l->width + 100.0f * mod_add[d + MTX_L0_WIDTH - MTX_L0_LEVEL], 1, 99);
        l->chance = clampf(l->chance + 100.0f * mod_add[d + MTX_L0_CHANCE - MTX_L0_LEVEL], 0, 100);
    }
    return to;
}

static IRAM_ATTR __attribute__((noinline)) void lfos_block(const lfo_data_t *set, uint16_t *cv)
{
    const uint8_t trig = lfo_restart;
    lfo_restart = 0;
    float out[LFOS];
    uint8_t restart[LFOS];
    lfo_data_t moved[LFOS];
    if (lfo_moved) set = lfos_moved(set, moved);
    for (int k = 0; k < LFOS; k++)
    {
        // one that triggers a voice begins again by the input alone: two could go on setting off one another
        const bool triggers = lfo_triggers >> k & 1;
        if (lfos[k].seed == 0) lfos[k].seed = ((uint32_t)esp_timer_get_time() + k) * 2654435761u | 1;   // not all the same chances
        restart[k] = set[k].restart ? 1 << (set[k].restart - 1 + (triggers ? 2 : 0)) : 0;
    }
    lfo_block_all(lfos, set, LFOS, &beats, restart, trig, lfo_moved, ~lfo_used, out);
    for (int k = 0; k < LFOS; k++)
    {
        src_unipolar[k] = set[k].unipolar;
        if (!(lfo_moved >> k & 1)) lfo_level[k] = set[k].level * 0.01f;
        out[k] *= lfo_level[k];
        cv_now[CV_JACKS + k] = cv[CV_JACKS + k] = 2048.5f + 2047.0f * out[k];
    }
    envs_source(cv);
    trigs_block(cv);
}

uint16_t audioCVReading(int ch) { return ch >= 0 && ch < MTX_SOURCES ? cv_now[ch] : 0; }

void audioCVMeasureStart(void)
{
    cv_meas_on = 0;
    __sync_synchronize();
    cv_meas_n = 0;
    for (int ch = 0; ch < CV_CAL_JACKS; ch++) {
        cv_meas_sum[ch] = cv_meas_sq[ch] = 0;
        cv_meas_min[ch] = 0xffff;
        cv_meas_max[ch] = 0;
    }
    __sync_synchronize();
    cv_meas_on = 1;
}

int audioCVMeasureEnd(cv_measure_t *m)
{
    cv_meas_on = 0;
    __sync_synchronize();
    uint32_t n = cv_meas_n;
    for (int ch = 0; ch < CV_CAL_JACKS; ch++) {
        double mean = n ? (double)cv_meas_sum[ch] / n : 0.0;
        double var = n ? (double)cv_meas_sq[ch] / n - mean * mean : 0.0;
        m->mean[ch] = (float)mean;
        m->sd[ch] = var > 0.0 ? (float)sqrt(var) : 0.0f;
        m->min[ch] = cv_meas_min[ch];
        m->max[ch] = cv_meas_max[ch];
    }
    m->n = (int)n;
    return (int)n;
}

void audioPitchCV(int vid, float *volts, float *semis, float *speed)
{
    *volts = pitch_cv_semis[vid] / 12.0f + CV_PITCH_ROOT_V;
    *semis = ui_params[vid].is_pitch_cv_quantized ? pitch_cv_note[vid] : pitch_cv_semis[vid];
    *speed = ui_params[vid].is_pitch_cv_active ? pitch_cv_inc[vid] : 0.0f;
}

// The matrix's Speed for the sampler and the Macro Osc: a CV's distance from its middle, up
// to its amount; the voice's own speed is multiplied with it. An LFO goes up and down from the
// voice's speed, to a standstill and twice as fast at 100 %; on Pitch a source goes an octave up and down.
IRAM_ATTR float speed_mod_factor(int vid)
{
    const int d = mtx_dst(vid, MTX_V0_PB_SPEED), pitch = mtx_dst(vid, MTX_V0_PITCH);
    float m = clampf(1.0f + mod_add[d], 0.0f, 2.0f) * mod_mul[d];
    if (mod_add[pitch] != 0.0f) m *= fast_exp2f(mod_add[pitch]);
    return m;
}

// ---- the CV Matrix's sums. A negative amount: the destination gets the CV turned round, with the amount as a
// positive one. 2048 (no modulation where a CV goes both ways) stays 2048.
// What a CV (0 to 1, or -1 to 1 from its middle) does by the destination's kind; an LFO is always added,
// -1 to 1 times its amount. With one connection each is as it was before a destination could have more
enum { MK_BOTH = 0,     // added, -1 to 1
       MK_UP,           // added, 0 to 1
       MK_DRIVE,        // as MK_UP, but turned round it goes down
       MK_LEVEL,        // scales: as much as the CV lets through, at most its amount
       MK_SETTING,      // scales what is left to the setting's end (modulated_setting)
       MK_LOOP_END,     // scales it down, a rising CV less
       MK_PAN, MK_SPEED, MK_VOCT, MK_SLICE,
       MK_OPENS,        // an envelope on a level: from as far down as its amount says up to the setting
       MK_NONE };       // the clock and the triggers: not a value

const uint8_t env_dst[ENVS] = {MTX_E0_ATTACK, MTX_E1_ATTACK, MTX_E2_ATTACK, MTX_E3_ATTACK};     // then Decay, Sustain, Release

static int kind_of(int dst)
{
    for (int vid = 0; vid < 2; vid++)
    {
        static const uint8_t kinds[][2] = {
            {MTX_V0_VOLUME, MK_LEVEL}, {MTX_V0_DLY_SEND, MK_LEVEL}, {MTX_V0_PAN, MK_PAN}, {MTX_V0_PB_SPEED, MK_SPEED},
            {MTX_V0_DIST_DRIVE, MK_DRIVE}, {MTX_V0_FILTER_WIDTH, MK_UP}, {MTX_V0_FILTER_Q, MK_UP}, {MTX_V0_FLT_VOCT, MK_VOCT},
            {MTX_V0_MODE_START, MK_SETTING}, {MTX_V0_MODE_LSTART, MK_SETTING},
            {MTX_V0_MODE_LEND, MK_LOOP_END}, {MTX_V0_SLICE, MK_SLICE}};
        for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
            if (dst == mtx_dst(vid, kinds[i][0])) return kinds[i][1];
    }
    for (int k = 0; k < ENVS; k++) if (dst >= env_dst[k] && dst < env_dst[k] + 4) return MK_SETTING;
    if (dst >= MTX_L0_LEVEL && dst <= MTX_LFOS_END) return (dst - MTX_L0_LEVEL) % 4 ? MK_BOTH : MK_LEVEL;
    if (dst >= MTX_TAPE_L0 && dst <= MTX_TAPE_L3) return MK_LEVEL;
    return dst == MTX_CLOCK || is_trigger(dst) ? MK_NONE : MK_BOTH;
}

// the rows that do something, and what follows from them. (Not once a block: only after a change)
static void route_rows(void)
{
    static uint8_t had[MTX_COUNT];
    memcpy(had, mod_n, sizeof(had));
    memset(mod_n, 0, sizeof(mod_n));
    n_matrix_used = 0;
    clock_src = -1;
    lfo_triggers = 0;
    lfo_moved = lfo_used = 0;
    tape_moved = false;
    for (int d = 0; d < MTX_COUNT; d++) mod_add[d] = 0.0f, mod_mul[d] = 1.0f;
    speed_cv[0] = speed_cv[1] = 0;
    for (int row = 2; row < MTX_ROWS; row++)        // (0 and 1: Pitch CV's, not the matrix's)
    {
        const int dst = mtx_rows[row].dst, src = mtx_rows[row].src;
        if (dst == MTX_CLOCK && src < CV_JACKS && clock_src < 0) clock_src = src;     // (without its amount)
        if (dst == MTX_NONE || mtx_rows[row].amt == 0.0f) continue;
        mtx_rows[row].kind = kind_of(dst);
        if (src >= CV_JACKS && src < MTX_ENVS) lfo_used |= 1u << (src - CV_JACKS);
        if (src >= MTX_ENVS && mtx_rows[row].kind == MK_LEVEL) mtx_rows[row].kind = dst == MTX_V0_VOLUME || dst == MTX_V1_VOLUME ? MK_NONE : MK_OPENS;     // (Volume's: voice_gain)
        if (src >= CV_JACKS && src < MTX_ENVS && (dst == MTX_V0_TRIGGER || dst == MTX_V1_TRIGGER)) lfo_triggers |= 1 << (src - CV_JACKS);
        if (dst >= MTX_L0_LEVEL && dst <= MTX_LFOS_END) lfo_moved |= 1u << (dst - MTX_L0_LEVEL) / 4;
        if (dst >= MTX_TAPE_PLAY && dst <= MTX_TAPE_L3) tape_moved = true;
        mod_n[dst]++;
        matrix_used[n_matrix_used++] = row;
    }
    envs_route();
    // nothing moves these any more: the voice's start and loop points are the settings again (each
    // block they are moved, the last position stayed)
    for (int vid = 0; vid < 2; vid++)
    {
        bool gone = false;
        for (int d = MTX_V0_MODE_START; d <= MTX_V0_MODE_LEND; d++) gone |= had[mtx_dst(vid, d)] && !mod_n[mtx_dst(vid, d)];
        if (!gone) continue;
        voice[vid].playback_engine.sample_start = ui_params[vid].sample_start;
        voice[vid].playback_engine.loop_start = ui_params[vid].loop_start;
        voice[vid].playback_engine.loop_end = ui_params[vid].loop_end;
        trigger_buffer_reload(vid, &file_manipulation_task_handle);
    }
}

// (for size: IRAM is nearly full)
static IRAM_ATTR __attribute__((noinline, optimize("Os", "no-jump-tables"))) void matrix_block(const uint16_t *cv)
{
    speed_cv[0] = speed_cv[1] = 0;
    for (int k = 0; k < n_matrix_used; k++)
    {
        const int d = mtx_rows[matrix_used[k]].dst;
        mod_add[d] = 0.0f;
        mod_mul[d] = 1.0f;
    }
    for (int k = 0; k < n_matrix_used; k++)
    {
        const int row = matrix_used[k], d = mtx_rows[row].dst, src = mtx_rows[row].src;
        int kind = mtx_rows[row].kind;
        const float amt = mtx_rows[row].amt;
        int v = cv[src];
        if (mtx_rows[row].inverted) v = v == 0 ? 4095 : v >= 4095 ? 0 : 4096 - v;
        const bool inner = src >= CV_JACKS;
        if (inner && kind < MK_VOCT) kind = MK_BOTH;
        const float up = (v >> 3) * (1.0f / 512.0f);    // (512 steps: a CV's noise is not to move what has the card read)
        float by = 0.0f, mul = 1.0f;
        switch (kind)
        {
        case MK_BOTH: by = (v - 2048) * (1.0f / 2047.0f); break;
        case MK_UP: by = v * (1.0f / 4095.0f); break;
        case MK_DRIVE: by = v * (1.0f / 4095.0f) - (mtx_rows[row].inverted ? 1.0f : 0.0f); break;
        case MK_LEVEL: mul = up < amt ? up : amt; break;
        case MK_SETTING: mul = 1.0f - up * amt; break;
        case MK_LOOP_END: mul = 1.0f - (1.0f - up) * amt; break;
        case MK_PAN:
            mod_add[d] += 2.0f * up - 1.0f;
            if (amt < mod_mul[d]) mod_mul[d] = amt;
            continue;
        case MK_SPEED:
        {
            const int off = (v >> 3) - 256, vid = d != MTX_V0_PB_SPEED;
            mul = (off < 0 ? -off : off) * (1.0f / 256.0f);
            if (mul > amt) mul = amt;
            speed_cv[vid] |= off == -1 ? SPEED_CV | SPEED_KEEP : SPEED_CV;
            if (off < 0) speed_cv[vid] ^= SPEED_BACK;       // (two of them backwards: forwards)
            break;
        }
        case MK_VOCT:           // volts (calibrated on CV 1-4); 100 %: an octave a volt
            by = src < CV_CAL_JACKS ? cv_volts(src, v) : (v - 2048) * (1.0f / CV_CAL_OTHER_CPV);
            break;
        case MK_SLICE:          // 0 the first, 1 the last; a one-sided LFO's half of the range is all of it
            by = !inner || !src_unipolar[src - CV_JACKS] ? up : mtx_rows[row].inverted ? 2.0f * up : 2.0f * up - 1.0f;
            break;
        case MK_OPENS:
            mul = (v - 2048) * (1.0f / 2047.0f) * amt;
            mul += mtx_rows[row].inverted ? 1.0f : 1.0f - amt;
            break;
        default: continue;
        }
        mod_add[d] += by * amt;
        mod_mul[d] *= mul;
    }
}

IRAM_ATTR static void parse_matrix_params(void)
{
    matrix_event_t ev, *const m_ev = &ev;
    //Fetch matrix events: all there are (a preset's: a half of them would let an envelope's voice sound without it)
    bool some = false;
    while (queue_poll(m_event_queue, m_ev))
    {
        if (m_ev->row >= MTX_ROWS || m_ev->set.src >= MTX_SOURCES || m_ev->set.dst >= MTX_COUNT) continue;
        const int row = m_ev->row;
        if (mtx_rows[row].src != m_ev->set.src || mtx_rows[row].dst != m_ev->set.dst || m_ev->set.amt == 0) mtx_rows[row].high = false;
        mtx_rows[row].src = m_ev->set.src;
        mtx_rows[row].dst = m_ev->set.dst;
        mtx_rows[row].amt = abs(m_ev->set.amt) * 0.01f;
        mtx_rows[row].inverted = m_ev->set.amt < 0;
        some = true;
    }
    if (some) route_rows();
}

// a setting (0 to max) with the matrix on it: CVs move it on towards max, LFOs up and down
IRAM_ATTR float modulated_setting(int d, float set, float max)
{
    if (mod_n[d] == 0) return set;
    return clampf(set + (max - set) * (1.0f - mod_mul[d]) + max * mod_add[d], 0.0f, max);
}

// All of it, once a block, before the voices. cv: the CVs as read, with room after them for the LFOs' and the
// envelopes' values
IRAM_ATTR void controls_block(uint16_t *cv, const effect_data_t *set)
{
    if (cv_swap67)
    {
        const uint16_t cv6 = cv[5];
        cv[5] = cv[6];
        cv[6] = cv6;
    }
    cv_take(cv);
    tempo_block(cv, set->tempo_bpm);
    parse_matrix_params();      // (before the sums: they are the new connections' at once)
    lfos_block(set->lfo, cv);
    matrix_block(cv);
}

void matrix_init(QueueHandle_t events)
{
    m_event_queue = events;
    // every source on nothing
    for (int j = 0; j < MTX_ROWS; j++) mtx_rows[j].src = j < MTX_SOURCES ? j : 0, mtx_rows[j].dst = MTX_NONE;
    route_rows();
}
