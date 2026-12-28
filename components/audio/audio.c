// The audio engine: the audio task and what it does in each block of BUF_SZ / 2 frames: the voices' triggers,
// each voice's chain (its source, then envelope, distortion, filter, pan, sends), the effects, the output to the
// codec. Beside it: audio_sampler.c (the sounds from the card), audio_engines.c (the other sources),
// audio_matrix.c (CVs, tempo, LFOs, the CV Matrix), audio_envelopes.c; what they share is in audio_priv.h
#include "audio_priv.h"
#include <math.h>
#include <string.h>
#include <strings.h>
#include "driver/gpio.h"
#include "driver/i2s.h"
#include "esp_timer.h"
#include "adsr.h"
#include "audio_utils.h"
#include "chorus.h"
#include "compressor.h"
#include "cv_cal.h"
#include "delay.h"
#include "distortion.h"
#include "envelope.h"
#include "fast_math.h"
#include "fill_buffer.h"
#include "fixed.h"
#include "game_sound.h"
#include "i2s_per.h"
#include "macro_osc.h"
#include "modulation.h"
#include "pin_defs.h"
#include "preview.h"
#include "recorder.h"
#include "reverb.h"
#include "spi_per.h"
#include "tape_deck.h"
#include "tempo.h"
#include "testharness.h"
#include "ui_events.h"
#include "vfilter.h"
#include "worm.h"

#define DELAY_MAX_LENGTH_MS 1500.0f
#define DIVISOR 0.0000000004656612873077392578125f // is 1.0f/2^31

voice_t voice[2];
ui_param_holder_t ui_params[2];
static void (*play_modes[])(void *, void *, void *) = {fill_buffer_one_shot, fill_buffer_loop, fill_buffer_pipo, fill_buffer_one_shot};

static QueueHandle_t control_queue = NULL;
static QueueHandle_t ui_parameter_queue[2] = {NULL};
static QueueHandle_t effect_parameter_queue = NULL;
static QueueHandle_t playbackspeed_state_queue[2] = {NULL};
static QueueHandle_t mode_handle[2] = {NULL};
QueueHandle_t audio_ui_queue = NULL;
static TaskHandle_t audio_task_h;

// trig mode, usin stdatomic here as the variable may be changed from another thread / core
atomic_bool trigModeLatch[2] = {false, false};

int note_release[2] = {-1, -1};             // the gate went low before the note began: frames of the note until its release
static int fade_release[2] = {-1, -1};      // the same, while the fade of a retrigger ran: for the note after it
static int gate_frames[2];                  // since the gate went high

volatile bool game_wanted;              // the UI task's (audioGame)

// Several connections on a voice's pan: added up; a CV's amount is how far from the middle it goes
static inline float modulated_pan(int vid)
{
    const int d = mtx_dst(vid, MTX_V0_PAN);
    return mod_n[d] ? clampf(ui_params[vid].pan + mod_add[d], -mod_mul[d], mod_mul[d]) : ui_params[vid].pan;
}

// The output before it is cut off at full scale: its peaks since they were last read, and the blocks that
// went over (the screen's meter and its CLIP). Two tasks, no lock: at worst a peak is seen once more
static volatile float out_peak[2];
static volatile bool out_peak_seen;
static volatile uint32_t out_clips;

static IRAM_ATTR void out_level(const float *s)
{
    // (the bits of floats without their sign are in the floats' order: quicker)
    typedef union { float f; int32_t i; } bits_t;
    const bits_t *const v = (const bits_t *)s;
    bits_t tl = {0.0f}, tr = {0.0f};
    for (int i = 0; i < BUF_SZ; i += 2)
    {
        const int32_t a = v[i].i & 0x7fffffff, b = v[i + 1].i & 0x7fffffff;
        if (a > tl.i) tl.i = a;
        if (b > tr.i) tr.i = b;
    }
    const float l = tl.f, r = tr.f;
    if (l > 1.0f || r > 1.0f) out_clips++;
    const bool seen = out_peak_seen;
    if (seen || l > out_peak[0]) out_peak[0] = l;
    if (seen || r > out_peak[1]) out_peak[1] = r;
    if (seen) out_peak_seen = false;
}

void audioOutPeaks(float *l, float *r)
{
    *l = out_peak[0];
    *r = out_peak[1];
    out_peak_seen = true;
}

uint32_t audioOutClips(void) { return out_clips; }

static IRAM_ATTR void float_to_int(int32_t *out, float *in, int32_t len)
{
    const float mul = (8388608.0f);
    float sample;

    for (int i = 0; i < len; i++)
    {
        sample = in[i];
        sample *= mul;
        out[i] = hard_limit(round_float_int(sample)) * 256;   /* 24 bit, left-justified (a shift of a negative value is undefined) */
    }
}

// The voices' distortion. A CV moves the drive from its setting: up to the whole range up
// (amount +100 %) or down (-100 %).
static dist_t dist[2];
// A change of type (on and off too), Keep Level or Snap: the old setting's output faded into
// the new one's over DIST_XFADE samples (6 ms). Taken at once the curve, the level and the 2x
// filters' 9 samples of memory jumped: a pop.
#define DIST_XFADE 256
static dist_t dist_prev[2];
static int dist_xfade[2];       // samples of the fade left

static inline float modulated_drive(int vid)
{
    return clampf(ui_params[vid].dist_step + mod_add[mtx_dst(vid, MTX_V0_DIST_DRIVE)] * DIST_DRIVE_MAX, 0.0f, DIST_DRIVE_MAX);
}

// The voices' filter (vfilter.c). Its share of the voice's sound (0 dry, 1 filtered): Active
// on or off fades it over FILTER_XFADE samples (6 ms); at once it was a pop. Its cutoff, in
// octaves, follows the settings, CVs and Track over about 3 ms (FILTER_GLIDE a block), then
// glides through the block sample by sample.
#define FILTER_XFADE 256
#define FILTER_GLIDE 0.21f          // per block (725 us): 1 - e^(-0.725 / 3)
#define FILTER_CUTOFF_CV_OCT 5.0f   // Flt Cutoff at 100 %: +-5 octaves
vfilter_t vfilter[2];
// Type or Slope changed: the old shape's output (vfilter_prev, its settings kept) faded into
// the new one's over FILTER_XFADE samples; switched at once it popped
static vfilter_t vfilter_prev[2];
static int filter_shape_xf[2];
static float filter_wet[2];
static float filter_oct[2];         // the cutoff as now (log2 Hz)
volatile float filter_live_hz[2];   // for the filter page's marker
float voice_pitch_oct[2];    // the voice's pitch in octaves from its own (Track): the
                                    // sampler's speed, the Macro Osc's note from C4

