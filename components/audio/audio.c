#include "audio.h"
#include "audio_luts.h"
#include <string.h>
#include <stdatomic.h>
#include "driver/i2s.h"
#include "cJSON.h"
#include "fileio.h"
#include "spi_per.h"
#include "i2s_per.h"
#include "driver/gpio.h"
#include "pin_defs.h"
#include <stdio.h>
#include "math.h"
#include "sampler_fifo.h"
#include "esp_heap_caps.h"
#include "audio_events.h"
#include "audio_utils.h"
#include "ui_events.h"
#include "delay.h"
#include "tempo.h"
#include "net_in.h"
#include "reverb.h"
#include "compressor.h"
#include "chorus.h"
#include "fast_math.h"
#include "vfilter.h"
#include "fixed.h"
#include "menu_items.h"
#include "adsr.h"
#include "distortion.h"
#include "modulation.h"
#include <strings.h>
#include <math.h>
#include "testharness.h"
#include "recorder.h"
#include "tape_deck.h"
#include "preview.h"
#include "game_sound.h"
#include "wave.h"
#include "cv_cal.h"
#include "voice_engine.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "macro_osc.h"
#include "worm.h"

// what runs in every block belongs in IRAM: from flash it waits for the cache, and how long depends on where the linker puts it
// (measured: 50 us a block between two builds). Built for size
#define SMALL_HOT IRAM_ATTR __attribute__((optimize("Os")))

#define SILENCE_FILE "/SILENCE.RAW"   /* FatFS path of the file played by a voice without a sound */

#define DIR_FWD 0
#define DIR_BWD 1
// a voice's file reader task's notification bits: the buffer in use is empty; play the
// sound from its start again
#define BIT_VOICE(v) (0x01 << (v))
#define BIT_VOICE_RETRIG(v) (0x08 << (v))
// file_manipulation_task's (its own notification value): read the voice's first buffer again
#define BIT_VOICE_TRIG(v) (0x01 << (v))
#define BIT_VOICE_SLICES(v) (0x04 << (v))   // read the starts of the slices
#define BIT_CONTROL_DATA 0x04
#include "read_ahead.h"
#include "read_stage.h"
#define SAMPLE_RATE 44100
#define FRACTION_MASK 0x1ff
#define BUF_SZ 64
// The fastest a voice plays, in octaves up (speed 2^PB_MAX_OCTAVES): every pitch source
// (the Pitch setting, Playback speed, the matrix, Pitch CV) is clamped to it. The voice's
// FIFO holds one block at that speed. The card must keep up: both voices read
// 2^PB_MAX_OCTAVES x 176 KB/s (see PROGRESS.md, the plan for a wider Pitch CV range).
#ifndef PB_MAX_OCTAVES
#define PB_MAX_OCTAVES 2            // up to +4 V on Pitch CV (the user's choice, 2026-12-15)
#endif
#define PB_MAX_SPEED ((float)(1 << PB_MAX_OCTAVES))
// Above speed 1 the resampler steps over samples. PB_ANTIALIAS 1: it averages the samples
// of each step (a box filter as wide as the step), which takes out much of what would fold
// back as aliasing; 0: it drops them (the original firmware's rougher, lo-fi top end).
#ifndef PB_ANTIALIAS
#define PB_ANTIALIAS 1
#endif
#define VOICE_FIFO_SZ ((BUF_SZ / 2) * (1 << PB_MAX_OCTAVES) + 1)   // a block's frames at the most, and the next one
_Static_assert((VOICE_FIFO_SZ - 1) * 4 <= SD_BUF_SZ, "a block at the top speed must fit in one SD buffer");
#define DELAY_MAX_LENGTH_MS 1500.0f
// Using Q16 Unsigned Fixed Point Notation for ENV_LUT
#define LUT_SCALE 16
#define MUL_ENV(x, y) (((int)(x) * (y)) >> LUT_SCALE)
#define FixedToDouble2(x) ((double)(x) / (1 << 9))
#define DIVISOR 0.0000000004656612873077392578125f // is 1.0f/2^31

static audio_f_t audio_files[2];
// a voice's buffers: [0] its first (the sound's start, ready for a trigger), then READ_BUFS it reads
// into in turn, READ_AHEAD_MAX of them ahead of the one that plays (read_ahead.h)
static audio_b_t audio_buffers[2][1 + READ_BUFS];
static voice_t voice[2];
static fifo_t voice_fifos[2];
// The CV Matrix. Once a block matrix_block adds up, for each destination, what its connections do to it:
// mod_add, and mod_mul for what CVs scale (how, says the destination's kind); its users only read those
static struct { uint8_t src, dst, kind; bool inverted, high; float amt; } matrix[MTX_ROWS];
static uint8_t matrix_used[MTX_ROWS], n_matrix_used;    // the rows that do something
static uint8_t mod_n[MTX_COUNT];        // how many of them a destination has
static float mod_add[MTX_COUNT], mod_mul[MTX_COUNT];    // 0 and 1 without one
static uint8_t speed_cv[2];             // CVs on a voice's Speed: SPEED_CV and which way they turn it
enum { SPEED_CV = 1, SPEED_BACK = 2, SPEED_KEEP = 4 };
static int8_t clock_src = -1;           // the CV with the tempo's clock
static uint16_t lfo_triggers;           // bit k: LFO k plays a voice
static ui_param_holder_t ui_params[2];
static void (*play_modes[])(void *, void *, void *) = {fill_buffer_one_shot, fill_buffer_loop, fill_buffer_pipo, fill_buffer_one_shot};

// ---- Slice mode ----
// A voice in Slice mode plays one part of its sound as a one-shot: the parts between the
// sound's markers (start, slices, end in its JSN, written by Rec > Edit); a sound without
// markers is one slice. Each trigger plays the next slice, or the one a matrix row with
// "Vx Slice" picks from its CV. So that any slice starts at once, the first SD_BUF_SZ
// bytes of every slice are kept in PSRAM (slice_cache), and on a retrigger the voice's
// first buffer points there instead of at its own (first_buf_orig).
#define VOICE_SLICES (WAVE_MAX_SLICES + 1)
typedef struct { uint32_t from, to; } slice_span_t;    // bytes into the RAW file
static slice_span_t slice_span[2][VOICE_SLICES];
static volatile int slice_n[2];                         // 0: none loaded (whole file, no cache)
static volatile int slice_cur[2] = {-1, -1};            // playing (or last played)
static volatile int slice_pending[2] = {-1, -1};        // chosen by a trigger, applied on retrigger
static uint8_t *slice_cache[2];                        // only for a voice in Slice mode (up to 264 KB read)
static uint32_t slice_gen[2];                          // counts load_slices: a sound or its markers changed (file_mutex)
static void *first_buf_orig[2];
static int slice_mode_was[2];
static portMUX_TYPE slice_lock = portMUX_INITIALIZER_UNLOCKED;
static void slice_bounds(int vid);
static int slice_choose(int vid);
static bool slice_first_buffer(int vid);
static void slice_own_first_buffer(int vid);
static void fill_slice_cache(int vid);

static QueueHandle_t control_queue = NULL;
static QueueHandle_t ui_parameter_queue[2] = {NULL};
static QueueHandle_t effect_parameter_queue = NULL;
static QueueHandle_t playbackspeed_state_queue[2] = {NULL};
static QueueHandle_t mode_handle[2] = {NULL};
static QueueHandle_t m_event_queue = NULL;

// reload task handles
static TaskHandle_t file_reader_task_handle[2] = {NULL};
static TaskHandle_t audio_task_h;
static SemaphoreHandle_t file_mutex[2] = {NULL};
static SemaphoreHandle_t buffer_mutex[2] = {NULL};
// since the sound's start: the buffers after the first that were begun (the audio task counts them) and that
// were read (the reader does). No lock: a buffer is the audio task's from the moment it is counted as read
// until the next one is begun. With one, taken for each read, the audio task waited up to a millisecond for a
// reader interrupted on the other core. At a restart the reader sets both to 0, the audio task keeping off
// (restart_pending)
static _Atomic uint32_t bufs_begun[2], bufs_read[2];
// what the voice plays next, in internal RAM (read_stage.h). gen: raised whenever a buffer's number comes to
// mean other sound
static read_stage_t stages[2];
static _Atomic uint32_t stage_gen[2];
static volatile uint32_t unstaged[2];           // pieces the audio task had to read from PSRAM
static TaskHandle_t stage_task_h;
static volatile float voice_speed[2];           // the sampler's, at its last block
static volatile int read_ahead_ms = READ_AHEAD_MS;
static volatile uint32_t slow_read_us[2];      // the longest read, with the wait for the card
TaskHandle_t file_manipulation_task_handle = NULL;

// trig mode, usin stdatomic here as the variable may be changed from another thread / core
atomic_bool trigModeLatch[2] = {false, false};

