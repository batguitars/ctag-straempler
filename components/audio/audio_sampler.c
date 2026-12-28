// The sampler: a voice's sound from its file on the card. The tasks that read the card ahead of what plays,
// the voices' files and their slices, and the resampler that makes a block of it (the engine at the end of
// "the engine"). What it shares with the audio engine's other files: audio_priv.h
#include "audio_priv.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "fast_math.h"
#include "fileio.h"
#include "fill_buffer.h"
#include "modulation.h"
#include "read_ahead.h"
#include "read_stage.h"
#include "sampler_fifo.h"
#include "tape_deck.h"
#include "testharness.h"
#include "ui_events.h"
#include "wave.h"

#define SILENCE_FILE "/SILENCE.RAW"   /* FatFS path of the file played by a voice without a sound */

// a voice's file reader task's notification bits: the buffer in use is empty; play the
// sound from its start again
#define BIT_VOICE(v) (0x01 << (v))
#define BIT_VOICE_RETRIG(v) (0x08 << (v))
// file_manipulation_task's (its own notification value): read the voice's first buffer again
#define BIT_VOICE_TRIG(v) (0x01 << (v))
#define BIT_VOICE_SLICES(v) (0x04 << (v))   // read the starts of the slices
// Above speed 1 the resampler steps over samples. PB_ANTIALIAS 1: it averages the samples
// of each step (a box filter as wide as the step), which takes out much of what would fold
// back as aliasing; 0: it drops them (the original firmware's rougher, lo-fi top end).
#ifndef PB_ANTIALIAS
#define PB_ANTIALIAS 1
#endif
#define VOICE_FIFO_SZ ((BUF_SZ / 2) * (1 << PB_MAX_OCTAVES) + 1)   // a block's frames at the most, and the next one
_Static_assert((VOICE_FIFO_SZ - 1) * 4 <= SD_BUF_SZ, "a block at the top speed must fit in one SD buffer");

audio_f_t audio_files[2];
// a voice's buffers: [0] its first (the sound's start, ready for a trigger), then READ_BUFS it reads
// into in turn, READ_AHEAD_MAX of them ahead of the one that plays (read_ahead.h)
static audio_b_t audio_buffers[2][1 + READ_BUFS];
static fifo_t voice_fifos[2];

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

// reload task handles
static TaskHandle_t file_reader_task_handle[2] = {NULL};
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

void trigger_buffer_reload(int vid, TaskHandle_t *handle)
{
    xTaskNotify(*handle, BIT_VOICE_TRIG(vid), eSetBits);
}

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
volatile uint8_t reader_stage[2];
volatile int64_t sd_read_at;     // when a card read last started (the codec repair's log)
static volatile uint32_t reader_wakes[2], reader_switches[2], reader_stale[2], reader_retrigs[2];
static volatile uint8_t manip_stage;            // the file manipulation task: 0 waiting, 1 voice 0's first buffer, 2 voice 1's; 3, 4 their slices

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
            xQueueSend(audio_ui_queue, &ev, 0);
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
int note_wait[2] = {-1, -1};         // frames waited so far; -1: not waiting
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

// The way a sampler voice plays: as a CV on Speed says (below its middle backwards), else as
// the menu says. Once a block, before the triggers and also while the voice is silent, so
// that a note starts the right way round with its first buffer loaded for it (until
// 2026-12-23 only while it sounded: the first note after a change started the old way, turned
// round and soon ended; and a voice whose Speed row went away stayed turned round).
IRAM_ATTR void update_direction(int vid)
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
    const audio_b_t *b = voice[vid].voice_buffer;
    if (b)              // (none yet in the first half second after a start)
    {
        d->buf_index = (int)(b - audio_buffers[vid]);
        d->buf_len = b->len;
        d->buf_rpos = b->rpos;
    }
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

// Once a block: where the voice plays. In Slice mode its slice says so, else the settings and the matrix
IRAM_ATTR void sampler_points(int vid)
{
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
}

// ---- the sampler: the voice's sound from its file on the card (the engine)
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

const voice_engine_t sampler_engine = {
    .name = "Sampler",
    .mono = false,
    .start = sampler_start,
    .block = sampler_block,
    .render = sampler_render,
};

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

// a trigger, before the voice starts
IRAM_ATTR void slice_trigger(int vid)
{
    if (voice[vid].playback_engine.mode == SLICE) slice_pending[vid] = slice_choose(vid);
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

// the tasks that read the card (called on the audio task's core)
void sampler_start_tasks(void)
{
    xTaskCreatePinnedToCore(stage_task, "stage_task", 2560, NULL, 22, &stage_task_h, 1);
    // The readers on either core: kept on this one, two octaves up the audio task left them too little time and
    // the card fell behind. Below stage_task, which has the more urgent work, and above a tape's (20)
    for (int vid = 0; vid < 2; vid++)
        xTaskCreate(file_reader_task, "file_reader_task", 4096, (void *)(intptr_t)vid, 21, &file_reader_task_handle[vid]);
    xTaskCreate(file_manipulation_task, "file_manipulation_task", 4096, NULL, 22, &file_manipulation_task_handle);
}

// the locks, the voices' buffers; before any file is opened
void sampler_init(void)
{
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
    bzero(audio_files, sizeof(audio_f_t) * 2);
    bzero(audio_buffers, sizeof(audio_buffers));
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
    for (int i = 0; i < 2; i++)
    {
        voice[i].voice_buffer = &audio_buffers[i][0];
        init_play_mode(&voice[i].playback_engine);
        fifo_init(&voice_fifos[i], (int32_t *)heap_caps_calloc(VOICE_FIFO_SZ, sizeof(int32_t), MALLOC_CAP_INTERNAL), VOICE_FIFO_SZ);
    }
#if PB_ANTIALIAS
    for (int n = 1; n <= (1 << PB_MAX_OCTAVES); n++)
        aa_scale[n] = 1.0f / (32768.0f * (float)n);
#endif
}