IRAM_ATTR static void modulateFilterParameter(int vid)
{
    const ui_param_holder_t *u = &ui_params[vid];
    vfilter_params_t p = {u->filter_type, u->filter_slope24, 0.0f, u->filter_res, u->filter_width,
                          u->filter_morph};
    float oct = fast_log2f(u->filter_hz);
    // Cutoff: up or down from the setting (a CV's middle, 0 V on a bipolar jack: none), and V/oct
    oct += mod_add[mtx_dst(vid, MTX_V0_FILTER_BASE)] * FILTER_CUTOFF_CV_OCT + mod_add[mtx_dst(vid, MTX_V0_FLT_VOCT)];
    oct += u->filter_track * voice_pitch_oct[vid];
    // Width and Resonance: added to; Morph: up or down
    p.width += mod_add[mtx_dst(vid, MTX_V0_FILTER_WIDTH)] * VF_WIDTH_MAX;
    p.res += mod_add[mtx_dst(vid, MTX_V0_FILTER_Q)];
    p.morph += mod_add[mtx_dst(vid, MTX_V0_FLT_MORPH)];
    p.res = p.res < 0.0f ? 0.0f : p.res > 1.0f ? 1.0f : p.res;

    const float lo = 4.3219281f, hi = 14.1357092f;          // log2 of 20 Hz and 18 kHz
    oct = oct < lo ? lo : oct > hi ? hi : oct;
    const bool jump = filter_wet[vid] == 0.0f || filter_oct[vid] == 0.0f;   // (just turned on)
    filter_oct[vid] = jump ? oct : filter_oct[vid] + FILTER_GLIDE * (oct - filter_oct[vid]);
    p.hz = fast_exp2f(filter_oct[vid]);
    filter_live_hz[vid] = p.hz;
    if (!jump && (p.type != vfilter[vid].type || p.slope24 != vfilter[vid].slope24))
    {
        vfilter_prev[vid] = vfilter[vid];
        filter_shape_xf[vid] = FILTER_XFADE;
    }
    vfilter_set(&vfilter[vid], &p, jump);
}

// follow: cfg may have changed since the last block (the tempo's), gone to smoothly as with a CV
IRAM_ATTR static void modulateDlyParameters(delay_t *delay, delay_cfg_t cfg, bool follow)
{
    const bool isModulated = follow || (mod_n[MTX_DELAY_TIME] | mod_n[MTX_DELAY_PAN] | mod_n[MTX_DELAY_FB] | mod_n[MTX_DELAY_VOL]);
    if (mod_n[MTX_DELAY_TIME]) cfg.msLength = clampf(cfg.msLength + mod_add[MTX_DELAY_TIME] * DELAY_MAX_LENGTH_MS, 2.0f, DELAY_MAX_LENGTH_MS);
    if (mod_n[MTX_DELAY_PAN]) cfg.pan = clampf(cfg.pan + mod_add[MTX_DELAY_PAN], 0.0f, 1.0f);
    if (mod_n[MTX_DELAY_FB]) cfg.feedback = clampf(cfg.feedback + mod_add[MTX_DELAY_FB], 0.0f, 1.1f);
    if (mod_n[MTX_DELAY_VOL]) cfg.volume = clampf(cfg.volume + mod_add[MTX_DELAY_VOL], 0.0f, 1.1f);
    if (isModulated)
    {
        delay_set_params_smooth(delay, cfg);
    }
}

static __attribute__((noinline)) float delay_note_ms(int note)
{
    const float bpm = tempo_now;
    return tempo_note_ms(tempo_note_played(note, bpm, DELAY_MAX_LENGTH_MS), bpm);
}

// ---- the load monitor: the audio task's work per block (core 1) and the Macro Osc's late
// blocks (its render task on core 0 not done in time: that block silent), counted and
// logged at most every LOAD_LOG_US. It never silences a voice: a voice must not stop
// (2026-12-16: the old guard paused the Macro Osc after 8 late blocks in a row, which a
// short disturbance on core 0 caused; the render task runs ahead, MACRO_OSC_AHEAD, to
// ride out such disturbances instead).
#define LOAD_BLOCK_US 725               // 32 frames at 44100 Hz
#define LOAD_LOG_US 10000000
static volatile uint32_t load_over_blocks, load_late_blocks;
static uint32_t load_logged_over, load_logged_late;
static int64_t load_logged_at;

uint32_t audioOverBlocks(void) { return load_over_blocks; }
uint32_t audioLateBlocks(void) { return load_late_blocks; }

static uint32_t i2s_underruns, i2s_underruns_logged;   // the output ran dry (see i2s_events_poll)

// Silent until start-up has finished, then a fade in over 1024 frames (23 ms). During
// start-up the flash is read and written (settings, the radio's calibration), which stops
// both cores' code for up to 38 ms at a time: the output ran dry and the Macro Osc was late
// (measured 2026-12-16). The simulator starts ready: its tests begin at once.
#ifdef STRAEMPLER_SIM
static volatile bool out_ready = true;
static float out_gain = 1.0f;
#else
static volatile bool out_ready;
static float out_gain;
#endif
#define OUT_FADE_FRAMES 1024
void audioStartupDone(void) { out_ready = true; }
bool audioReady(void) { return out_ready; }

IRAM_ATTR static void startup_gate(float *buf, int n_words)
{
    if (out_gain >= 1.0f) return;
    if (!out_ready) {
        memset(buf, 0, sizeof(float) * n_words);
        return;
    }
    for (int i = 0; i + 1 < n_words; i += 2) {
        buf[i] *= out_gain;
        buf[i + 1] *= out_gain;
        out_gain += 1.0f / OUT_FADE_FRAMES;
        if (out_gain > 1.0f) out_gain = 1.0f;
    }
}

// The game (audioGame): the finished mix (voices, External In, Monitor, the editor's preview,
// delay and reverb) fades out; then the voices are ended, so they take no time, and nothing
// goes into the effects, whose tails die away unheard; the game's sounds (game_sound.c) take the output. At its end the mix fades in again.
bool game_on;                    // faded out: the voices are off
static float game_gain = 1.0f;          // the mix's
void audioGame(bool on) { game_wanted = on; }

// (in flash: the audio task calls it only during the game and its fades)
static __attribute__((noinline)) void game_mix(float *buf, int n_words)
{
    if (!game_wanted) game_on = false;
    if (!game_on) {
        const float step = game_wanted ? -1.0f / OUT_FADE_FRAMES : 1.0f / OUT_FADE_FRAMES;
        for (int i = 0; i + 1 < n_words; i += 2) {
            game_gain += step;
            game_gain = game_gain < 0.0f ? 0.0f : game_gain > 1.0f ? 1.0f : game_gain;
            buf[i] *= game_gain;
            buf[i + 1] *= game_gain;
        }
        if (!game_wanted) game_sound_render(buf, n_words, false);    // (its sounds end)
        if (!game_wanted || game_gain > 0.0f) return;
        game_sound_reset();
        for (int v = 0; v < 2; v++) {
            voice[v].adsr.adsr_state = OFF;
            init_fade(&voice[v]);               // (a retrigger's fade may have been under way)
        }
        envs_off();
        game_on = true;
    }
    memset(buf, 0, sizeof(float) * n_words);
    game_sound_render(buf, n_words, true);
}

// where a hold-up is: the longest waits in i2s_read and i2s_write, and the longest time between
// two blocks' writes, since the last log line; gaps over 1.5 ms counted (normal: 725 us)
#define LONG_GAP_US 1500
static uint32_t wait_rd_max, wait_wr_max, gap_max, long_gaps, long_gaps_logged;
static bool gap_read;           // the block read the input (the loop paced by the input)
uint32_t audioLongGaps(void) { return long_gaps; }

// The audio task never logs: printing waits on the serial console (115200 baud: a 100-character
// line takes about 9 ms), so a line from the audio task stopped the output long enough to run
// it dry (a discontinuity each time; found 2026-12-16 with the underrun count). It leaves what
// is to be said here, and audio_monitor_task (core 0, low priority) says it.
static volatile int mon_prefill_n = -1;
static struct {
    const char *what;
    int ok;
    long long card_ms;
    int readers[2];
    volatile uint32_t n;            // set last: the repair to report
} mon_repair;