void trigger_buffer_reload(int vid, TaskHandle_t *handle)
{
    xTaskNotify(*handle, BIT_VOICE_TRIG(vid), eSetBits);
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

// playback position scaled to the 300 px wide position bar; safe for empty/tiny files
static inline int position_on_bar(const audio_f_t *f)
{
    if (f->fsize == 0) return 0;
    return (int)(((uint64_t)f->fpos * 300) / f->fsize);
}

// Where each voice's reader task is (the test harness's state, for a voice whose reader
// stopped): what it waits for, and how often it woke, switched buffers, found a request
// stale, and restarted the sound
enum { RS_WAIT, RS_READ, RS_RT_BUF, RS_RT_JUMP, RS_N };
static volatile uint8_t reader_stage[2];
static volatile int64_t sd_read_at;     // when a card read last started (the codec repair's log)
static volatile uint32_t reader_wakes[2], reader_switches[2], reader_stale[2], reader_retrigs[2];
static volatile uint8_t manip_stage;            // the file manipulation task: 0 waiting, 1 voice 0's first buffer, 2 voice 1's; 3, 4 their slices
static QueueHandle_t ui_ev_queue = NULL;

// a restart the reader has not taken up yet: its buffers hold the old sound
static atomic_bool restart_pending[2];

static int read_ahead_want(int vid);

// A voice's file reader (one task per voice, its index as the argument): reads the sound's start again
// on a restart, and the next buffers, one at a time, until there are as many as the voice's speed asks for.
// The audio task begins them (fill_FiFo) and calls when there are fewer.
static void file_reader_task(void *pvParams)
{
    const int vid = (int)(intptr_t)pvParams;
    audio_b_t *bufs = audio_buffers[vid];
    ui_ev_ts_t ev;
    bool first_old = false;     // the first buffer does not hold the sound's start (it was moved)
    bool more = false;          // perhaps another one to read
    uint32_t shown = 0;         // the buffer the position bar was drawn for

    for (;;)
    {
        uint32_t uxBits = 0;
        xTaskNotifyWait(0x00, ULONG_MAX, &uxBits, more ? 0 : portMAX_DELAY);
        reader_wakes[vid]++;

        // the sound from its start: before anything else, what is read ahead is the old one's
        if (uxBits & BIT_VOICE_RETRIG(vid))
        {
            reader_retrigs[vid]++;
            reader_stage[vid] = RS_RT_BUF;
            xSemaphoreTake(buffer_mutex[vid], portMAX_DELAY);
            shown = 0;
            atomic_store(&bufs_begun[vid], 0);
            atomic_store(&bufs_read[vid], 0);
            voice[vid].voice_buffer = &bufs[0];
            bufs[0].rpos = 0;
            // from before: not to be played, neither now nor if the first runs out early
            for (int i = 0; i <= READ_BUFS; i++) bufs[i].len = 0;
            const bool cached = slice_first_buffer(vid);
            xSemaphoreGive(buffer_mutex[vid]);
            atomic_store(&restart_pending[vid], false);     // (after the lock: the audio task does not wait for it)
            reader_stage[vid] = RS_RT_JUMP;
            first_old = jump_to_start(&voice[vid].playback_engine, &bufs[0], &bufs[1], &audio_files[vid], &file_mutex[vid], cached,
                                      first_bytes(read_ahead_want(vid)));
            more = bufs[1].len > 0;
            if (more) atomic_store_explicit(&bufs_read[vid], 1, memory_order_release);
            reader_stage[vid] = RS_WAIT;
            continue;
        }

        const bool restart = atomic_load(&restart_pending[vid]);      // (its call is on the way)
        const uint32_t begun = atomic_load(&bufs_begun[vid]), read = atomic_load(&bufs_read[vid]);
        more = !restart && (int)(read - begun) < read_ahead_want(vid);
        if (!more)
        {
            reader_stale[vid]++;
            // enough ahead: more of the start for the next trigger
            if (!restart && !first_old && bufs[0].buf == first_buf_orig[vid])
                more = extend_first_buf(&voice[vid].playback_engine, &bufs[0], &audio_files[vid], &file_mutex[vid],
                                        first_bytes(read_ahead_want(vid)));
        }
        else
        {
            // (the audio task touches it only once it is counted)
            audio_b_t *next = &bufs[1 + read % READ_BUFS];
            reader_stage[vid] = RS_READ;
            const int64_t sd_read_us = esp_timer_get_time();
            sd_read_at = sd_read_us;
            int64_t th_t0 = TH_SD_READ_START();
            fill_audio_buffer(&voice[vid].playback_engine, next, &audio_files[vid], &file_mutex[vid]);
            TH_SD_READ_END(th_t0);   // test builds: timed for sdbench
            const uint32_t took = (uint32_t)(esp_timer_get_time() - sd_read_us);
            if (took > slow_read_us[vid]) slow_read_us[vid] = took;
            more = next->len > 0;       // (the card failed: tried again when the audio task calls)
            if (more) atomic_store_explicit(&bufs_read[vid], read + 1, memory_order_release);
            // time now: the first one for the next trigger (Slice mode has its own)
            if (begun > 0)
            {
                if (first_old && bufs[0].buf == first_buf_orig[vid])
                    refill_first_buf(&voice[vid].playback_engine, &bufs[0], &audio_files[vid], &file_mutex[vid]);
                first_old = false;
            }
        }
        if (begun != shown)
        {
            shown = begun;
            ev.event = vid ? EV_UPDATE_V1_POS : EV_UPDATE_V0_POS;
            ev.event_data = (void*) position_on_bar(&audio_files[vid]);
            xQueueSend(ui_ev_queue, &ev, 0);
        }
        reader_stage[vid] = RS_WAIT;
    }
}

static void file_manipulation_task(void *pvParams)
{
    uint32_t uxBits;

    for (;;)
    {

        xTaskNotifyWait(0x00,           /* Don't clear any notification bits on entry. */
                        ULONG_MAX,      /* Reset the notification value to 0 on exit. */
                        &uxBits,        /* Notified value pass out in
                                              ulNotifiedValue. */
                        portMAX_DELAY); /* Block indefinitely. */

        for (int vid = 0; vid < 2; vid++)
        {
            if (uxBits & BIT_VOICE_TRIG(vid))
            {
                manip_stage = vid + 1;
                slice_own_first_buffer(vid);
                // (while it plays it stays: the next trigger finds that it does not match)
                if (voice[vid].voice_buffer != &audio_buffers[vid][0] || voice[vid].voice_buffer->len == 0)
                    refill_first_buf(&voice[vid].playback_engine, &audio_buffers[vid][0], &audio_files[vid], &file_mutex[vid]);
            }
        }
        for (int vid = 0; vid < 2; vid++)
            if (uxBits & BIT_VOICE_SLICES(vid))
            {
                manip_stage = vid + 3;
                fill_slice_cache(vid);
            }
        manip_stage = 0;
    }
}

// Copies what the voices play next to internal RAM, when the audio task calls. On its core: the copies take
// the time between blocks, and never run beside its delay and reverb (in PSRAM too).
static void stage_voice(int vid)
{
    const uint32_t gen = atomic_load(&stage_gen[vid]);
    if (atomic_load(&restart_pending[vid])) return;         // (the buffers hold the old sound)
    const uint32_t begun = atomic_load(&bufs_begun[vid]), read = atomic_load(&bufs_read[vid]);
    uint32_t used = 0;          // the places taken by what plays sooner
    for (uint32_t seq = begun; (int32_t)(read - seq) >= 0; seq++)
    {
        const volatile audio_b_t *b = &audio_buffers[vid][seq ? 1 + (seq - 1) % READ_BUFS : 0];
        // (in this order: the audio task may play on meanwhile, first len, then rpos)
        const uint32_t at = b->rpos, end = at + b->len;
        for (uint32_t piece = at / STAGE_SZ; piece * STAGE_SZ < end; piece++)
        {
            const uint32_t place = 1u << piece % STAGE_N, from = piece * STAGE_SZ;
            if (used & place) return;
            used |= place;
            if (stage_has(&stages[vid], gen, seq, piece)) continue;
            const uint32_t len = end - from < STAGE_SZ ? end - from : STAGE_SZ;
            // a slice's start in the cache: that can be freed
            const bool cache = seq == 0 && b->buf != first_buf_orig[vid];
            if (cache) xSemaphoreTake(buffer_mutex[vid], portMAX_DELAY);
            if (gen == atomic_load(&stage_gen[vid]))
                stage_put(&stages[vid], gen, seq, piece, (const uint8_t *)b->buf + from, len);
            if (cache) xSemaphoreGive(buffer_mutex[vid]);
        }
    }
}

static void stage_task(void *pvParams)
{
    for (;;)
    {
        uint32_t vids = 0;
        xTaskNotifyWait(0, ULONG_MAX, &vids, portMAX_DELAY);
        for (int vid = 0; vid < 2; vid++)
            if (vids & BIT_VOICE(vid)) stage_voice(vid);
    }
}

static inline void resetBufferToStart(int vid)
{
    if (voice[vid].playback_engine.mode == SLICE && slice_n[vid] > 0)
    {
        int k = slice_pending[vid];
        if (k < 0 || k >= slice_n[vid]) k = 0;
        slice_cur[vid] = k;
        slice_bounds(vid);
    }

    if (voice[vid].playback_engine.mode == PIPO && voice[vid].playback_engine.is_playback_direction_forward)
    {
        voice[vid].playback_engine.is_pipo_playback_forward = true;
    }
    else if (voice[vid].playback_engine.mode == PIPO && !voice[vid].playback_engine.is_playback_direction_forward)
    {
        voice[vid].playback_engine.is_pipo_playback_forward = false;
    }

    fifo_drop_samples(&voice_fifos[vid], voice_fifos[vid].size - voice_fifos[vid].free_slots);
    atomic_fetch_add(&stage_gen[vid], 1);
    atomic_store(&restart_pending[vid], true);
    xTaskNotify(file_reader_task_handle[vid], BIT_VOICE_RETRIG(vid), eSetBits);
}

#if PB_ANTIALIAS
// the filter's state per voice: the previous step's average and this one's (-1..1)
static float aa_prev_l[2], aa_prev_r[2], aa_cur_l[2], aa_cur_r[2];
// 1 / (32768 n) for a step of n samples (n up to the top speed)
static float aa_scale[(1 << PB_MAX_OCTAVES) + 1];
#endif

static void pitch_init(int vid)
{
    voice[vid].playback_engine.phase = 1.0f;
    voice[vid].playback_engine.last_cummulated_sample = 0;
#if PB_ANTIALIAS
    aa_prev_l[vid] = aa_prev_r[vid] = aa_cur_l[vid] = aa_cur_r[vid] = 0.0f;
#endif
}

// A sampler note begins when its sound arrives: usually a block after the trigger, a card read
// later after Start was moved. Until then the voice is silent and its envelope stands still
// (it used to run on: the sound came in with a step, a tick at each note's start).
static int note_wait[2] = {-1, -1};         // frames waited so far; -1: not waiting
static int note_release[2] = {-1, -1};      // the gate went low before the note began: frames of the note until its release
static int fade_release[2] = {-1, -1};      // the same, while the fade of a retrigger ran: for the note after it
static int gate_frames[2];                  // since the gate went high
#define NOTE_WAIT_MAX 4410                  // the card does not answer: the envelope runs on

static inline void fill_FiFo(int vid)
{
    if (atomic_load(&restart_pending[vid])) return;

    fifo_t *fifo = &voice_fifos[vid];
    int wanted = fifo->free_slots;
    uint32_t begun = atomic_load_explicit(&bufs_begun[vid], memory_order_relaxed), read;
    const uint32_t gen = atomic_load_explicit(&stage_gen[vid], memory_order_relaxed);
    bool next = false, stage = false;

    // (for the first buffer, which can point into a slice's cache: held only for a moment, when that changes)
    xSemaphoreTake(buffer_mutex[vid], portMAX_DELAY);
    for (;;)
    {
        audio_b_t *b = voice[vid].voice_buffer;
        const int have = b->len / 4;
        int n = have < wanted ? have : wanted;
        if (n > 0)
        {
            const uint32_t piece = b->rpos / STAGE_SZ, in = b->rpos % STAGE_SZ;
            const int left = (STAGE_SZ - in) / 4;
            if (n >= left) n = left, stage = true;      // done with it: room for one more
            const uint8_t *from = stage_get(&stages[vid], gen, begun, piece);
            if (!from)
            {
                from = (const uint8_t *)b->buf + piece * STAGE_SZ;
                unstaged[vid]++;
                stage = true;
            }
            fifo_write(fifo, (const int32_t *)(from + in), n);
            b->len -= n * 4;
            b->rpos += n * 4;
            wanted -= n;
            if (wanted > 0 && b->len >= 4) continue;
        }
        // empty: the next one, if it is there (it can be short: the sound's end)
        read = atomic_load_explicit(&bufs_read[vid], memory_order_acquire);
        if (b->len >= 4 || begun == read) break;
        voice[vid].voice_buffer = &audio_buffers[vid][1 + begun % READ_BUFS];
        atomic_store_explicit(&bufs_begun[vid], ++begun, memory_order_release);
        reader_switches[vid]++;
        next = true;
    }
    xSemaphoreGive(buffer_mutex[vid]);
    if (stage || next) xTaskNotify(stage_task_h, BIT_VOICE(vid), eSetBits);

    // one more to read: the reader goes on by itself until there are enough (called each block it was woken
    // for nothing); with none left also when its last read failed
    if ((next || begun == read) && (int)(read - begun) < read_ahead_want(vid)) xTaskNotify(file_reader_task_handle[vid], BIT_VOICE(vid), eSetBits);
}

// The buffers to have ready behind the one that plays. With a CV on Speed as few as can be: it turns the
// sound round, and what was read ahead still plays the old way first
static IRAM_ATTR int read_ahead_want(int vid)
{
    if (speed_cv[vid]) return 1;
    return read_ahead_bufs(voice_speed[vid], read_ahead_ms);
}

// a tape: a card write can take longer than the voices have in hand
void audioReadAhead(bool tape)
{
    read_ahead_ms = tape ? READ_AHEAD_TAPE_MS : READ_AHEAD_MS;
    slow_read_us[0] = slow_read_us[1] = 0;
}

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
static float pitch_cv_inc[2] = {1.0f, 1.0f};
static float pitch_cv_free[2];      // semitones before the sampler's limits (the Macro Osc's)
static bool pitch_cv_started[2];

IRAM_ATTR static void pitch_cv_update(int vid, uint16_t reading)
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
static volatile uint16_t cv_now[MTX_SOURCES];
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
static volatile uint8_t clock_cv, clock_pulses = 4;     // the CV Matrix's row for it (0: none), and a beat's pulses
static clock_in_t clock_in;             // the audio task's
static beat_t beats;
static volatile float tempo_now = TEMPO_DEFAULT;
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
static __attribute__((noinline)) void tempo_use(int menu_bpm)
{
    tempo_now = clock_cv && clock_in.bpm > 0.0f ? clock_in.bpm : menu_bpm;
}

// Ableton Link's beat (audioFollow), carried on from its last word to now
static __attribute__((noinline)) float link_beat(void)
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
static uint8_t lfo_restart;             // since the last block: bit 0, 1 the voices' triggers, 2, 3 their inputs'
static uint16_t matrix_trig;            // bit 0, 1: the matrix holds the voice's trigger; 2 on: envelope's; TRIG_TAPE on: the tape's
#define TRIG_TAPE (2 + ENVS)
static bool tape_moved;                 // the matrix has something of the tape's

static float lfo_level[LFOS];           // each one's Level, with the matrix on it
static uint32_t lfo_moved;              // bit k: the matrix moves a setting of LFO k
static uint32_t lfo_used;               // bit k: LFO k moves something
#define LFO_SPEED_OCT 4.0f              // LFO n Speed at 100 %: up to 16 times as fast, or as slow

static inline bool is_trigger(int dst) { return (dst >= MTX_V0_TRIGGER && dst < MTX_E0_TRIGGER + ENVS) || (dst >= MTX_TAPE_PLAY && dst <= MTX_TAPE_PREV); }
static void envs_source(uint16_t *cv);

// V1 and V2 Trigger, Env n Trigger: high while a source times its amount is above about 1 V (a fifth of an LFO's
// height). An LFO counts without its glide, in which a short pulse got lost. One that rises while another
// holds the trigger lets go of it for a block, so that it strikes too
static IRAM_ATTR __attribute__((noinline)) void trigs_block(const uint16_t *cv)
{
    uint16_t held = 0, struck = 0;
    for (int k = 0; k < n_matrix_used; k++)
    {
        const int row = matrix_used[k], src = matrix[row].src, dst = matrix[row].dst;
        if (!is_trigger(dst)) continue;
        const uint16_t bit = 1 << (dst >= MTX_TAPE_PLAY ? TRIG_TAPE + dst - MTX_TAPE_PLAY : dst - MTX_V0_TRIGGER);
        const float x = matrix[row].amt * (matrix[row].inverted ? -1.0f : 1.0f) *
                        (src >= CV_JACKS && src < MTX_ENVS ? lfos[src - CV_JACKS].raw * lfo_level[src - CV_JACKS] : (cv[src] - 2048.0f) * (1.0f / 2047.0f));
        const bool was = matrix[row].high;
        matrix[row].high = x > 0.2f || (was && x >= 0.1f);
        if (matrix[row].high) held |= bit;
        if (matrix[row].high && !was) struck |= bit;
    }
    matrix_trig = held & ~(struck & matrix_trig);
}

static volatile bool game_wanted;       // the UI task's (audioGame)

// The tape by the matrix: Play as its button (each trigger starts or stops it), Rec while held, the parts, the tracks' levels.
// During the game no triggers, as from its buttons: Rec is let go of, and one held on to its end starts nothing
static __attribute__((noinline)) void tape_block(void)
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

static bool src_unipolar[LFOS + ENVS];   // an inner source goes one way from 0 (an envelope always)

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float modulated_level(int d, float level, float most);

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

// Several connections on a voice's pan: added up; a CV's amount is how far from the middle it goes
static inline float modulated_pan(int vid)
{
    const int d = mtx_dst(vid, MTX_V0_PAN);
    return mod_n[d] ? clampf(ui_params[vid].pan + mod_add[d], -mod_mul[d], mod_mul[d]) : ui_params[vid].pan;
}

// The matrix's Speed for the sampler and the Macro Osc: a CV's distance from its middle, up
// to its amount; the voice's own speed is multiplied with it. An LFO goes up and down from the
// voice's speed, to a standstill and twice as fast at 100 %; on Pitch a source goes an octave up and down.
static IRAM_ATTR float speed_mod_factor(int vid)
{
    const int d = mtx_dst(vid, MTX_V0_PB_SPEED), pitch = mtx_dst(vid, MTX_V0_PITCH);
    float m = clampf(1.0f + mod_add[d], 0.0f, 2.0f) * mod_mul[d];
    if (mod_add[pitch] != 0.0f) m *= fast_exp2f(mod_add[pitch]);
    return m;
}

static bool voice_engine_is_macro(int vid);
static bool voice_engine_is_worm(int vid);
static bool voice_engine_is_link(int vid);

// The way a sampler voice plays: as a CV on Speed says (below its middle backwards), else as
// the menu says. Once a block, before the triggers and also while the voice is silent, so
// that a note starts the right way round with its first buffer loaded for it (until
// 2026-12-23 only while it sounded: the first note after a change started the old way, turned
// round and soon ended; and a voice whose Speed row went away stayed turned round).
static IRAM_ATTR void update_direction(int vid)
{
    if (voice_engine_is_macro(vid)) return;
    voice_play_mode_t *pm = &voice[vid].playback_engine;
    bool forward = ui_params[vid].forward;
    // the step just below the middle keeps the direction: a CV resting there (an open
    // input) would turn the voice round, and have the card read, again and again
    if (speed_cv[vid] & SPEED_KEEP) return;
    if (speed_cv[vid]) forward = !(speed_cv[vid] & SPEED_BACK);
    if (forward == pm->is_playback_direction_forward) return;
    pm->is_playback_direction_forward = forward;
    if (pm->mode == PIPO) pm->is_pipo_playback_forward = !pm->is_pipo_playback_forward;
    trigger_buffer_reload(vid, &file_manipulation_task_handle);
}

// output samples a voice played with its FIFO run dry (the file reader behind, or the
// sound's end): the test harness's state
static uint32_t fifo_dry[2];
// a sample voice sounds and has less than half of what it should in hand: a tape lets it read first. A write cannot
// be cut short, and now and then the card takes ten times as long for one: the voices nearly full before it
bool audioReadersShort(bool write)
{
    for (int vid = 0; vid < 2; vid++)
    {
        if (voice[vid].adsr.adsr_state == OFF || voice_engine_is_macro(vid) || voice_engine_is_worm(vid) || voice_engine_is_link(vid)) continue;
        const int want = read_ahead_want(vid), ahead = (int)(bufs_read[vid] - bufs_begun[vid]);
        // (a buffer has just begun, more often than not: one less than all will do)
        if (restart_pending[vid] || (write ? ahead < want - (want > 2) : 2 * ahead < want)) return true;
    }
    return false;
}

uint32_t audioUnstaged(int vid) { return vid >= 0 && vid < 2 ? unstaged[vid] : 0; }

bool audioSamplePlaying(void) { return deck_moving() || audioVoicesRead(); }

bool audioVoicesRead(void)
{
    for (int vid = 0; vid < 2; vid++)
    {
        if (voice[vid].adsr.adsr_state == OFF || voice_engine_is_macro(vid) || voice_engine_is_worm(vid) || voice_engine_is_link(vid)) continue;
        // a one-shot read to its end can be held for as long as one likes: it needs nothing more from the card
        const voice_play_mode_t *pe = &voice[vid].playback_engine;
        const uint32_t at = audio_files[vid].fpos;
        const bool over = (pe->mode == SINGLE || pe->mode == SLICE) && !restart_pending[vid] &&
                          (pe->is_playback_direction_forward ? at >= pe->loop_end : at <= pe->sample_start);
        if (!over) return true;
    }
    return false;
}

uint32_t audioFifoDry(int vid) { return vid >= 0 && vid < 2 ? fifo_dry[vid] : 0; }

static const char *mutex_holder(SemaphoreHandle_t m)
{
    TaskHandle_t h = m ? xSemaphoreGetMutexHolder(m) : NULL;
    return h ? pcTaskGetName(h) : "";
}

static int audioVoiceState(int vid);
void audioReaderDiag(int vid, audio_reader_diag_t *d)
{
    static const char *const stages[RS_N] = {"wait", "read", "retrig_buffer_lock", "retrig_jump"};
    memset(d, 0, sizeof(*d));
    if (vid < 0 || vid > 1) return;
    TaskHandle_t t = file_reader_task_handle[vid];
    d->stage = reader_stage[vid] < RS_N ? stages[reader_stage[vid]] : "?";
    d->task_state = t ? (int)eTaskGetState(t) : -1;
    d->wakes = reader_wakes[vid];
    d->switches = reader_switches[vid];
    d->stale = reader_stale[vid];
    d->retrigs = reader_retrigs[vid];
    d->manip_stage = manip_stage;
    d->file_lock = mutex_holder(file_mutex[vid]);
    d->buffer_lock = mutex_holder(buffer_mutex[vid]);
    d->buf_index = (int)(voice[vid].voice_buffer - audio_buffers[vid]);
    d->buf_len = voice[vid].voice_buffer->len;
    d->buf_rpos = voice[vid].voice_buffer->rpos;
    _Static_assert(sizeof(d->bufs_len) / sizeof(d->bufs_len[0]) == 1 + READ_BUFS, "audio_reader_diag_t: a length for each buffer");
    for (int i = 0; i <= READ_BUFS; i++) d->bufs_len[i] = audio_buffers[vid][i].len;
    d->b = bufs_begun[vid];
    d->ahead = bufs_read[vid] - bufs_begun[vid];
    d->ahead_want = read_ahead_want(vid);
    d->fifo_free = voice_fifos[vid].free_slots;
    d->fifo_size = voice_fifos[vid].size;
    d->adsr_state = audioVoiceState(vid);
    d->fade_state = voice[vid].fade[0].state;
    d->last_fr = audio_files[vid].last_fr;
    d->last_n = audio_files[vid].last_n;
    d->reads = audio_files[vid].reads;
    d->read_errors = audio_files[vid].read_errors;
    d->reopens = audio_files[vid].reopens;
    d->slow_read_us = slow_read_us[vid];
}

// test builds: the next read of the voice's file fails as a card error does (FatFS's
// error flag set on it)
void audioInjectReadError(int vid)
{
    if (vid < 0 || vid > 1) return;
    xSemaphoreTake(file_mutex[vid], portMAX_DELAY);
    audio_files[vid].fil.err = FR_DISK_ERR;
    xSemaphoreGive(file_mutex[vid]);
}

// The sampler's speed for this block: the Pitch setting and Playback speed (or Pitch CV),
// times the matrix's PB Speed, clamped to PB_MAX_SPEED. Everything it depends on changes
// at most once a block (the CV inputs are read once a block), so it is worked out once a
// block (until 2026-12 it was for every sample, the matrix scanned each time: the same result)
static float sampler_speed(int vid)
{
    float pitch_increment = ui_params[vid].is_pitch_cv_active ? pitch_cv_inc[vid]
                                                              : voice[vid].playback_engine.pitch_increment;
    pitch_increment *= speed_mod_factor(vid);
    if (pitch_increment > PB_MAX_SPEED)
        pitch_increment = PB_MAX_SPEED;
    return pitch_increment;
}

static inline IRAM_ATTR void interpolate_buffer(int vid, float *sample_left, float *sample_right, float pitch_increment)
{
    float left_sample, right_sample, left_sample_next, right_sample_next;
    const uint32_t bit_mask_left = 0xFFFF, bit_mask_right = 0xFFFF0000;
    int32_t cummulated_sample, cummulated_sample_next;
    cummulated_sample = voice[vid].playback_engine.last_cummulated_sample;
    const float div = (1.0f / 32768.0f);
    int32_t pos = (int32_t)(voice[vid].playback_engine.phase);
    float alpha = (float)(voice[vid].playback_engine.phase - pos);
    float inv_alpha = 1.0f - alpha;

#if PB_ANTIALIAS
    // Each step's samples (pos of them, read straight from the FIFO's buffer) averaged: a box
    // filter as wide as the step, which takes out much of what would fold back as aliasing.
    // The output is interpolated between the previous step's average and this one's, a
    // sample later than without the filter: both ends filtered (towards the next raw sample
    // the aliasing came through whenever the phase was near it, e.g. at speed 2). Below
    // speed 1 a step is one sample: as without the filter, a sample later.
    if (pos)
    {
        fifo_t *f = &voice_fifos[vid];
        int32_t avail = (int32_t)(f->size - f->free_slots);
        int32_t n = pos < avail ? pos : avail;
        if (n < pos)
            fifo_dry[vid]++;                           // the file reader behind, or the end
        aa_prev_l[vid] = aa_cur_l[vid];
        aa_prev_r[vid] = aa_cur_r[vid];
        if (n > 0)                                     // else the last average is held
        {
            int32_t sum_l = 0, sum_r = 0;
            uint32_t t = f->tail;
            for (int32_t k = 0; k < n; k++)
            {
                int32_t x = f->buffer[t];
                if (++t == f->size)
                    t = 0;
                sum_l += (int16_t)(x & bit_mask_left);
                sum_r += (int16_t)((uint32_t)x >> 16);
            }
            f->tail = t;
            f->free_slots += n;
            aa_cur_l[vid] = (float)sum_l * aa_scale[n];
            aa_cur_r[vid] = (float)sum_r * aa_scale[n];
        }
        voice[vid].playback_engine.phase = alpha;
    }
    *sample_left = aa_prev_l[vid] * inv_alpha + aa_cur_l[vid] * alpha;
    *sample_right = aa_prev_r[vid] * inv_alpha + aa_cur_r[vid] * alpha;
    voice[vid].playback_engine.phase += pitch_increment;
    (void)cummulated_sample; (void)cummulated_sample_next; (void)div;
    (void)left_sample; (void)right_sample; (void)left_sample_next; (void)right_sample_next;
#else
    if (pos > 1)                                       // past the next sample: skip those between
        fifo_drop_samples(&voice_fifos[vid], pos - 1);
    if (pos && voice_fifos[vid].free_slots == voice_fifos[vid].size)
        fifo_dry[vid]++;

    if (pos)
    {
        fifo_pop_element(&voice_fifos[vid], &cummulated_sample); // read pos from FiFo and pop it from FiFo
        voice[vid].playback_engine.phase = alpha;                // we are just interested when the phase gets to next whole number
    }

    left_sample = div * ((int16_t)(bit_mask_left & cummulated_sample));           // parse left channel from data
    right_sample = div * ((int16_t)((bit_mask_right & cummulated_sample) >> 16)); // parse right channel from data

    fifo_read_element(&voice_fifos[vid], &cummulated_sample_next); // read pos+1 from FiFo for interpolation, but element resides in FiFo

    left_sample_next = div * ((int16_t)(bit_mask_left & cummulated_sample_next));           // parse pos+1 left channel from data
    right_sample_next = div * ((int16_t)((bit_mask_right & cummulated_sample_next) >> 16)); // parse pos+1 right channel from data

    left_sample = left_sample * inv_alpha + left_sample_next * alpha;    // interpolate next sample for left channel
    right_sample = right_sample * inv_alpha + right_sample_next * alpha; // interpolate next sample for right channel

    *sample_left = left_sample;
    *sample_right = right_sample;

    voice[vid].playback_engine.phase += pitch_increment; // increment phase position
    voice[vid].playback_engine.last_cummulated_sample = cummulated_sample;
#endif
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

static const uint8_t env_dst[ENVS] = {MTX_E0_ATTACK, MTX_E1_ATTACK, MTX_E2_ATTACK, MTX_E3_ATTACK};     // then Decay, Sustain, Release

static void envs_route(void);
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
        const int dst = matrix[row].dst, src = matrix[row].src;
        if (dst == MTX_CLOCK && src < CV_JACKS && clock_src < 0) clock_src = src;     // (without its amount)
        if (dst == MTX_NONE || matrix[row].amt == 0.0f) continue;
        matrix[row].kind = kind_of(dst);
        if (src >= CV_JACKS && src < MTX_ENVS) lfo_used |= 1u << (src - CV_JACKS);
        if (src >= MTX_ENVS && matrix[row].kind == MK_LEVEL) matrix[row].kind = dst == MTX_V0_VOLUME || dst == MTX_V1_VOLUME ? MK_NONE : MK_OPENS;     // (Volume's: voice_gain)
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
        const int d = matrix[matrix_used[k]].dst;
        mod_add[d] = 0.0f;
        mod_mul[d] = 1.0f;
    }
    for (int k = 0; k < n_matrix_used; k++)
    {
        const int row = matrix_used[k], d = matrix[row].dst, src = matrix[row].src;
        int kind = matrix[row].kind;
        const float amt = matrix[row].amt;
        int v = cv[src];
        if (matrix[row].inverted) v = v == 0 ? 4095 : v >= 4095 ? 0 : 4096 - v;
        const bool inner = src >= CV_JACKS;
        if (inner && kind < MK_VOCT) kind = MK_BOTH;
        const float up = (v >> 3) * (1.0f / 512.0f);    // (512 steps: a CV's noise is not to move what has the card read)
        float by = 0.0f, mul = 1.0f;
        switch (kind)
        {
        case MK_BOTH: by = (v - 2048) * (1.0f / 2047.0f); break;
        case MK_UP: by = v * (1.0f / 4095.0f); break;
        case MK_DRIVE: by = v * (1.0f / 4095.0f) - (matrix[row].inverted ? 1.0f : 0.0f); break;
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
            by = !inner || !src_unipolar[src - CV_JACKS] ? up : matrix[row].inverted ? 2.0f * up : 2.0f * up - 1.0f;
            break;
        case MK_OPENS:
            mul = (v - 2048) * (1.0f / 2047.0f) * amt;
            mul += matrix[row].inverted ? 1.0f : 1.0f - amt;
            break;
        default: continue;
        }
        mod_add[d] += by * amt;
        mod_mul[d] *= mul;
    }
}

IRAM_ATTR static void parse_matrix_params(QueueHandle_t event_queue, matrix_event_t *m_ev)
{
    //Fetch matrix events: all there are (a preset's: a half of them would let an envelope's voice sound without it)
    bool some = false;
    while (queue_poll(event_queue, m_ev))
    {
        if (m_ev->row >= MTX_ROWS || m_ev->set.src >= MTX_SOURCES || m_ev->set.dst >= MTX_COUNT) continue;
        const int row = m_ev->row;
        if (matrix[row].src != m_ev->set.src || matrix[row].dst != m_ev->set.dst || m_ev->set.amt == 0) matrix[row].high = false;
        matrix[row].src = m_ev->set.src;
        matrix[row].dst = m_ev->set.dst;
        matrix[row].amt = abs(m_ev->set.amt) * 0.01f;
        matrix[row].inverted = m_ev->set.amt < 0;
        some = true;
    }
    if (some) route_rows();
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

// a level (0 to most, as its setting) with the matrix on it: LFOs are added to it, then CVs cut it down
static inline float modulated_level(int d, float level, float most)
{
    if (mod_add[d] != 0.0f) level = clampf(level + mod_add[d], 0.0f, most);
    return level * mod_mul[d];
}

// The voices' filter (vfilter.c). Its share of the voice's sound (0 dry, 1 filtered): Active
// on or off fades it over FILTER_XFADE samples (6 ms); at once it was a pop. Its cutoff, in
// octaves, follows the settings, CVs and Track over about 3 ms (FILTER_GLIDE a block), then
// glides through the block sample by sample.
#define FILTER_XFADE 256
#define FILTER_GLIDE 0.21f          // per block (725 us): 1 - e^(-0.725 / 3)
#define FILTER_CUTOFF_CV_OCT 5.0f   // Flt Cutoff at 100 %: +-5 octaves
static vfilter_t vfilter[2];
// Type or Slope changed: the old shape's output (vfilter_prev, its settings kept) faded into
// the new one's over FILTER_XFADE samples; switched at once it popped
static vfilter_t vfilter_prev[2];
static int filter_shape_xf[2];
static float filter_wet[2];
static float filter_oct[2];         // the cutoff as now (log2 Hz)
volatile float filter_live_hz[2];   // for the filter page's marker
static float voice_pitch_oct[2];    // the voice's pitch in octaves from its own (Track): the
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

// a setting (0 to max) with the matrix on it: CVs move it on towards max, LFOs up and down
IRAM_ATTR static float modulated_setting(int d, float set, float max)
{
    if (mod_n[d] == 0) return set;
    return clampf(set + (max - set) * (1.0f - mod_mul[d]) + max * mod_add[d], 0.0f, max);
}

IRAM_ATTR static void modulatePlaymodeParameters(int vid)
{
    // from the settings each time, not from what plays now: a sound opened meanwhile (on the
    // other core) sets both, and the old points written back over its own stayed
    uint32_t temp_sample_start = ui_params[vid].sample_start,
             temp_loop_start = ui_params[vid].loop_start,
             temp_loop_end = ui_params[vid].loop_end;
    uint32_t fsize = audio_files[vid].fsize;

    // (as they are without a connection: not through a float)
    const int st = mtx_dst(vid, MTX_V0_MODE_START), ls = mtx_dst(vid, MTX_V0_MODE_LSTART), le = mtx_dst(vid, MTX_V0_MODE_LEND);
    if (mod_n[st]) temp_sample_start = (uint32_t)modulated_setting(st, temp_sample_start, fsize) / 4 * 4;
    if (mod_n[ls]) temp_loop_start = (uint32_t)modulated_setting(ls, temp_loop_start, fsize) / 4 * 4;
    if (mod_n[le])      // (CVs move it towards the start)
        temp_loop_end = (uint32_t)clampf(temp_loop_end * mod_mul[le] + fsize * mod_add[le], 0.0f, fsize) / 4 * 4;

    if (temp_loop_end > fsize) temp_loop_end = fsize;       // (a float's rounding, in a very long file)
    if (temp_loop_start >= temp_loop_end)
    {
        if (temp_loop_end == 0)
        {
            temp_loop_end = 4;
            temp_loop_start = 0;
        }
        else temp_loop_start = temp_loop_end - 4;
    }
    if (temp_sample_start >= temp_loop_end)     // (loop_end is 4 at the least here)
        temp_sample_start = temp_loop_end - 4;

    voice[vid].playback_engine.sample_start = temp_sample_start;
    voice[vid].playback_engine.loop_start = temp_loop_start;
    voice[vid].playback_engine.loop_end = temp_loop_end;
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

// ---- the sampler: the voice's sound from its file on the card (the only engine so far)
static void sampler_start(int vid)
{
    note_wait[vid] = 0;
    note_release[vid] = -1;
    resetBufferToStart(vid);    // the reader reads the sound's start again
    pitch_init(vid);
}

static IRAM_ATTR void sampler_block(int vid)
{
    fill_FiFo(vid);             // from the card buffers, every block
}

static IRAM_ATTR void sampler_render(int vid, float *left, float *right, int frames)
{
    const float speed = sampler_speed(vid);
    voice_speed[vid] = speed;
    voice_pitch_oct[vid] = speed > 0.0f ? fast_log2f(speed) : -10.0f;
    if (note_wait[vid] >= 0)
    {
        if (voice_fifos[vid].free_slots == voice_fifos[vid].size && note_wait[vid] < NOTE_WAIT_MAX)
        {
            note_wait[vid] += frames;
            memset(left, 0, frames * sizeof(float));
            memset(right, 0, frames * sizeof(float));
            return;
        }
        note_wait[vid] = -1;
    }
    for (int i = 0; i < frames; i++)
        interpolate_buffer(vid, &left[i], &right[i], speed);
}

static const voice_engine_t sampler_engine = {
    .name = "Sampler",
    .mono = false,
    .start = sampler_start,
    .block = sampler_block,
    .render = sampler_render,
};

// ---- the Macro Osc (components/macro_osc): Plaits' models, mono. Its note follows what
// sets the sampler's speed: speed 1 (the sample at its own pitch: Pitch 0 st, or +2 V on
// Pitch CV) is C4; Pitch, Pitch CV, Playback Speed and the matrix's PB Speed move it as
// they move a sample's pitch, without the sampler's limits.
static bool macro_osc_ok[2];
static float macro_note[2] = {60.0f, 60.0f};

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
static bool voice_engine_is_macro(int vid);
static bool voice_engine_is_worm(int vid);
static bool voice_engine_is_link(int vid);

uint32_t audioOverBlocks(void) { return load_over_blocks; }
uint32_t audioLateBlocks(void) { return load_late_blocks; }

// ---- the play screen's live waveform of a Macro Osc voice: the audio task keeps the last
// AUDIO_SCOPE_LEN samples of Plaits' output and, while the voice sounds, tells the screen
// about every SCOPE_POST_BLOCKS blocks (one frame waiting at a time; a frame not drawn in
// SCOPE_STALE_BLOCKS, as when the play screen is not showing, is posted again)
#define SCOPE_POST_BLOCKS 276       // about 0.2 s (5 frames a second: the screen shares core 0)
#define SCOPE_STALE_BLOCKS 690      // about 0.5 s
// (16 KB: in PSRAM, allocated in initAudio, not in the scarce internal RAM; the audio task
// writes 64 bytes a voice a block into it, through the cache. None: no live waveform.)
static int16_t *scope_buf[2];
static volatile uint32_t scope_pos[2];          // samples written (the next index, mod LEN)
static volatile bool scope_on[2], scope_pending[2];
static volatile bool scope_flat[2];             // it fell silent: the flat line is still to be drawn
static uint32_t scope_blocks[2], scope_posted_at[2];

// once a block, also while the voice is silent and not rendered: else its flat line never came
static void scope_tell(int vid, bool sounding)
{
    const uint32_t b = ++scope_blocks[vid];
    if (scope_on[vid] && !sounding) scope_flat[vid] = true;
    scope_on[vid] = sounding;
    // a frame every ~0.2 s while sounding, and one after it fell silent (the flat line; short notes: not
    // one for each)
    const bool due = (sounding || scope_flat[vid]) && b - scope_posted_at[vid] >= SCOPE_POST_BLOCKS;
    const bool stale = scope_pending[vid] && b - scope_posted_at[vid] >= SCOPE_STALE_BLOCKS;
    if (due && (!scope_pending[vid] || stale) && ui_ev_queue) {
        ui_ev_ts_t ev = {.event = EV_SCOPE_READY, .event_data = (void *)(intptr_t)vid};
        if (xQueueSend(ui_ev_queue, &ev, 0) == pdTRUE) {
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
static bool game_on;                    // faded out: the voices are off
static float game_gain = 1.0f;          // the mix's
void audioGame(bool on) { game_wanted = on; }
static void envs_off(void);
static bool voice_goes_on(int vid);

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

static void macro_start(int vid)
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

static bool let_go[2];                  // the voice's trigger ended, and its envelope with it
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
static volatile bool worm_wanted;               // its task is started by audio_monitor_task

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

static const voice_engine_t worm_engine = {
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
SMALL_HOT static __attribute__((noinline)) void live_beat(void)
{
    live_got = false;
    live_at[0] = live_at[1] = 0;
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

static const voice_engine_t link_engine = {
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

static const voice_engine_t *voice_engine[2] = {&sampler_engine, &sampler_engine};
static inline bool note_waits(int vid) { return voice_engine[vid] == &sampler_engine && note_wait[vid] >= 0; }
static bool voice_engine_is_macro(int vid) { return voice_engine[vid]->start == macro_start; }
static bool voice_engine_is_worm(int vid) { return voice_engine[vid] == &worm_engine; }
static bool voice_engine_is_link(int vid) { return voice_engine[vid] == &link_engine; }

// Voice > Macro Osc: the voice's source and the Macro Osc's settings, from the menu's
// parameters (once a block: a comparison unless they changed). A voice that is playing
// goes on with its new source from the start (the filters cleared: the sampler's right
// channel was not run by the Macro Osc).
IRAM_ATTR static void apply_source(int vid, const macro_osc_data_t *m, const worm_data_t *w)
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

// ---- the envelopes (Play > Envelopes, envelope.h): the matrix's sources after the LFOs. Those in use are
// worked out once a block, sample by sample (env_buf): a voice's volume is multiplied with them so, the
// rest of the matrix takes where they are at the block's end.
// A voice's trigger strikes them when its note begins: after a retrigger's fade, and once a sample's sound is there
static struct {
    adsr_t a;
    env_data_t set;         // the menu's
    uint8_t held;           // who holds it: bit 0, 1 the voices, 2 the matrix
    uint8_t by;             // who struck it last: 0, 1, 2 as those
    bool used, moved;       // moves something; its times are moved by the matrix
} env[ENVS];
static float env_buf[ENVS][BUF_SZ / 2];

// what envelopes do to a voice's volume: times least + by * envelope, for each of them
#define VCA_XF 128          // frames (3 ms) a jump of it is faded over: another connection, an envelope struck anew
static struct {
    uint8_t n;
    bool closes;            // one of them (100 %) shuts it: the voice ends with it
    struct { uint8_t env; float least, by; } on[ENVS];
    float last;             // at the last block's end
    float from;             // where it was before the jump
    int xf;                 // frames of the fade left
} vca[2] = {{.last = 1.0f}, {.last = 1.0f}};

static bool struck_now[2];              // the voice began in this or the last block
static bool plays_shut[2];              // it began with another's envelope shut: it goes on unheard
static bool rec_held[2];                // its trigger was Rec > Start: Play's
static bool stopped[2];                 // stopped by hand (Trigger: On/off): it does not start by itself
static uint16_t start_wait[2];          // blocks it could have started by itself
static volatile bool self_start = true; // Settings > Voice Start
static volatile bool voices_anew;       // a preset was loaded
#define START_WAIT 276                  // 0.2 s: a preset's settings are all there

void audioSelfStart(bool on) { self_start = on; }
void audioVoicesAnew(void) { voices_anew = true; }

static inline bool env_shut(int k) { return env[k].a.adsr_state == OFF; }
// struck, and not begun: its note's sound is still to come
static inline bool env_waits(int k) { return env[k].by < 2 && env[k].a.adsr_state == A && env[k].a.adsr_phase == 0.0f && note_waits(env[k].by); }

static bool vca_shut(int vid)
{
    for (int i = 0; i < vca[vid].n; i++) if (vca[vid].on[i].least <= 0.0f && env_shut(vca[vid].on[i].env)) return true;
    return false;
}

static void vca_jump(int vid, int at)
{
    vca[vid].from = vca[vid].last;
    vca[vid].xf = VCA_XF + at;
}

// after a change of the matrix: which are in use, and what they do to the volumes
static __attribute__((noinline)) void envs_route(void)
{
    for (int k = 0; k < ENVS; k++) env[k].used = env[k].moved = false;
    typeof(vca[0]) was[2];
    memcpy(was, vca, sizeof(vca));
    for (int v = 0; v < 2; v++) vca[v].n = 0, vca[v].closes = false, memset(vca[v].on, 0, sizeof(vca[v].on));
    for (int i = 0; i < n_matrix_used; i++)
    {
        const int row = matrix_used[i], dst = matrix[row].dst, src = matrix[row].src;
        for (int k = 0; k < ENVS; k++) if (dst >= env_dst[k] && dst < env_dst[k] + 4) env[k].moved = true;
        if (src < MTX_ENVS) continue;
        env[src - MTX_ENVS].used = true;
        if (dst != MTX_V0_VOLUME && dst != MTX_V1_VOLUME) continue;
        const int v = dst != MTX_V0_VOLUME, n = vca[v].n;
        if (n == ENVS) continue;
        const float amt = matrix[row].amt;
        vca[v].on[n].env = src - MTX_ENVS;
        vca[v].on[n].least = matrix[row].inverted ? 1.0f : 1.0f - amt;     // (turned round it ducks: down from the setting)
        vca[v].on[n].by = matrix[row].inverted ? -amt : amt;
        if (vca[v].on[n].least <= 0.0f) vca[v].closes = true;
        vca[v].n = n + 1;
    }
    for (int v = 0; v < 2; v++)
        if (was[v].n != vca[v].n || memcmp(was[v].on, vca[v].on, sizeof(was[v].on))) vca_jump(v, 0);
}

static void env_times(int k)
{
    adsr_t *a = &env[k].a;
    const env_data_t *d = &env[k].set;
    const int m = env_dst[k];
    const float at = modulated_setting(m, d->attack, 10000), de = modulated_setting(m + 1, d->decay, 10000), re = modulated_setting(m + 3, d->release, 10000);
    a->attack_time = (at < 1.0f ? 1.0f : at) * 44.1f;
    a->decay_time = (de < 1.0f ? 1.0f : de) * 44.1f;
    a->sustain_level = modulated_setting(m + 2, d->sustain, 100) * 0.01f;
    a->release_time = (re < 1.0f ? 1.0f : re) * 44.1f;
    calculate_adsr_phase_increment(a);          // (heard at once, in the stage it is in)
}

// by voice 0 or 1, whose note begins (at: in this block), or by the matrix (2)
static void env_strike(int k, int by, int at)
{
    env[k].held |= 1 << by;
    env[k].by = by;
    if (!env_shut(k))       // from 0 again, also for a voice that sounds on
        for (int v = 0; v < 2; v++)
            for (int i = 0; i < vca[v].n; i++) if (v != by && vca[v].on[i].env == k) vca_jump(v, at);
    update_eg_state(&env[k].a, EV_TRG_DOWN);
}

static void env_let_go(int k, int by)
{
    if (!(env[k].held >> by & 1)) return;
    env[k].held &= ~(1 << by);
    if (!env[k].held && env[k].a.adsr_state != R) update_eg_state(&env[k].a, EV_TRG_UP);
}

static inline bool env_by_voice(int k, int vid) { return env[k].set.trigger == vid || env[k].set.trigger == ENV_BY_BOTH; }

static void envs_off(void)
{
    for (int k = 0; k < ENVS; k++) env[k].a.adsr_state = OFF, env[k].held = 0;
}

// a voice's note begins, at frame at of this block
static void voice_begins(int vid, int at)
{
    for (int k = 0; k < ENVS; k++) if (env_by_voice(k, vid)) env_strike(k, vid, at);
    adsr_t *a = &voice[vid].adsr;
    update_eg_state(a, EV_TRG_DOWN);
    if (vca[vid].closes) a->adsr_state = S, a->last_val = 1.0f;    // (its envelope opens it)
    vca[vid].xf = 0;
    let_go[vid] = stopped[vid] = false;
    struck_now[vid] = true;
}

// its trigger ends: its envelopes with it, and the voice if they shut it. Else it goes on, until a trigger
// stops it (On/off) or Rec, which had started it, is done
static void voice_up(int vid)
{
    for (int k = 0; k < ENVS; k++) env_let_go(k, vid);
    if (vca[vid].closes) let_go[vid] = true;
    else if (trigModeLatch[vid] || (rec_held[vid] && !(self_start && voice_goes_on(vid))))
    {
        update_eg_state(&voice[vid].adsr, EV_TRG_UP);
        stopped[vid] = true;
    }
}

// what sounds as long as it is let: not a sample played once
static bool voice_goes_on(int vid)
{
    if (voice_engine[vid] != &sampler_engine) return true;
    const int mode = voice[vid].playback_engine.mode;
    return audio_files[vid].fsize > 0 && (mode == LOOP || mode == PIPO);
}

// once a block, before the voice's: it ends when an envelope has shut it; with none that does, or when one
// that is not its own opens, it starts without a trigger
static __attribute__((noinline)) void voice_starts_or_ends(int vid)
{
    const bool shut = vca_shut(vid);
    if (struck_now[vid]) plays_shut[vid] = shut, struck_now[vid] = false;
    if (!shut) plays_shut[vid] = false;
    if (voice[vid].adsr.adsr_state != OFF)
    {
        start_wait[vid] = 0;
        // (not in a retrigger's fade: the new note comes after it)
        if (shut && !plays_shut[vid] && vca[vid].xf == 0 && voice[vid].fade[0].state != R) voice[vid].adsr.adsr_state = OFF;
        return;
    }
    if (shut || stopped[vid] || game_wanted || game_on || !voice_goes_on(vid) || (!vca[vid].closes && !self_start))
    {
        start_wait[vid] = 0;
        return;
    }
    if (!vca[vid].closes && ++start_wait[vid] < START_WAIT) return;
    voice_engine[vid]->start(vid);
    vfilter_reset(&vfilter[vid]);
    adsr_t *a = &voice[vid].adsr;
    update_eg_state(a, EV_TRG_DOWN);
    if (vca[vid].closes) a->adsr_state = S, a->last_val = 1.0f;
    vca[vid].xf = 0;
    let_go[vid] = false;
}

// the state of what a voice's sound ends with, for the test harness
static int audioVoiceState(int vid)
{
    const int st = voice[vid].adsr.adsr_state;
    for (int i = 0; st != OFF && i < vca[vid].n; i++)
        if (vca[vid].on[i].least <= 0.0f && !env_shut(vca[vid].on[i].env)) return env[vca[vid].on[i].env].a.adsr_state;
    return st;
}

float audioEnvLevel(int k) { return k >= 0 && k < ENVS && env[k].used && !env_shut(k) ? env_buf[k][BUF_SZ / 2 - 1] : 0.0f; }

// their values as the matrix's sources, as an LFO's of one side. (Of the block before: a trigger is taken after this)
static void envs_source(uint16_t *cv)
{
    for (int k = 0; k < ENVS; k++)
    {
        src_unipolar[LFOS + k] = true;
        cv_now[MTX_ENVS + k] = cv[MTX_ENVS + k] = 2048.5f + 2047.0f * audioEnvLevel(k);
    }
}

// the envelopes voice vid has just struck, from its note's begin (frame at) on
static IRAM_ATTR __attribute__((noinline)) void envs_begin(int vid, int at)
{
    for (int k = 0; k < ENVS; k++)
    {
        if (!env[k].used || env[k].by != vid || env[k].a.adsr_state != A || env[k].a.adsr_phase != 0.0f) continue;
        if (note_waits(vid)) memset(env_buf[k] + at, 0, (BUF_SZ / 2 - at) * sizeof(float));
        else adsr_block(&env[k].a, env_buf[k] + at, BUF_SZ / 2 - at);
    }
}

// all of them, once a block, after the triggers
static IRAM_ATTR __attribute__((noinline)) void envs_block(const env_data_t *set)
{
    static uint8_t trig_was;
    const uint8_t trig = matrix_trig >> 2;
    if (voices_anew) voices_anew = false, stopped[0] = stopped[1] = false;
    for (int k = 0; k < ENVS; k++)
    {
        const bool changed = memcmp(&env[k].set, &set[k], sizeof(set[k])) != 0;
        if (changed) env[k].set = set[k];
        if (changed || env[k].moved || env[k].a.attack_time == 0.0f) env_times(k);
        if ((trig & ~trig_was) >> k & 1) env_strike(k, 2, 0);
        if ((trig_was & ~trig) >> k & 1) env_let_go(k, 2);
        if (!env[k].used) env[k].a.adsr_state = OFF;
        else if (env_waits(k)) memset(env_buf[k], 0, sizeof(env_buf[k]));
        else adsr_block(&env[k].a, env_buf[k], BUF_SZ / 2);
    }
    trig_was = trig;
}

// a voice's level but for Volume, for n frames from frame start of the block on: whether it sounds, times its envelopes
static IRAM_ATTR __attribute__((noinline, optimize("Os"))) void voice_gain(int vid, float *eg, int start, int n)
{
    if (vca[vid].xf <= 0)           // (no fade from one gain to another: the usual case)
    {
        float last = 1.0f;
        adsr_block(&voice[vid].adsr, eg, n);
        for (int c = 0; c < vca[vid].n; c++)
        {
            const float *e = env_buf[vca[vid].on[c].env] + start, least = vca[vid].on[c].least, by = vca[vid].on[c].by;
            for (int i = 0; i < n; i++) eg[i] *= least + by * e[i];
            last *= least + by * e[n - 1];
        }
        vca[vid].last = last;
        return;
    }
    float g[BUF_SZ / 2];
    for (int i = 0; i < n; i++) g[i] = 1.0f;
    for (int c = 0; c < vca[vid].n; c++)
    {
        const float *e = env_buf[vca[vid].on[c].env] + start, least = vca[vid].on[c].least, by = vca[vid].on[c].by;
        for (int i = 0; i < n; i++) g[i] *= least + by * e[i];
    }
    if (vca[vid].xf > 0)
    {
        const float from = vca[vid].from;
        int left = vca[vid].xf;
        for (int i = 0; i < n && left > 0; i++, left--)
        {
            const float w = left < VCA_XF ? left * (1.0f / VCA_XF) : 1.0f;
            g[i] += w * (from - g[i]);
        }
        vca[vid].xf = left;
    }
    vca[vid].last = g[n - 1];
    adsr_block(&voice[vid].adsr, eg, n);
    for (int i = 0; i < n; i++) eg[i] *= g[i];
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
        if (event == EV_TRG_UP && !vca[vid].closes && !trigModeLatch[vid]) eventPreVal[vid] = EV_TRG_DOWN;

        // action
        if(event == EV_TRG_DOWN && voice[vid].playback_engine.mode == SLICE)
            slice_pending[vid] = slice_choose(vid);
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
    // create file interaction tasks
    xTaskCreatePinnedToCore(stage_task, "stage_task", 2560, NULL, 22, &stage_task_h, 1);
    // The readers on either core: kept on this one, two octaves up the audio task left them too little time and
    // the card fell behind. Below stage_task, which has the more urgent work, and above a tape's (20)
    for (int vid = 0; vid < 2; vid++)
        xTaskCreate(file_reader_task, "file_reader_task", 4096, (void *)(intptr_t)vid, 21, &file_reader_task_handle[vid]);
    xTaskCreate(file_manipulation_task, "file_manipulation_task", 4096, NULL, 22, &file_manipulation_task_handle);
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
    // matrix data
    matrix_event_t m_ev;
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
        if (cv_swap67) { cv[5] = cvData[6]; cv[6] = cvData[5]; }
        cv_take(cv);
        tempo_block(cv, effectData.tempo_bpm);
        parse_matrix_params(m_event_queue, &m_ev);      // (before the sums: they are the new connections' at once)
        lfos_block(effectData.lfo, cv);
        matrix_block(cv);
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
            int sl = voice[vid].playback_engine.mode == SLICE;
            if (sl != slice_mode_was[vid])
            {
                slice_mode_was[vid] = sl;
                slice_cur[vid] = -1;            // the first trigger plays the first slice
                slice_pending[vid] = -1;
                if (!sl) trigger_buffer_reload(vid, &file_manipulation_task_handle);   // its own first buffer back
                else xTaskNotify(file_manipulation_task_handle, BIT_VOICE_SLICES(vid), eSetBits);
            }
            if (sl && slice_n[vid] > 0) slice_bounds(vid);
            else modulatePlaymodeParameters(vid);
            TH_PART(TH_P_MOD_PM, th_q0);
            th_q0 = TH_PART_T();
            pitch_cv_update(vid, cv[vid]);
            TH_PART(TH_P_MOD_PITCH, th_q0);
        }

        TH_PART(TH_P_MOD, th_p0);
        uint32_t th_m0 = TH_PART_T();
        if (live_ready) live_beat();
        else live_got = false, live_at[0] = live_at[1] = 0;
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

// ---- Slice mode (see slice_span) ----

// the voice's playing range: its current slice (audio task)
IRAM_ATTR static void slice_bounds(int vid)
{
    int k = slice_cur[vid] < 0 ? 0 : slice_cur[vid];
    taskENTER_CRITICAL(&slice_lock);
    if (k < slice_n[vid])
    {
        voice[vid].playback_engine.sample_start = slice_span[vid][k].from;
        voice[vid].playback_engine.loop_start = slice_span[vid][k].from;
        voice[vid].playback_engine.loop_end = slice_span[vid][k].to;
    }
    taskEXIT_CRITICAL(&slice_lock);
}

// the slice a trigger plays: picked by the matrix's V1 or V2 Slice (a CV's 0 V: the first,
// full scale times the amount: the last), else the one after the last played
IRAM_ATTR static int slice_choose(int vid)
{
    int n = slice_n[vid];
    if (n <= 0) return 0;
    const int d = mtx_dst(vid, MTX_V0_SLICE);
    if (mod_n[d])
    {
        const int k = (int)(mod_add[d] * n);
        return k < 0 ? 0 : k >= n ? n - 1 : k;
    }
    return (slice_cur[vid] + 1) % n;
}

// file reader task, on a retrigger, holding buffer_mutex: in Slice mode the first buffer is
// the slice's cached start (true); otherwise the voice's own buffer
static bool slice_first_buffer(int vid)
{
    audio_b_t *first = &audio_buffers[vid][0];
    int k = slice_cur[vid];
    if (voice[vid].playback_engine.mode == SLICE && slice_cache[vid] && k >= 0 && k < slice_n[vid])
    {
        first->buf = slice_cache[vid] + (size_t)k * SD_BUF_SZ;
        return true;
    }
    if (first_buf_orig[vid]) first->buf = first_buf_orig[vid];
    return false;
}

// before the first buffer is filled from the card: it must be the voice's own, never a cache
static void slice_own_first_buffer(int vid)
{
    xSemaphoreTake(buffer_mutex[vid], portMAX_DELAY);
    if (first_buf_orig[vid]) audio_buffers[vid][0].buf = first_buf_orig[vid];
    atomic_fetch_add(&stage_gen[vid], 1);
    xSemaphoreGive(buffer_mutex[vid]);
}

// reads the slices of voice i's file (their places; their starts: fill_slice_cache); called
// holding file_mutex[i]
static void load_slices(int i)
{
    // nothing may point into the old cache any more
    xSemaphoreTake(buffer_mutex[i], portMAX_DELAY);
    slice_n[i] = 0;
    if (first_buf_orig[i]) audio_buffers[i][0].buf = first_buf_orig[i];
    atomic_fetch_add(&stage_gen[i], 1);
    xSemaphoreGive(buffer_mutex[i]);
    heap_caps_free(slice_cache[i]);
    slice_cache[i] = NULL;
    slice_cur[i] = -1;
    slice_pending[i] = -1;
    slice_gen[i]++;

    uint32_t frames = audio_files[i].fsize / 4;
    wave_marks_t m = {.start = 0, .end = frames, .n = 0};
    const char *f = audio_files[i].fname;
    size_t len = strlen(f);
    if (strncasecmp(f, "/USR/", 5) == 0 && len > 9 && strcasecmp(f + len - 4, ".RAW") == 0)
    {
        char name[80];
        snprintf(name, sizeof(name), "%.*s", (int)(len - 9), f + 5);
        wave_marks_load(name, frames, &m);
    }
    int n = m.n + 1;
    slice_span_t span[VOICE_SLICES];
    for (int k = 0; k < n; k++)
    {
        span[k].from = (k == 0 ? m.start : m.slices[k - 1]) * 4;
        span[k].to = (k == m.n ? m.end : m.slices[k]) * 4;
    }
    taskENTER_CRITICAL(&slice_lock);
    memcpy(slice_span[i], span, sizeof(span[0]) * n);
    taskEXIT_CRITICAL(&slice_lock);
    slice_n[i] = n;
    if (n > 1) ESP_LOGI("AUDIO", "Voice %d: %d slices", i, n);
    // their starts: now if the voice needs them, else when it goes to Slice mode
    if (voice[i].playback_engine.mode == SLICE && file_manipulation_task_handle != NULL)
        xTaskNotify(file_manipulation_task_handle, BIT_VOICE_SLICES(i), eSetBits);
}

// The first SD_BUF_SZ bytes of every slice into slice_cache, for a voice in Slice mode (file
// manipulation task). The file is locked for one read at a time: the voice may be playing
// from it. Until all are there its slices start a card read later.
static void fill_slice_cache(int vid)
{
    xSemaphoreTake(file_mutex[vid], portMAX_DELAY);
    const uint32_t gen = slice_gen[vid];
    const int n = slice_cache[vid] == NULL ? slice_n[vid] : 0;
    xSemaphoreGive(file_mutex[vid]);
    if (n <= 0) return;
    uint8_t *cache = heap_caps_calloc(n, SD_BUF_SZ, MALLOC_CAP_SPIRAM);
    if (cache == NULL)
    {
        ESP_LOGE("AUDIO", "Voice %d: no memory for %d slices", vid, n);
        return;
    }
    bool same = true;           // (another sound or other markers meanwhile: they ask again)
    for (int k = 0; k < n && same; k++)
    {
        xSemaphoreTake(file_mutex[vid], portMAX_DELAY);
        same = gen == slice_gen[vid];
        if (same)
        {
            const slice_span_t s = slice_span[vid][k];
            const uint32_t len = s.to - s.from < SD_BUF_SZ ? s.to - s.from : SD_BUF_SZ;
            UINT br = 0;        // (every other reader seeks to its own place first)
            if (f_lseek(&audio_files[vid].fil, s.from) != FR_OK ||
                f_read(&audio_files[vid].fil, cache + (size_t)k * SD_BUF_SZ, len, &br) != FR_OK || br < len)
            {
                ESP_LOGW("AUDIO", "Voice %d: slice %d cannot be read ahead", vid, k + 1);
                same = false;
            }
        }
        xSemaphoreGive(file_mutex[vid]);
    }
    xSemaphoreTake(file_mutex[vid], portMAX_DELAY);
    if (same && gen == slice_gen[vid] && slice_cache[vid] == NULL)
    {
        xSemaphoreTake(buffer_mutex[vid], portMAX_DELAY);
        slice_cache[vid] = cache;
        xSemaphoreGive(buffer_mutex[vid]);
        cache = NULL;
        ESP_LOGI("AUDIO", "Voice %d: the starts of its %d slices read", vid, n);
    }
    xSemaphoreGive(file_mutex[vid]);
    heap_caps_free(cache);
}

void audioSlicesChanged(const char *name)
{
    char path[96];
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    for (int i = 0; i < 2; i++)
    {
        xSemaphoreTake(file_mutex[i], portMAX_DELAY);
        if (strcasecmp(audio_files[i].fname, path) == 0) load_slices(i);
        xSemaphoreGive(file_mutex[i]);
    }
}

int audioGetPlayMode(int vid)
{
    return voice[vid].playback_engine.mode;
}

// a voice's file and where it plays, in bytes (test harness state)
void audioGetPlayBounds(int vid, uint32_t *fsize, uint32_t *fpos, uint32_t *start, uint32_t *end)
{
    *fsize = audio_files[vid].fsize;
    *fpos = audio_files[vid].fpos;
    *start = voice[vid].playback_engine.sample_start;
    *end = voice[vid].playback_engine.loop_end;
}

int audioVoiceFile(int vid, char *path, size_t size, uint32_t *fsize)
{
    if (vid < 0 || vid > 1 || size == 0) return -1;
    xSemaphoreTake(file_mutex[vid], portMAX_DELAY);
    snprintf(path, size, "%s", audio_files[vid].fname);
    if (fsize) *fsize = audio_files[vid].fsize;
    xSemaphoreGive(file_mutex[vid]);
    return path[0] ? 0 : -1;
}

int audioGetSlice(int vid, int *count)
{
    if (count) *count = slice_n[vid];
    return slice_cur[vid];
}

_Static_assert(AUDIO_SLICE_MARKS == VOICE_SLICES + 1, "audio.h: AUDIO_SLICE_MARKS");
int audioSliceMarks(int vid, uint32_t at[AUDIO_SLICE_MARKS], uint32_t *gen)
{
    taskENTER_CRITICAL(&slice_lock);
    const int n = slice_n[vid];
    for (int k = 0; k < n; k++) at[k] = slice_span[vid][k].from / 4;
    if (n > 0) at[n] = slice_span[vid][n - 1].to / 4;
    *gen = slice_gen[vid];
    taskEXIT_CRITICAL(&slice_lock);
    return n;
}

// opens filename for voice i (if it is not already the voice's file), keeping the voice's
// sample start and loop points at the same fractions of the file
static void open_voice_file(int i, const char *filename)
{
    FRESULT fr;
    xSemaphoreTake(file_mutex[i], portMAX_DELAY);
    if (strcmp(audio_files[i].fname, filename) != 0) // new file to be assigned
    {
        float ui_sample_start = 0.0f, ui_loop_start = 0.0f, ui_loop_end = 1.0f;

        // calculate percentage ui values (the settings, not where a CV has them just now)
        if(audio_files[i].fsize > 0 && ui_params[i].loop_end > 0){
            ui_sample_start = ui_params[i].sample_start / (float) audio_files[i].fsize;
            ui_loop_start = ui_params[i].loop_start / (float) audio_files[i].fsize;
            ui_loop_end = ui_params[i].loop_end / (float) audio_files[i].fsize;
        }
        


        // close file 
        f_close(&audio_files[i].fil);

        

        // open file; a file that is missing, empty or cannot be opened is replaced by silence
        // (fname then names the silence file, so the next assignAudioFiles() tries again)
        snprintf(audio_files[i].fname, sizeof(audio_files[i].fname), "%s", filename);
        fr = f_open(&audio_files[i].fil, audio_files[i].fname, FA_READ);
        if (fr == FR_OK && f_size(&audio_files[i].fil) < 4)
        {
            f_close(&audio_files[i].fil);
            fr = FR_INVALID_OBJECT;
        }
        if (fr)
        {
            ESP_LOGE("AUDIO", "Voice %d cannot play %s (error %d): playing silence", i, filename, fr);
            snprintf(audio_files[i].fname, sizeof(audio_files[i].fname), "%s", SILENCE_FILE);
            fr = f_open(&audio_files[i].fil, SILENCE_FILE, FA_READ);
            if (fr)
            {
                ensureSilenceFile();
                fr = f_open(&audio_files[i].fil, SILENCE_FILE, FA_READ);
            }
            if (fr)
            {
                ESP_LOGE("AUDIO", "Cannot open %s either (error %d): no usable card", SILENCE_FILE, fr);
                abort();
            }
        }

        // enable fastseek on file
        fast_seek_on(&audio_files[i]);

        // set correct initial read positions
        audio_files[i].fsize = (uint32_t)f_size(&audio_files[i].fil);
        //ESP_LOGI("AUDIO", "Voice %d Filesize %d", i, audio_files[i].fsize);
        //calculate new values for sample start, loop start, loop end
        uint32_t sample_start = (ui_sample_start * audio_files[i].fsize / 4);
        sample_start *= 4;
        voice[i].playback_engine.sample_start = ui_params[i].sample_start = sample_start;

        uint32_t loop_start = (ui_loop_start * audio_files[i].fsize / 4);
        loop_start *= 4;
        voice[i].playback_engine.loop_start = ui_params[i].loop_start = loop_start;

        uint32_t loop_end = (ui_loop_end * audio_files[i].fsize / 4);
        loop_end *= 4;
        voice[i].playback_engine.loop_end = ui_params[i].loop_end = loop_end;

        slice_own_first_buffer(i);
        open_first_buf(&voice[i].playback_engine, &audio_buffers[i][0], &audio_files[i]);
        atomic_fetch_add(&stage_gen[i], 1);
        load_slices(i);
    }
    xSemaphoreGive(file_mutex[i]);
}

// The voices playing file (a slot's path, e.g. "/RAW/123.RAW") switch to silence, so that
// the file can be written (FatFS does not open a file for writing while it is open). The
// next assignAudioFiles() opens the slot's file again.
void releaseAudioFile(const char *file)
{
    for (int i = 0; i < 2; i++) {
        if (strcasecmp(audio_files[i].fname, file) == 0) {
            ESP_LOGI("AUDIO", "Voice %d lets go of %s", i, file);
            open_voice_file(i, SILENCE_FILE);
        }
    }
}

void assignAudioFiles()
{
    //ESP_LOGI("AUDIO", "Assigning slot id audio files");
    cJSON *cfgData = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    if(cfgData != NULL){
        cJSON *slots = cJSON_GetObjectItem(cfgData, "slots");
        if(slots != NULL){
            cJSON *fileObj;
            // critical section re-assigning audio file slots
            for (int i = 0; i < 2; i++)
            {
                fileObj = cJSON_GetArrayItem(slots, i);
                //ESP_LOGE("FILE", "File %s", cJSON_GetObjectItemCaseSensitive(fileObj, "file")->valuestring);
                cJSON *fileItem = cJSON_GetObjectItemCaseSensitive(fileObj, "file");
                char *filename = cJSON_IsString(fileItem) ? fileItem->valuestring : "";
                if(strlen(filename) >= sizeof(audio_files[i].fname)){
                    ESP_LOGE("AUDIO", "Slot %d file name too long: %s", i, filename);
                }else if(strcmp(filename, "") != 0){
                    open_voice_file(i, filename);
                }else ESP_LOGE("AUDIO", "Couldn't assign audio file due to slot being empty");
            }
            // end critical section
        }else ESP_LOGE("AUDIO", "Couldn't fetch slots from config");
    }else ESP_LOGE("AUDIO", "Couldn't open config.jsn");
    cJSON_Delete(cfgData);
}

static void initAudioStructs()
{
    // init audio file structures
    bzero(audio_files, sizeof(audio_f_t) * 2);
    bzero(audio_buffers, sizeof(audio_buffers));
    bzero(voice, sizeof(voice_t) * 2);
    bzero(voice_fifos, sizeof(fifo_t) * 2);
    for (int vid = 0; vid < 2; vid++)
    {
        // all in PSRAM: what plays next is copied to stages[]
        stages[vid].data = heap_caps_calloc(STAGE_N, STAGE_SZ, MALLOC_CAP_INTERNAL);
        if (stages[vid].data == NULL)
        {
            ESP_LOGE("AUDIO", "Voice %d: no memory for its stage", vid);
            abort();
        }
        for (int i = 0; i <= READ_BUFS; i++)
        {
            audio_b_t *b = &audio_buffers[vid][i];
            b->buf = heap_caps_calloc(SD_BUF_SZ, i ? 1 : FIRST_BUFS, MALLOC_CAP_SPIRAM);
            if (b->buf == NULL)
            {
                ESP_LOGE("AUDIO", "Voice %d: no memory for buffer %d", vid, i);
                abort();
            }
        }
        first_buf_orig[vid] = audio_buffers[vid][0].buf;
    }

    //Init matrix - every source on nothing
    for (int j = 0; j < MTX_ROWS; j++) matrix[j].src = j < MTX_SOURCES ? j : 0, matrix[j].dst = MTX_NONE;
    route_rows();

    for (int i = 0; i < 2; i++)
    {
        voice[i].voice_buffer = &audio_buffers[i][0];
        init_adsr(&voice[i].adsr);      // a voice without an envelope: full level at once, stopped in 5 ms
        voice[i].adsr.attack_time = voice[i].adsr.decay_time = 44.1f;
        voice[i].adsr.release_time = 5 * 44.1f;
        voice[i].adsr.sustain_level = 1.0f;
        init_ui_params(&ui_params[i]);
        init_play_mode(&voice[i].playback_engine);
        init_fade(&voice[i]);
        fifo_init(&voice_fifos[i], (int32_t *)heap_caps_calloc(VOICE_FIFO_SZ, sizeof(int32_t), MALLOC_CAP_INTERNAL), VOICE_FIFO_SZ);
    }
#if PB_ANTIALIAS
    for (int n = 1; n <= (1 << PB_MAX_OCTAVES); n++)
        aa_scale[n] = 1.0f / (32768.0f * (float)n);
#endif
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
    m_event_queue = matrix_event_queue;
    ui_ev_queue = ui_ev_q;
    ESP_LOGI("AUDIO", "Starting audio task");

    for (int i = 0; i < 2; i++)
    {
        file_mutex[i] = xSemaphoreCreateMutex();
        if (!file_mutex[i])
            ESP_LOGE("AUDIO", "Couldn't create mutex for audio file struct");
    }
    for (int i = 0; i < 2; i++)
    {
        buffer_mutex[i] = xSemaphoreCreateMutex();
        if (!buffer_mutex[i])
            ESP_LOGE("AUDIO", "Couldn't create mutex for audio buffer struct");
    }
    // 1, overwritten: with more waiting, the ULP a little faster than the blocks kept it full and
    // every CV that many blocks late
    control_queue = xQueueCreate(1, sizeof(uint16_t) * 8);
    initSpiPer(control_queue);
    // (init_i2s in the audio task: its interrupt on core 1)
    for (int v = 0; v < 2; v++) {       // the live waveform's capture (see scope_push)
        scope_buf[v] = heap_caps_calloc(AUDIO_SCOPE_LEN, sizeof(int16_t), MALLOC_CAP_SPIRAM);
        if (!scope_buf[v]) scope_buf[v] = calloc(AUDIO_SCOPE_LEN, sizeof(int16_t));
    }

    initAudioStructs();
    assignAudioFiles();
    recorder_init();

    // 6 KB: the I2S driver's start and the codec repair's log line run on it too
    xTaskCreatePinnedToCore(audio_task, "audio_task", 6144, NULL, 23, &audio_task_h, 1);
    xTaskCreatePinnedToCore(audio_monitor_task, "audio_mon", 3072, NULL, 2, NULL, 0);   // its log lines

}