IRAM_ATTR static void load_block(int64_t us)
{
    if (us > LOAD_BLOCK_US) load_over_blocks++;
    // a Macro Osc block late this block (macro_osc_late_run: late in a row, 1 = just now)
    for (int v = 0; v < 2; v++)
        if ((voice_engine_is_macro(v) && macro_osc_late_run(v) > 0) ||
            (voice_engine_is_worm(v) && worm_late_run(v) > 0)) load_late_blocks++;
}

// A voice's block: its engine's sound, then what every engine shares (envelope, volume,
// distortion, filter, pan, delay send, the retrigger fade). When a retrigger's fade ends
// mid-block the engine starts again and renders the rest of the block afresh.
// tap: the voice's own signal for the recorder (NULL: not wanted), as it goes into the mix or,
// raw, as its engine renders it
// a voice's volume, pan and Delay Send at its last block's end; on: it sounded then
static inline bool no_fade(const fade_t *f) { return f->state != R && f->state != OFF; }       // (fade_block: all 1)
typedef struct { float vol, l, r, send; bool on; } voice_mix_t;
static voice_mix_t voice_mix[2];

static float voice_tap[2][BUF_SZ];      // the audio task's: a voice's own signal for the recorder
static int32_t voice_tap_i[2][BUF_SZ];

static comp_t voice_comp[2] = {{.gain = 1.0f, .open = 1.0f, .x = 1.0f}, {.gain = 1.0f, .open = 1.0f, .x = 1.0f}};
typedef struct { float *to, gain; } send_t;     // the reverb's, stereo, and the chorus's, mono

static IRAM_ATTR void process_next_audio_block(float *buffer, float *dly_send, const send_t *sends, const comp_data_t *comp,
                                               int32_t buffer_len, int8_t vid, float *tap, bool raw)
{
    const voice_engine_t *eng = voice_engine[vid];
    const int frames = buffer_len / 2;
    float eng_l[BUF_SZ / 2], eng_r[BUF_SZ / 2];
    uint32_t th_c0 = TH_PART_T();

    // the voice's own matrix destinations (voice 1's filter width used voice 0's until 2026-12)
    if (voice[vid].filter_on)
        modulateFilterParameter(vid);

    const float dsend = modulated_level(mtx_dst(vid, MTX_V0_DLY_SEND), ui_params[vid].delay_send, 1.0f);
    const float mod_pan = modulated_pan(vid);
    const bool distorted = ui_params[vid].dist_type != DIST_OFF;
    if (ui_params[vid].dist_type != dist[vid].type || ui_params[vid].dist_level != dist[vid].keep_level ||
        ui_params[vid].dist_snap != dist[vid].snap)
    {
        dist_prev[vid] = dist[vid];     // (a change in a fade: from where it is now, nearly)
        dist_xfade[vid] = DIST_XFADE;
    }
    dist_mix(&dist[vid], ui_params[vid].dist_mix);
    dist_set(&dist[vid], ui_params[vid].dist_type, distorted ? modulated_drive(vid) : 0.0f,
             ui_params[vid].dist_level, ui_params[vid].dist_bits, ui_params[vid].dist_snap);

    TH_PART(TH_P_CH_SETUP, th_c0);
    uint32_t th_r0 = TH_PART_T();
    const bool waited = note_waits(vid);
    eng->render(vid, eng_l, eng_r, frames);
    if (waited) envs_begin(vid, 0);     // (the note's sound came: its envelopes with it)
    TH_PART(vid ? TH_P_V1_RENDER : TH_P_V0_RENDER, th_r0);
    // in passes over the samples (a distortion pass in one go is much cheaper); a fade that
    // ends restarts the engine, and the passes go on from the next sample
    // volume, pan and Delay Send go through the block to where they are now: in steps, 1378 a second,
    // an LFO on them buzzed
    const float vol = modulated_level(mtx_dst(vid, MTX_V0_VOLUME), ui_params[vid].volume, 2.0f);
    // stereo_balance: the far side turned down
    const float pan_l = mod_pan > 0.0f ? 1.0f - mod_pan : 1.0f;
    const float pan_r = mod_pan < 0.0f ? 1.0f + mod_pan : 1.0f;
    voice_mix_t *const mix = &voice_mix[vid];
    if (!mix->on) *mix = (voice_mix_t){vol, pan_l, pan_r, dsend, true};      // (silent until now)
    const float per = 1.0f / frames;
    const float vol_by = (vol - mix->vol) * per, l_by = (pan_l - mix->l) * per, r_by = (pan_r - mix->r) * per,
                send_by = (dsend - mix->send) * per;
    int start = 0;
    while (start < frames)
    {
        const int n = frames - start;
        float *L = eng_l + start, *R = eng_r + start;
        th_c0 = TH_PART_T();
        if (tap && raw)                     // the raw tap: the engine's own output
            for (int i = 0; i < n; i++)
            {
                tap[2 * (start + i)] = L[i];
                tap[2 * (start + i) + 1] = eng->mono ? L[i] : R[i];
            }
        {                                   // envelope and volume (mono: one channel up to the pan)
            float eg[BUF_SZ / 2];
            if (note_waits(vid)) memset(eg, 0, n * sizeof(float));
            else voice_gain(vid, eg, start, n);
            if (note_release[vid] >= 0 && !note_waits(vid) && (note_release[vid] -= n) < 0)
                voice_up(vid);
            float v = mix->vol + vol_by * (start + 1);
            if (eng->mono)
                for (int i = 0; i < n; i++, v += vol_by) L[i] *= eg[i] * v;
            else
                for (int i = 0; i < n; i++, v += vol_by)
                {
                    const float by = eg[i] * v;
                    L[i] *= by;
                    R[i] *= by;
                }
        }
        TH_PART(TH_P_CH_ENV, th_c0);
        th_c0 = TH_PART_T();
        if (dist_xfade[vid] > 0)
        {                                   // the old setting's output, faded into the new one's
            float pl[BUF_SZ / 2], pr[BUF_SZ / 2];
            memcpy(pl, L, n * sizeof(float));
            if (!eng->mono) memcpy(pr, R, n * sizeof(float));
            if (dist_prev[vid].type != DIST_OFF)
            {
                if (eng->mono) dist_block_mono(&dist_prev[vid], pl, n);
                else dist_block(&dist_prev[vid], pl, pr, n);
            }
            if (distorted)
            {
                if (eng->mono) dist_block_mono(&dist[vid], L, n);
                else dist_block(&dist[vid], L, R, n);
            }
            const int left = dist_xfade[vid];
            for (int i = 0; i < n; i++)
            {
                const float w = i < left ? (float)(left - i) * (1.0f / DIST_XFADE) : 0.0f;  // the old one's share
                L[i] += w * (pl[i] - L[i]);
                if (!eng->mono) R[i] += w * (pr[i] - R[i]);
            }
            dist_xfade[vid] = left > n ? left - n : 0;
        }
        else if (distorted)
        {
            if (eng->mono) dist_block_mono(&dist[vid], L, n);
            else dist_block(&dist[vid], L, R, n);
        }
        TH_PART(TH_P_CH_DIST, th_c0);
        th_c0 = TH_PART_T();
        // filters, pan, delay and reverb sends, fade, the mix: up to the sample at which the
        // fade ends (then the engine starts again and the passes go on from the next sample)
        float g0[BUF_SZ / 2], g1[BUF_SZ / 2];
        const bool still = no_fade(&voice[vid].fade[0]) && no_fade(&voice[vid].fade[1]) && l_by == 0.0f && r_by == 0.0f && send_by == 0.0f;
        const int m = fade_block(&voice[vid].fade[0], g0, n);
        fade_block(&voice[vid].fade[1], g1, m);
        {
            const bool filter_on = voice[vid].filter_on;   // (Active, modulation.c)
            float wet = filter_wet[vid];
            float *const Rf = eng->mono ? NULL : R;
            const bool shape_xf = filter_shape_xf[vid] > 0 && wet > 0.0f;
            const bool fading = !(filter_on && wet >= 1.0f) && (filter_on || wet > 0.0f);
            float dl[BUF_SZ / 2], dr[BUF_SZ / 2];
            if (shape_xf || fading)          // the sound before the filter
            {
                memcpy(dl, L, m * sizeof(float));
                if (Rf) memcpy(dr, R, m * sizeof(float));
            }
            if (fading && wet == 0.0f) vfilter_reset(&vfilter[vid]);   // (from off: no earlier sound)
            if (filter_on || wet > 0.0f)
                vfilter_process(&vfilter[vid], L, Rf, m);
            if (shape_xf)                    // the old shape's output, faded into the new one's
            {
                float pl[BUF_SZ / 2], pr[BUF_SZ / 2];
                memcpy(pl, dl, m * sizeof(float));
                if (Rf) memcpy(pr, dr, m * sizeof(float));
                vfilter_process(&vfilter_prev[vid], pl, Rf ? pr : NULL, m);
                const int left = filter_shape_xf[vid];
                for (int i = 0; i < m; i++)
                {
                    const float w = i < left ? (float)(left - i) * (1.0f / FILTER_XFADE) : 0.0f;
                    L[i] += w * (pl[i] - L[i]);
                    if (Rf) R[i] += w * (pr[i] - R[i]);
                }
                filter_shape_xf[vid] = left > m ? left - m : 0;
            }
            if (fading)                      // turned on or off: the filtered sound faded in or out
            {
                const float step = filter_on ? 1.0f / FILTER_XFADE : -1.0f / FILTER_XFADE;
                for (int i = 0; i < m; i++)
                {
                    wet += step;
                    wet = wet < 0.0f ? 0.0f : wet > 1.0f ? 1.0f : wet;
                    L[i] = dl[i] + wet * (L[i] - dl[i]);
                    if (Rf) R[i] = dr[i] + wet * (R[i] - dr[i]);
                }
                filter_wet[vid] = wet;
            }
        }
        // the voice's compressor (Effects > Compressor): by its level as if Volume were at 100 %, or it would work against that knob
        if (comp->voice_amount[vid] || voice_comp[vid].gain != 1.0f)
        {
            const float v = vol > mix->vol ? vol : mix->vol;
            comp_voice(&voice_comp[vid], comp->voice_amount[vid] * 0.01f, comp->voice_mix[vid] * 0.01f, L, eng->mono ? NULL : R, m,
                       (g0[0] > g0[m - 1] ? g0[0] : g0[m - 1]) / (v > 0.01f ? v : 0.01f));
        }
        const float *Rs = eng->mono ? L : R;
        const float pl = mix->l + l_by * (start + 1), pr = mix->r + r_by * (start + 1), sd = mix->send + send_by * (start + 1);
        float *const out = buffer + 2 * start, *const ds = dly_send + 2 * start;
        if (still)                          // (no fade, nothing turned: the usual case)
        {
            for (int i = 0; i < m; i++)
            {
                const float l = L[i] * pl, r = Rs[i] * pr;
                L[i] = l;
                R[i] = r;
                out[2 * i] += l;
                out[2 * i + 1] += r;
            }
            if (sd != 0.0f)
                for (int i = 0; i < m; i++)
                {
                    ds[2 * i] += L[i] * sd;
                    ds[2 * i + 1] += R[i] * sd;
                }
        }
        else for (int i = 0; i < m; i++)
        {
            const float l = L[i] * (pl + l_by * i) * g0[i], r = Rs[i] * (pr + r_by * i) * g1[i], d = sd + send_by * i;
            L[i] = l;               // (for the other sends and the tape)
            R[i] = r;
            // (the sends fade too: cut off dead at a retrigger, the delay and the reverb clicked)
            ds[2 * i] += l * d;
            ds[2 * i + 1] += r * d;
            out[2 * i] += l;
            out[2 * i + 1] += r;
        }
        if (sends[0].gain > 0.0f)
        {
            const float gain = sends[0].gain;
            float *const rs = sends[0].to + 2 * start;
            for (int i = 0; i < m; i++)
            {
                rs[2 * i] += L[i] * gain;
                rs[2 * i + 1] += R[i] * gain;
            }
        }
        if (sends[1].gain > 0.0f)
        {
            const float gain = 0.5f * sends[1].gain;
            float *const cs = sends[1].to + start;
            for (int i = 0; i < m; i++) cs[i] += (L[i] + R[i]) * gain;
        }
        if (tap && !raw)
            for (int i = 0; i < m; i++)
            {
                tap[2 * (start + i)] = L[i];
                tap[2 * (start + i) + 1] = R[i];
            }
        int next = start + m;
        if (voice[vid].fade[0].state == OFF)
        {
            eng->start(vid);    // from the beginning
            vfilter_reset(&vfilter[vid]);
            filter_shape_xf[vid] = 0;       // (a new note: nothing to fade from)
            dist_reset(&dist[vid]);
            dist_xfade[vid] = 0;            // (a new note: nothing to fade from)
            voice_begins(vid, next);
            note_release[vid] = fade_release[vid];
            fade_release[vid] = -1;
            voice[vid].fade[0].state = LISTEN;
            voice[vid].fade[1].state = LISTEN;
            if (next < frames)    // the rest of the block from the new start
                eng->render(vid, eng_l + next, eng_r + next, frames - next);
            envs_begin(vid, next);
        }
        TH_PART(TH_P_CH_OUT, th_c0);    // (a restart's render in it: rare)
        start = next;
    }
    *mix = (voice_mix_t){vol, pan_l, pan_r, dsend, true};
}

IRAM_ATTR static int check_state(int vid)
{

    if (voice[vid].adsr.adsr_state == OFF)
        return true;
    return false;
}

void enableTrigModeLatch(uint8_t vid){
    trigModeLatch[vid] = true;
}

void disableTrigModeLatch(uint8_t vid){
    trigModeLatch[vid] = false;
}

// ---- the I2S link to the codec. The codec is the link's master: it makes the clocks. On
// the module it lost its settings twice (2026-12-16; resending them by hand brought the sound
// back): the clocks stopped, the audio task waited in i2s_write for ever, and the screen,
// sending it a setting, waited with it. Now a read or write that waits longer than
// I2S_STALL_MS (normally a buffer comes back every 0.73 ms; FreeRTOS ticks are 10 ms, so
// this is 2 to 3 ticks: never a false alarm) has the ULP send the codec's whole setup again
// and restarts the link: a dropout of some tens of ms instead of silence for good.
// The link is started in the audio task, so its interrupt runs on core 1.
#define I2S_STALL_MS 30
#define CODEC_REPAIR_GAP_US 200000      // at most one codec repair in this time
static volatile uint32_t i2s_stalls, codec_repairs;
static int64_t codec_repair_at;

uint32_t audioI2sStalls(void) { return i2s_stalls; }

// The output's underruns: the driver keeps up to 3 played buffers for the next writes; the
// audio task, paced by the input, keeps whatever lead it had. With none, a block that runs
// over its 725 us lets the DMA send an old buffer again (a discontinuity): the driver reports
// it as I2S_EVENT_TX_Q_OVF. Counted here, from the audio task, each block.
static volatile bool i2s_prefill_req;
uint32_t audioI2sUnderruns(void) { return i2s_underruns; }
void audioI2sPrefill(void) { i2s_prefill_req = true; }

static void i2s_events_poll(void)
{
    QueueHandle_t q = i2sPerEvents();
    i2s_event_t ev;
    while (q && xQueueReceive(q, &ev, 0) == pdTRUE)
        if (ev.type == I2S_EVENT_TX_Q_OVF) i2s_underruns++;
}

// test builds: every spare output buffer written with silence now (a lead of up to 3 blocks)
static void i2s_prefill(void)
{
    static int32_t zero[BUF_SZ];
    size_t nb;
    int n = 0;
    while (n < 8 && i2s_write(I2S_NUM_0, zero, sizeof(zero), &nb, 0) == ESP_OK && nb == sizeof(zero)) n++;
    mon_prefill_n = n;          // the monitor task logs it
}
uint32_t audioCodecRepairs(void) { return codec_repairs; }

static void i2s_recover(const char *what)
{
    i2s_stalls++;
    const int64_t now = esp_timer_get_time();
    if (now - codec_repair_at >= CODEC_REPAIR_GAP_US) {
        codec_repair_at = now;
        codec_repairs++;
        const int ok = spiPerCodecSetup() == 0;
        // what else was going on, to find the cause; the monitor task logs it
        mon_repair.what = what;
        mon_repair.ok = ok;
        mon_repair.card_ms = (now - sd_read_at) / 1000;
        mon_repair.readers[0] = reader_stage[0];
        mon_repair.readers[1] = reader_stage[1];
        mon_repair.n = codec_repairs;
    }
    i2s_stop(I2S_NUM_0);
    i2s_zero_dma_buffer(I2S_NUM_0);
    i2s_start(I2S_NUM_0);
}

static void audio_monitor_task(void *arg)
{
    (void)arg;
    uint32_t repair_logged = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));
        if (mon_repair.n != repair_logged) {
            repair_logged = mon_repair.n;
            ESP_LOGW("AUDIO", "codec repaired (I2S %s stalled; repair %lu, %s; card read %lld ms "
                     "before; readers %d %d)", mon_repair.what, (unsigned long)repair_logged,
                     mon_repair.ok ? "sent" : "ULP did not answer", mon_repair.card_ms,
                     mon_repair.readers[0], mon_repair.readers[1]);
        }
        if (mon_prefill_n >= 0) {
            ESP_LOGW("AUDIO", "i2s prefill: %d blocks of silence written", mon_prefill_n);
            mon_prefill_n = -1;
        }
#ifndef STRAEMPLER_SIM
        // The WORM's renders: under the Macro Osc's (24) and WiFi, so a long one never makes the
        // other voice late; over the card readers (21 waits for the card most of the time).
        // Started once a voice wants it: its stack is scarce internal RAM.
        // (No memory: tried again after 5 s.)
        static int worm_wait;
        if (worm_wait > 0) worm_wait--;
        else if (worm_wanted && !worm_started() && !worm_start_task(0, 22)) worm_wait = 10;
#endif
        const int64_t now = esp_timer_get_time();
        // the first 30 s after start: a line a second (what start-up costs), then every 10 s
        const int64_t gap_us = now < 30000000 ? 1000000 : LOAD_LOG_US;
        if ((load_over_blocks != load_logged_over || load_late_blocks != load_logged_late
             || i2s_underruns != i2s_underruns_logged || long_gaps != long_gaps_logged)
            && now - load_logged_at >= gap_us) {
            const uint32_t over = load_over_blocks, late = load_late_blocks, und = i2s_underruns,
                           gaps = long_gaps, gmax = gap_max, rmax = wait_rd_max, wmax = wait_wr_max;
            gap_max = wait_rd_max = wait_wr_max = 0;
            ESP_LOGW("AUDIO", "load: %lu blocks over %d us, %lu Macro Osc or WORM blocks late, %lu output "
                     "underruns, %lu gaps over %d us (so far); longest since the last line: gap %lu, "
                     "read wait %lu, write wait %lu us%s", (unsigned long)over, LOAD_BLOCK_US,
                     (unsigned long)late, (unsigned long)und, (unsigned long)gaps, LONG_GAP_US,
                     (unsigned long)gmax, (unsigned long)rmax, (unsigned long)wmax,
                     gap_read ? " (input read)" : "");
            i2s_underruns_logged = und;
            long_gaps_logged = gaps;
            load_logged_over = over;
            load_logged_late = late;
            load_logged_at = now;
        }
    }
}

// the trigger inputs, polled once a block: a gate's edges start, fade or release the voices
// (in IRAM, as the block's other per-block code: run from flash it waited on the cache)
static volatile bool trig_held[2];      // the trigger inputs as polled, for the game
static volatile uint32_t trig_presses[2];
bool audioTrigger(int vid, uint32_t *presses)
{
    *presses = trig_presses[vid];
    return trig_held[vid];
}

static volatile bool tape_buttons;
void audioTapeButtons(bool on) { tape_buttons = on; }

static IRAM_ATTR void handle_trigs(uint8_t *trigVal, uint8_t *trigPreVal, const uint8_t *trigPin)
{
    // check for trigs -> polling gpios
    for (int vid = 0; vid < 2; vid++){
        static audio_ev_t eventPreVal[2] = {EV_TRG_NONE, EV_TRG_NONE};
        audio_ev_t event = EV_NONE;
        // poll trig button 
        trigVal[vid] = TH_TRIG_LEVEL(vid, gpio_get_level(trigPin[vid]));
        const bool held = trigVal[vid] == 0;
        if (held && !trig_held[vid])
        {
            trig_presses[vid]++;
            lfo_restart |= 4 << vid;
        }
        const bool edge = held != trig_held[vid];
        trig_held[vid] = held;
        if (tape_buttons)               // the tape's: the voices are played by the CV Matrix's V1 and V2 Trigger
        {
            if (edge && !game_wanted) deck_button(vid, held);
            trigVal[vid] = 1;
        }
        const bool rec = recorder_play_gate(vid);
        if (rec) trigVal[vid] = 0;      // Rec > Start: Play holds the gate (active low)
        if (matrix_trig >> vid & 1) trigVal[vid] = 0;
        if (game_wanted) {      // the game's buttons: no events, and none from one still held at its end
            trigPreVal[vid] = trigVal[vid];
            eventPreVal[vid] = EV_TRG_NONE;     // (Latch: the next press starts)
            continue;
        }
        // derive event state from trig buttons
        if(trigVal[vid] != trigPreVal[vid]){
            trigPreVal[vid] = trigVal[vid];
            if(trigModeLatch[vid]){
                if(trigVal[vid] == 0){
                    if(eventPreVal[vid] == EV_TRG_DOWN) event = EV_TRG_UP;
                    else event = EV_TRG_DOWN;
                    eventPreVal[vid] = event;
                }
            }else{
                if(trigVal[vid] == 0){
                    event = EV_TRG_DOWN;
                } 
                else{
                    event = EV_TRG_UP;
                }
                eventPreVal[vid] = event;
            }
            //ESP_LOGI("AUDIO", "Trigger happened vid %d event %d", vid, event);
        }

        // (goes on after its trigger; Trigger set to On/off now: the next one stops it)
        if (event == EV_TRG_UP && !voice_closes(vid) && !trigModeLatch[vid]) eventPreVal[vid] = EV_TRG_DOWN;

        // action
        if(event == EV_TRG_DOWN) slice_trigger(vid);
        if (gate_frames[vid] < (1 << 30)) gate_frames[vid] += BUF_SZ / 2;
        if(event == EV_TRG_DOWN)
        {
            gate_frames[vid] = 0;
            rec_held[vid] = rec;
            lfo_restart |= 1 << vid;
            note_release[vid] = fade_release[vid] = -1;
            if (voice[vid].adsr.adsr_state == OFF)
            {
                voice_engine[vid]->start(vid);  // from the beginning
                vfilter_reset(&vfilter[vid]);
                voice_begins(vid, 0);
            }
            else
            {
                process_fade_state(&voice[vid], 1);
            }
        }
        else if (event == EV_TRG_UP && voice[vid].fade[0].state == R)
        {
            // (a release now was the old note's: the new one never ended)
            fade_release[vid] = gate_frames[vid];   // as long a note as the gate was
        }
        else if (event == EV_TRG_UP && note_waits(vid))
        {
            note_release[vid] = gate_frames[vid];
        }
        else if (event == EV_TRG_UP) voice_up(vid);
    }
}

// what audio_task does once, in flash
static __attribute__((noinline)) void audio_start(void)
{
    init_i2s();     // here: its interrupt on this core (1)
    sampler_start_tasks();
    for (int v = 0; v < 2; v++)
        macro_osc_ok[v] = macro_osc_init(v);
#ifndef STRAEMPLER_SIM
    // Plaits renders on core 0, MACRO_OSC_AHEAD blocks ahead: off this core's time and cache (each core
    // has its own). Above the UI (11), the card readers (then 22 and not pinned: at their level it
    // waited its turn behind them and was late) and WiFi (23: level with it, the two took
    // 10 ms turns while the radio started, longer than the renders ahead, and the voices went
    // silent for a moment at start-up and at each radio restart). The simulator renders in
    // this task: its timing stays deterministic.
    macro_osc_start_task(0, 24);
    worm_shares_core(macro_osc_total_us());
    // A take from Input lies where it was played: from the audio task out through the codec and back in takes
    // 6.8 ms (measured on the module, outputs patched into the inputs; the simulator has no such way)
    deck_input_delay(299);
#endif
}

// In IRAM: from flash, its per-block code (with the setup, modulation and parsing inlined
// into it) waited on the flash cache whenever the Macro Osc on core 0 kept it busy, 100 us
// and more in the slowest blocks
static IRAM_ATTR void audio_task(void *pvParams)
{
    // audio buffers
    int32_t out[BUF_SZ], in[BUF_SZ];
    float float_sum[BUF_SZ], dly_send[BUF_SZ], rev_send[BUF_SZ], cho_send[BUF_SZ / 2];     // (the chorus's is mono)
    size_t nb;
    // control data
    uint16_t cvData[8] = {0};   // as read
    audio_start();
    // mode control data
    play_state_data_t play_state_data;
    param_data_t param_data[2];
    memset(param_data, 0, sizeof(param_data));     // Source: Sample until the menu's first parameters
    // effects data
    effect_data_t effectData;
    memset(&effectData, 0, sizeof(effectData));     // all off until the menus send theirs
    for (int k = 0; k < ENVS; k++) env_defaults(&effectData.env[k], k);
    effectData.delay.is_active = 0;
    // delay data
    delay_t delay;
    delay_cfg_t delayCfg;
    delayCfg.msLength = 250.0;
    delayCfg.feedback = 0.25;
    delayCfg.pan = 0.5;
    delayCfg.volume = 1.0;
    delayCfg.mode = DELAY_STEREO;
    delay_create(&delay, 44100.0, DELAY_MAX_LENGTH_MS, delayCfg);
    dist_init();
    if (!chorus_init()) ESP_LOGE("AUDIO", "chorus: no memory for its line");
    if (!reverb_init()) ESP_LOGE("AUDIO", "reverb: no memory for its buffer");
    reverb_params_t revCfg = {0.5f, 0.665f, 0.86f, 0.63f, 0.2f};
    bool reverb_was_on = false, delay_was_on = false;
    int delay_note = 0;         // the Delay's Time in notes of the tempo (0: in ms)
    float rev_in_send = 0.0f;
    // external in data
    ext_in_cfg_t extInCfg;
    extInCfg.volume = 0.0f;
    extInCfg.pan = 0.0f;
    extInCfg.delay_send = 0.0f;

    uint8_t trigPreVal[2], trigVal[2];
    const uint8_t trigPin[2] = {TRIG0_PIN, TRIG1_PIN};
    trigPreVal[0] = trigVal[0] = TH_TRIG_LEVEL(0, gpio_get_level(trigPin[0]));
    trigPreVal[1] = trigVal[1] = TH_TRIG_LEVEL(1, gpio_get_level(trigPin[1]));

    for (;;)
    {
        const int64_t controls_t0 = esp_timer_get_time();
        const uint32_t th_ctl0 = TH_PART_T();
        // get control data
        queue_poll(control_queue, &cvData);
        TH_CV(cvData);     // test builds: CV values set by the test harness
        uint16_t cv[MTX_SOURCES];   // (a copy: cvData stays for the blocks without a new reading); the LFOs after the CVs
        memcpy(cv, cvData, sizeof(cvData));
        controls_block(cv, &effectData);
        for (int vid = 0; vid < 2; vid++) update_direction(vid);
        const int64_t controls_us = esp_timer_get_time() - controls_t0;     // (part of the block's work; reading the input is waiting)
        TH_PART(TH_P_CONTROLS, th_ctl0);

        // read the codec input if External In or the recorder needs it
        const int tape_wants = deck_wants();
        bool in_read = effectData.extInData.is_active || recorder_needs_input() || (tape_wants >> DECK_SRC_INPUT & 1) || TH_INPUT_WANTED();
        bool listen = !effectData.extInData.is_active && recorder_listening();   // Rec > Monitor
        if (in_read){
            const int64_t rd0 = esp_timer_get_time();
            const esp_err_t rd_err = i2s_read(I2S_NUM_0, in, 256, &nb, pdMS_TO_TICKS(I2S_STALL_MS));
            const uint32_t rd_us = (uint32_t)(esp_timer_get_time() - rd0);
            if (rd_us > wait_rd_max) wait_rd_max = rd_us;
            gap_read = true;
            if (rd_err != ESP_OK || nb < 256) {
                i2s_recover("input");
                memset(in, 0, sizeof(in));
            }
            i2sPerSwapPairs(in, BUF_SZ);     // the codec's right channel comes first (i2s_per.h)
            TH_INPUT_TAP(in, BUF_SZ);    // test builds: "inlevel" measures the input
        }
        int64_t th_bt0 = TH_BLOCK_START() - controls_us;  // test builds: "blocktime" times the block's work
        const int64_t load_t0 = esp_timer_get_time() - controls_us;     // the load monitor
        uint32_t th_p0 = TH_PART_T();
        if (effectData.extInData.is_active && !game_on)
        {
            float bl = extInCfg.pan < 0.0f ? 1.0f : 1.0f - extInCfg.pan;
            float br = extInCfg.pan < 0.0f ? 1.0f + extInCfg.pan : 1.0f;
            //ESP_LOGE("EXT", "bl %.2f, br %.2f, pan %.2f", bl, br, extInCfg.pan);
            bl *= extInCfg.volume * DIVISOR;
            br *= extInCfg.volume * DIVISOR;
            for (int i = 0; i < BUF_SZ / 2; i++)
            {
                float_sum[i * 2] = (float)in[i * 2] * bl;
                float_sum[i * 2 + 1] = (float)in[i * 2 + 1] * br;
                dly_send[i * 2] = float_sum[i * 2] * extInCfg.delay_send;
                dly_send[i * 2 + 1] = float_sum[i * 2 + 1] * extInCfg.delay_send;
                rev_send[i * 2] = float_sum[i * 2] * rev_in_send;
                rev_send[i * 2 + 1] = float_sum[i * 2 + 1] * rev_in_send;
            }
            const float to_chorus = chorus_send(&effectData.chorus, 2);
            for (int i = 0; i < BUF_SZ / 2; i++) cho_send[i] = (float_sum[2 * i] + float_sum[2 * i + 1]) * (0.5f * to_chorus);
        }
        else
        {
            memset(float_sum, 0, sizeof(float) * BUF_SZ);
            memset(dly_send, 0, sizeof(float) * BUF_SZ);
            memset(rev_send, 0, sizeof(float) * BUF_SZ);
            memset(cho_send, 0, sizeof(cho_send));
            if (listen && in_read && !game_on)
                for (int i = 0; i < BUF_SZ; i++) float_sum[i] = (float)in[i] * DIVISOR;
        }
        // the tape's sends, from the last block (it plays after the effects)
        for (int k = 0; k < TAPE_SENDS; k++)
        {
            const float *const s = deck_send(k);
            float *const to = k == TAPE_SEND_DELAY ? dly_send : k == TAPE_SEND_REVERB ? rev_send : cho_send;
            const int n = k == TAPE_SEND_CHORUS ? BUF_SZ / 2 : BUF_SZ;
            if (s) for (int i = 0; i < n; i++) to[i] += s[i];
        }
        TH_PART(TH_P_PRE, th_p0);
        th_p0 = TH_PART_T();

        handle_trigs(trigVal, trigPreVal, trigPin);
        TH_PART(TH_P_TRIG, th_p0);
        th_p0 = TH_PART_T();
        for (int vid = 1; vid >= 0; vid--)      // voice 1 first, as before
        {
            parse_play_state_data(&mode_handle[vid], &play_state_data, &ui_params[vid], &file_manipulation_task_handle, &voice[vid], &audio_files[vid], play_modes, vid);
            parse_voice_param_data(&ui_parameter_queue[vid], &voice[vid], &ui_params[vid], &param_data[vid]);
            apply_source(vid, &param_data[vid].macro, &param_data[vid].worm);
        }
        for (int vid = 1; vid >= 0; vid--)
            parse_play_direction(&playbackspeed_state_queue[vid], &ui_params[vid]);
        

        TH_PART(TH_P_PARSE, th_p0);
        th_p0 = TH_PART_T();
        //Modulate sample start, loop start, loop end; in Slice mode the slice sets them
        for (int vid = 1; vid >= 0; vid--)
        {
            uint32_t th_q0 = TH_PART_T();
            sampler_points(vid);
            TH_PART(TH_P_MOD_PM, th_q0);
            th_q0 = TH_PART_T();
            pitch_cv_update(vid, cv[vid]);
            TH_PART(TH_P_MOD_PITCH, th_q0);
        }

        TH_PART(TH_P_MOD, th_p0);
        uint32_t th_m0 = TH_PART_T();
        live_beat();
        // do the DSP; the recorder may want a voice on its own (silence while it is off)
        const int duck_keeps = comp_main_keeps(&effectData.comp);
        float *tap[2] = {NULL, NULL};
        bool tap_raw[2] = {false, false}, tap_rec[2] = {false, false};      // (tap_rec: for Rec, not only for the tape or the duck)
        for (int i = 0; i < 2; i++)
        {
            const int t = recorder_voice_tap(i);
            if (t)
            {
                tap[i] = voice_tap[i];
                tap_raw[i] = t == 2;
                tap_rec[i] = true;
            }
            else if (tape_wants >> (DECK_SRC_VOICE1 + i) & 1) tap[i] = voice_tap[i];    // (Rec's raw signal goes before the tape's)
            if (!tap[i] && i == duck_keeps) tap[i] = voice_tap[i];
            if (tap[i]) memset(voice_tap[i], 0, sizeof(voice_tap[i]));
        }
        envs_block(effectData.env);
        for (int i = 0; i < 2; i++)
        {
            voice_starts_or_ends(i);
            const int skip = check_state(i);
            TH_PART(TH_P_MISC, th_m0);
            if (skip)
            {
                voice_mix[i].on = false;
                scope_tell(i, false);
                th_m0 = TH_PART_T();
                continue;
            }

            uint32_t th_v0 = TH_PART_T();
            voice_engine[i]->block(i);
            TH_PART(i ? TH_P_V1_BLOCK : TH_P_V0_BLOCK, th_v0);
            th_v0 = TH_PART_T();
            const send_t sends[2] = {{rev_send, effectData.reverb.is_active ? effectData.reverb.send[i] * 0.01f : 0.0f},
                                     {cho_send, chorus_send(&effectData.chorus, i)}};
            process_next_audio_block(float_sum, dly_send, sends, &effectData.comp,
                                     BUF_SZ, i, tap[i], tap_raw[i]);
            TH_PART(i ? TH_P_V1_CHAIN : TH_P_V0_CHAIN, th_v0);    // with its render: subtracted in th_blocktime
            th_m0 = TH_PART_T();
        }

        // update effect parameters
        if (queue_poll(effect_parameter_queue, &effectData))
        {
            // delay
            //ESP_LOGE("DELAY", "time %.2f, feedback %.2f, pan %.2f, vol %.2f, mode %d", delayCfg.msLength, delayCfg.feedback, delayCfg.pan, delayCfg.volume, delayCfg.mode);
            tempo_use(effectData.tempo_bpm);
            const bool in_notes = delay_was_on && delay_note && effectData.delay.note;  // goes there smoothly, below
            delay_note = effectData.delay.note;
            delayCfg.msLength = delay_note ? delay_note_ms(delay_note) : (float)effectData.delay.time;
            delayCfg.feedback = effectData.delay.feedback * 0.01f;
            delayCfg.pan = FixedToFloat_7(effectData.delay.pan);
            delayCfg.volume = effectData.delay.volume * 0.01f;
            delayCfg.mode = effectData.delay.mode;
            if (!in_notes) delay_set_params(&delay, delayCfg);
            if (effectData.delay.is_active && !delay_was_on) delay_restart(&delay);   // no old echoes
            delay_was_on = effectData.delay.is_active;
            // external in
            extInCfg.volume = effectData.extInData.volume * 0.01f;
            extInCfg.pan = FixedToFloat_14(effectData.extInData.pan);
            extInCfg.delay_send = effectData.extInData.delay_send * 0.01f;
            // reverb: Clouds' ranges (Time 0.35 to 0.98, low-pass 0.97 bright to 0.6 dark)
            if (effectData.reverb.is_active && !reverb_was_on) reverb_clear();   // no old tail
            reverb_was_on = effectData.reverb.is_active;
            revCfg.level = effectData.reverb.level * 0.01f;
            revCfg.time = 0.35f + 0.0063f * effectData.reverb.time;
            revCfg.lp = 0.97f - 0.0037f * effectData.reverb.damping;
            revCfg.diffusion = 0.35f + 0.004f * effectData.reverb.diffusion;
            revCfg.input_gain = 0.2f;
            rev_in_send = effectData.reverb.is_active ? effectData.reverb.in_send * 0.01f : 0.0f;
            //ESP_LOGE("EXTIN", "volume %f, pan %f, delay send %f", extInCfg.volume, extInCfg.pan, extInCfg.delay_send);
        }

        TH_PART(TH_P_MISC, th_m0);
        // process delay modulation from matrix
        th_p0 = TH_PART_T();
        if (delay_note) delayCfg.msLength = delay_note_ms(delay_note);
        modulateDlyParameters(&delay, delayCfg, delay_note != 0);

        // process delay
        if (effectData.delay.is_active)
        {
            delay_process(&delay, dly_send, float_sum, BUF_SZ);
        }
        TH_PART(TH_P_DELAY, th_p0);
        th_p0 = TH_PART_T();
        if (effectData.reverb.is_active)
            reverb_process(rev_send, float_sum, BUF_SZ / 2, &revCfg);
        chorus_process(&effectData.chorus, cho_send, float_sum, BUF_SZ / 2);
        TH_PART(TH_P_REVERB, th_p0);
        th_p0 = TH_PART_T();

        {
            static int beat_was, tape_left;
            if (tape_moved) tape_left = 3;      // (and when it is taken away: Rec let go of, the levels as set)
            if (tape_left > 0) tape_left--, tape_block();
            const int at = (beats.beat != beat_was) | (lfo_restart & 3) << 1;       // (DECK_AT_*)
            deck_block(float_sum, in_read ? in : NULL, tap, BUF_SZ, at);
            comp_main(&effectData.comp, float_sum, duck_keeps < 0 || tap_raw[duck_keeps] ? NULL : tap[duck_keeps], BUF_SZ / 2, at, tempo_now);     // (a take from Mix is without it)
            beat_was = beats.beat;
        }
        // the editor's slice preview
        preview_mix(float_sum, BUF_SZ);
        if (game_wanted || game_gain < 1.0f) game_mix(float_sum, BUF_SZ);

        // send of to dac
        startup_gate(float_sum, BUF_SZ);
        out_level(float_sum);
        float_to_int(out, float_sum, BUF_SZ);
        TH_OUTPUT_TONE(out, BUF_SZ);  // test builds: "tone" replaces the output
        TH_AUDIO_TAP(out, BUF_SZ);   // test builds: the test harness's recording
        {
            const bool gate[2] = {trigVal[0] == 0, trigVal[1] == 0};   // as EV_TRG_DOWN
            const int32_t *vtap[2] = {NULL, NULL};
            for (int i = 0; i < 2; i++)
                if (tap_rec[i])
                {
                    float_to_int(voice_tap_i[i], tap[i], BUF_SZ);
                    vtap[i] = voice_tap_i[i];
                }
            recorder_audio_block(in_read ? in : NULL, out, vtap, BUF_SZ, gate);
        }

        i2sPerSwapPairs(out, BUF_SZ);        // the codec takes the right channel first (i2s_per.h)
        TH_PART(TH_P_POST, th_p0);
        load_block(esp_timer_get_time() - load_t0);
        TH_BLOCK_END(th_bt0);
        const int64_t wr0 = esp_timer_get_time();
        const esp_err_t wr_err = i2s_write(I2S_NUM_0, out, BUF_SZ * 4, &nb, pdMS_TO_TICKS(I2S_STALL_MS));
        {
            static int64_t wr_end_prev;
            const int64_t wr_end = esp_timer_get_time();
            const uint32_t wr_us = (uint32_t)(wr_end - wr0);
            if (wr_us > wait_wr_max) wait_wr_max = wr_us;
            if (wr_end_prev) {
                const uint32_t gap = (uint32_t)(wr_end - wr_end_prev);
                if (gap > gap_max) gap_max = gap;
                if (gap > LONG_GAP_US) long_gaps++;
            }
            wr_end_prev = wr_end;
        }
        if (wr_err != ESP_OK || nb < BUF_SZ * 4)
            i2s_recover("output");
        i2s_events_poll();
        if (i2s_prefill_req) {
            i2s_prefill_req = false;
            i2s_prefill();
        }
    }
}

static void initAudioStructs(QueueHandle_t matrix_event_queue)
{
    bzero(voice, sizeof(voice_t) * 2);
    sampler_init();
    matrix_init(matrix_event_queue);
    for (int i = 0; i < 2; i++)
    {
        init_adsr(&voice[i].adsr);      // a voice without an envelope: full level at once, stopped in 5 ms
        voice[i].adsr.attack_time = voice[i].adsr.decay_time = 44.1f;
        voice[i].adsr.release_time = 5 * 44.1f;
        voice[i].adsr.sustain_level = 1.0f;
        init_ui_params(&ui_params[i]);
        init_fade(&voice[i]);
    }
}

void initAudio(QueueHandle_t ui_queue_v0, QueueHandle_t ui_queue_v1, QueueHandle_t eff_queue, 
    QueueHandle_t cv_queue_v0, QueueHandle_t cv_queue_v1, QueueHandle_t _mode_handle_v0, QueueHandle_t _mode_handle_v1, 
    QueueHandle_t matrix_event_queue, QueueHandle_t ui_ev_q)
{
    cv_cal_load();                              // the CV inputs' calibration (CVCAL.JSN)

    // create and start audio task
    ui_parameter_queue[0] = ui_queue_v0;        // the voices' parameters from the UI
    ui_parameter_queue[1] = ui_queue_v1;
    effect_parameter_queue = eff_queue;         //get ui effect parameter queueHandle
    playbackspeed_state_queue[0] = cv_queue_v0; // the voices' playback direction
    playbackspeed_state_queue[1] = cv_queue_v1;
    mode_handle[0] = _mode_handle_v0;           // the voices' play modes
    mode_handle[1] = _mode_handle_v1;
    audio_ui_queue = ui_ev_q;
    ESP_LOGI("AUDIO", "Starting audio task");

    // 1, overwritten: with more waiting, the ULP a little faster than the blocks kept it full and
    // every CV that many blocks late
    control_queue = xQueueCreate(1, sizeof(uint16_t) * 8);
    initSpiPer(control_queue);
    // (init_i2s in the audio task: its interrupt on core 1)
    scope_init();       // the live waveform's capture

    initAudioStructs(matrix_event_queue);
    assignAudioFiles();
    recorder_init();

    // 6 KB: the I2S driver's start and the codec repair's log line run on it too
    xTaskCreatePinnedToCore(audio_task, "audio_task", 6144, NULL, 23, &audio_task_h, 1);
    xTaskCreatePinnedToCore(audio_monitor_task, "audio_mon", 3072, NULL, 2, NULL, 0);   // its log lines

}
