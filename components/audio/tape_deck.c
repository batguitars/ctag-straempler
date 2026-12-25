// tape_deck.c: the tape's playing and recording (tape_deck.h)
//
// Audio task and deck's task share: pos (the audio task's; the deck's while held), each track's head and from
// (the deck's), the take's state and head (the audio task's) and tail (the deck's). In the audio task only loads
// and stores of 32-bit atomics: the others call a helper in IRAM, which is full.
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "audio.h"
#include "recorder.h"
#include "tape_deck.h"

static const char *TAG = "DECK";

#define CHUNK TAPE_ALIGN                // samples a card read or write: 8 KB
#define RING (32 * CHUNK)               // 256 KB, 3 s
#define FRAMES 32                       // a block; the tape's place is always a multiple of it
#define SECTOR 256                      // samples
#define FADE 128                        // samples at a cut: 2.9 ms
#define RAMP (1.0f * FRAMES / FADE)     // a gain's way in one block
#define QUIET 128                       // of 32768: a clip that starts below it keeps its attack
#define CUED (4 * CHUNK)                // read before it plays: 0.37 s
#define REFILL (RATE_MS(120))           // an undo while it plays is heard after this
#define RATE_MS(ms) ((ms) * TAPE_RATE / 1000 / FRAMES * FRAMES)

// A track's read-ahead. The sample of place p on the tape is at ring[p % RING], there for from <= p < head
typedef struct
{
    int16_t *ring;
    atomic_uint from, head;
    float gl, gr;                       // the audio task's: the gains now
    atomic_uint want_l, want_r;         // floats
} track_t;
static track_t trk[DECK_TRACKS];

// The take: written by the audio task at head, to the card from tail on; both from its start
enum { TAKE_FREE, TAKE_ON, TAKE_TAIL, TAKE_DONE };      // free -> on -> (tail) -> done: the audio task; -> free: the deck's
static struct
{
    int16_t *ring;
    atomic_int state;
    atomic_uint head, tail;
    uint32_t at, len;                   // on the tape; len once it is over
    int track;
    deck_src_t src;
    uint32_t skip;                      // samples of the input to leave out
    uint32_t pool, max;                 // its place in the pool: set while it is free
    bool begun;                         // the deck's task: tape_take_begin done
} take;

static atomic_int is_open, want_play, want_rec, room;  // room: a take can start
static atomic_int hold, held;          // the deck's task has the tracks and the place to itself once held
static atomic_uint pos;
static atomic_int rec_track, rec_src, input_delay;
static atomic_int moving;
static float deck_gain;                 // the audio task's
static atomic_uint n_dry, n_cut, least;

static tape_t *tape;                    // the deck's task's
static bool broken;                     // the pool could not be opened again
static TaskHandle_t task;
static QueueHandle_t requests;
static int16_t *io_buf;                 // a chunk and a sector more
static atomic_int last_err;
static atomic_uint pool_left;
static atomic_int undo_n, redo_n, clips_n;
static char open_name[TAPE_NAME_MAX + 1];

typedef struct
{
    enum { RQ_OPEN, RQ_MAKE, RQ_CLOSE, RQ_SEEK, RQ_UNDO, RQ_REDO, RQ_MIXER } what;
    uint32_t pos;
    int track;
    tape_track_t mix;
    char name[TAPE_NAME_MAX + 1];
} request_t;

static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline float unbits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline float toward(float g, float want, float by) { return g < want - by ? g + by : g > want + by ? g - by : want; }

// ---- the audio task

bool deck_wants_input(void)
{
    if (!atomic_load(&is_open)) return false;
    const int st = atomic_load(&take.state);
    return st == TAKE_ON || st == TAKE_TAIL ? take.src == DECK_SRC_INPUT
                                            : atomic_load(&want_rec) && atomic_load(&rec_src) == DECK_SRC_INPUT;
}

bool deck_wants_voice(int vid)
{
    if (!atomic_load(&is_open)) return false;
    const int st = atomic_load(&take.state);
    if (st == TAKE_ON || st == TAKE_TAIL) return take.src == (deck_src_t)(DECK_SRC_VOICE1 + vid);
    return atomic_load(&want_rec) && atomic_load(&rec_src) == DECK_SRC_VOICE1 + vid;
}

bool deck_moving(void) { return atomic_load(&moving); }

static inline int16_t to16(float x)
{
    x *= 32768.0f;
    return x >= 32767.0f ? 32767 : x <= -32768.0f ? -32768 : (int16_t)(x < 0.0f ? x - 0.5f : x + 0.5f);
}

// a block of the source behind the take; false: the card is 3 s behind
static bool take_push(const float *sum, const int32_t *in, float *const voice[2], uint32_t end)
{
    const uint32_t h = atomic_load_explicit(&take.head, memory_order_relaxed);
    if (h + FRAMES - atomic_load_explicit(&take.tail, memory_order_acquire) > RING) return false;
    const float *v = take.src == DECK_SRC_MIX ? sum : take.src == DECK_SRC_INPUT ? NULL : voice[take.src - DECK_SRC_VOICE1];
    uint32_t w = h;
    for (int i = 0; i < FRAMES && w < end; i++)
    {
        if (take.skip > 0) { take.skip--; continue; }
        int16_t s = 0;
        if (v) s = to16((v[2 * i] + v[2 * i + 1]) * 0.5f);
        else if (take.src == DECK_SRC_INPUT && in) s = (int16_t)(((in[2 * i] >> 16) + (in[2 * i + 1] >> 16)) / 2);
        take.ring[w++ % RING] = s;
    }
    atomic_store_explicit(&take.head, w, memory_order_release);
    return true;
}

static void take_over(uint32_t len)
{
    take.len = len;
    atomic_store_explicit(&take.state, TAKE_DONE, memory_order_release);
    xTaskNotifyGive(task);
}

static void take_block(const float *sum, const int32_t *in, float *const voice[2], bool rolling, uint32_t at)
{
    int st = atomic_load_explicit(&take.state, memory_order_acquire);
    const bool want = rolling && atomic_load(&want_rec);
    if (st == TAKE_FREE)
    {
        if (!want || !atomic_load_explicit(&room, memory_order_acquire)) return;
        take.track = atomic_load(&rec_track);
        take.src = (deck_src_t)atomic_load(&rec_src);
        take.skip = take.src == DECK_SRC_INPUT ? atomic_load(&input_delay) : 0;
        take.at = at;
        atomic_store(&take.head, 0);
        atomic_store(&take.tail, 0);
        atomic_store_explicit(&take.state, st = TAKE_ON, memory_order_release);
        xTaskNotifyGive(task);
    }
    if (st == TAKE_ON)
    {
        if (!want || at - take.at >= take.max)      // punched out here; the input has some more to come
        {
            take.len = at - take.at;
            atomic_store_explicit(&take.state, st = TAKE_TAIL, memory_order_release);
            if (want) atomic_store(&want_rec, false);
        }
        else if (!take_push(sum, in, voice, UINT32_MAX))
        {
            atomic_store(&n_cut, atomic_load(&n_cut) + 1);
            atomic_store(&want_rec, false);
            take_over(atomic_load(&take.head));
        }
    }
    if (st == TAKE_TAIL)
    {
        if (atomic_load(&take.head) < take.len && !take_push(sum, in, voice, take.len)) take.len = atomic_load(&take.head);
        if (atomic_load(&take.head) >= take.len) take_over(take.len);
    }
}

// (the rest runs from flash: IRAM is nearly full)
static IRAM_ATTR __attribute__((noinline)) void mix_track(float *sum, const int16_t *s, float l0, float r0, float l1, float r1)
{
    const float sc = 1.0f / 32768.0f, dl = (l1 - l0) * (sc / FRAMES), dr = (r1 - r0) * (sc / FRAMES);
    float l = l0 * sc, r = r0 * sc;
    for (int i = 0; i < FRAMES; i++)
    {
        l += dl;
        r += dr;
        sum[2 * i] += s[i] * l;
        sum[2 * i + 1] += s[i] * r;
    }
}

void deck_block(float *sum, const int32_t *in, float *const voice[2], int n)
{
    if (!atomic_load_explicit(&is_open, memory_order_acquire) || n != 2 * FRAMES) return;
    const bool holding = atomic_load_explicit(&hold, memory_order_acquire);
    if (!holding && atomic_load(&held)) atomic_store(&held, false);
    else if (atomic_load(&held)) return;
    const uint32_t at = atomic_load_explicit(&pos, memory_order_relaxed);
    const bool rolling = atomic_load(&want_play) && !holding && at + FRAMES <= TAPE_LEN;
    if (!rolling && !holding && at + FRAMES > TAPE_LEN && atomic_load(&want_play))
    {
        atomic_store(&want_play, false);
        atomic_store(&want_rec, false);
    }

    take_block(sum, in, voice, rolling, at);
    const int st = atomic_load(&take.state);
    const float was = deck_gain;
    deck_gain = toward(was, rolling ? 1.0f : 0.0f, RAMP);
    if (was == 0.0f && !rolling)        // it stands
    {
        for (int k = 0; k < DECK_TRACKS; k++) trk[k].gl = trk[k].gr = 0.0f;
        const bool busy = st == TAKE_ON || st == TAKE_TAIL;
        if (atomic_load(&moving) != busy) atomic_store(&moving, busy);
        if (holding && !busy) atomic_store_explicit(&held, true, memory_order_release);
        return;
    }
    if (!atomic_load(&moving)) atomic_store(&moving, true);

    for (int k = 0; k < DECK_TRACKS; k++)
    {
        track_t *t = &trk[k];
        const uint32_t head = atomic_load_explicit(&t->head, memory_order_acquire);
        if (at < atomic_load(&t->from) || at + FRAMES > head)
        {
            if (at + FRAMES <= TAPE_LEN) atomic_store(&n_dry, atomic_load(&n_dry) + 1);
            t->gl = t->gr = 0.0f;
            continue;
        }
        if (rolling && head < TAPE_LEN && head - at < atomic_load(&least)) atomic_store(&least, head - at);
        // (what is recorded over is not heard)
        const float on = !rolling || (st == TAKE_ON && take.track == k) ? 0.0f : 1.0f;
        const float l0 = t->gl, r0 = t->gr;
        t->gl = toward(l0, on * unbits(atomic_load(&t->want_l)), RAMP);
        t->gr = toward(r0, on * unbits(atomic_load(&t->want_r)), RAMP);
        if (l0 == 0.0f && r0 == 0.0f && t->gl == 0.0f && t->gr == 0.0f) continue;
        mix_track(sum, &t->ring[at % RING], l0, r0, t->gl, t->gr);
    }
    if (at + FRAMES <= TAPE_LEN) atomic_store_explicit(&pos, at + FRAMES, memory_order_release);
}

// ---- the deck's task: the card

static bool show_counts(uint32_t *from, uint32_t *max)
{
    const bool ok = tape && tape_take_room(tape, from, max) == TAPE_OK;
    atomic_store(&pool_left, ok ? tape->pool_len - *from : 0);
    atomic_store(&undo_n, tape ? tape->now : 0);
    atomic_store(&redo_n, tape ? tape->last - tape->now : 0);
    atomic_store(&clips_n, tape ? tape->list[tape->now].n : 0);
    return ok;
}

static void show(void)
{
    uint32_t from = 0, max = 0;
    const bool ok = show_counts(&from, &max);
    atomic_store(&room, false);         // (first: the audio task may start one at any time)
    if (atomic_load(&take.state) != TAKE_FREE) return;
    take.pool = from;
    take.max = max / FRAMES * FRAMES;
    take.begun = false;
    atomic_store_explicit(&room, ok, memory_order_release);
}

static void gains(int k)
{
    const tape_track_t *m = &tape->track[k];
    const float g = m->mute ? 0.0f : m->level;
    atomic_store(&trk[k].want_l, bits(m->pan > 0.0f ? g * (1.0f - m->pan) : g));
    atomic_store(&trk[k].want_r, bits(m->pan < 0.0f ? g * (1.0f + m->pan) : g));
}

// the audio task lets go of the tracks: the sound fades out, a take ends
static void take_hold(void)
{
    if (atomic_load(&take.state) != TAKE_FREE) atomic_store(&want_rec, false);
    atomic_store(&hold, true);
    while (!atomic_load_explicit(&held, memory_order_acquire) && atomic_load(&take.state) != TAKE_DONE) vTaskDelay(1);
}

// one card read: n samples of the pool, not over its end
static bool pool_read(uint32_t from, uint32_t n, int16_t **at)
{
    // whole sectors in one go: FatFS makes three reads of one that starts and ends in between
    const uint32_t first = from / SECTOR * SECTOR, all = (from + n - first + SECTOR - 1) / SECTOR * SECTOR;
    UINT br = 0;
    *at = io_buf + (from - first);
    return f_lseek(&tape->pool, (FSIZE_t)first * 2) == FR_OK && f_read(&tape->pool, io_buf, all * 2, &br) == FR_OK && br == all * 2;
}

// the samples of a track from `at` on, with the fades at its cuts. true: `out` holds all n (n <= CHUNK)
static bool render(int k, uint32_t at, int16_t *out, uint32_t n)
{
    for (uint32_t done = 0; done < n;)
    {
        uint32_t from;
        const uint32_t p = at + done, len = tape_find(tape, k, p, n - done, &from);
        if (len == 0 || from == TAPE_SILENCE)
        {
            memset(out + done, 0, (len ? len : n - done) * 2);
            if (len == 0) return true;
            done += len;
            continue;
        }
        const tape_clip_t c = *tape_clip_at(tape, k, p);
        const tape_clip_t *next = tape_clip_at(tape, k, c.at + c.len), *prev = c.at ? tape_clip_at(tape, k, c.at - 1) : NULL;
        int16_t *s;
        if (!pool_read(from, len, &s)) return false;
        memcpy(out + done, s, len * 2);
        // (a clip that goes on where the one before ends in the pool was cut and is whole)
        const uint32_t fade = c.len / 2 < FADE ? c.len / 2 : FADE, i = p - c.at;
        const bool whole_in = prev && prev->from + prev->len == c.from, whole_out = next && next->from == c.from + c.len;
        static bool soft[DECK_TRACKS];          // the clip under way starts in silence
        if (i == 0) soft[k] = abs(s[0]) < QUIET;
        if (!whole_in && !soft[k])
            for (uint32_t j = i; j < fade && j - i < len; j++) out[done + j - i] = (int32_t)out[done + j - i] * (int32_t)j / (int32_t)fade;
        if (!whole_out)
            for (uint32_t j = i > c.len - fade ? i : c.len - fade; j < i + len; j++)
                out[done + j - i] = (int32_t)out[done + j - i] * (int32_t)(c.len - 1 - j) / (int32_t)fade;
        done += len;
    }
    return true;
}

// the next chunk of a track (up to a multiple of CHUNK)
static bool read_on(int k)
{
    track_t *t = &trk[k];
    const uint32_t h = atomic_load(&t->head);
    uint32_t n = CHUNK - h % CHUNK;
    if (n > TAPE_LEN - h) n = TAPE_LEN - h;
    if (!render(k, h, &t->ring[h % RING], n)) return false;
    atomic_store_explicit(&t->head, h + n, memory_order_release);
    return true;
}

static void start_at(int k, uint32_t at)
{
    atomic_store(&trk[k].head, 0);
    atomic_store(&trk[k].from, at);
    atomic_store(&trk[k].head, at);
}

// the tracks from the tape's place on, while the audio task holds
static void cue(uint32_t at)
{
    atomic_store(&pos, at);
    for (int k = 0; k < DECK_TRACKS; k++) start_at(k, at);
    bool ok = true;
    for (int k = 0; k < DECK_TRACKS; k++)
        while (ok && atomic_load(&trk[k].head) < TAPE_LEN && atomic_load(&trk[k].head) - at < CUED) ok = read_on(k);
    if (!ok) atomic_store(&last_err, TAPE_CARD);
}

// The list changed under what was read ahead: a moment from now on read it again. The old sound goes over into
// the new one there
static bool read_again(int k)
{
    track_t *t = &trk[k];
    static int16_t old[FADE];
    const uint32_t at = atomic_load(&pos) + REFILL, head = atomic_load(&t->head);
    if (at + FADE >= head || at < atomic_load(&t->from)) return true;       // (nothing read that far: only what comes)
    atomic_store(&t->head, at);
    // (nobody else touches it now: the audio task stops at head, the next chunk starts there)
    for (int i = 0; i < FADE; i++) old[i] = t->ring[(at + i) % RING];
    uint32_t n = CHUNK - at % CHUNK;
    if (n < FADE) n += CHUNK;                       // (all of the fade in one piece)
    int16_t *b = heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM);
    if (!b) return false;
    bool ok = true;
    for (uint32_t d = 0; ok && d < n && at + d < TAPE_LEN;)
    {
        uint32_t m = CHUNK - (at + d) % CHUNK;
        if (m > n - d) m = n - d;
        if (m > TAPE_LEN - at - d) m = TAPE_LEN - at - d;
        ok = render(k, at + d, b + d, m);
        d += m;
    }
    if (ok)
    {
        if (n > TAPE_LEN - at) n = TAPE_LEN - at;
        for (uint32_t i = 0; i < n; i++)
            t->ring[(at + i) % RING] = i < FADE ? (old[i] * (FADE - (int)i) + b[i] * (int)i) / FADE : b[i];
        atomic_store_explicit(&t->head, at + n, memory_order_release);
    }
    heap_caps_free(b);
    return ok;
}

// a chunk of the take, or its end
static bool write_on(void)
{
    const uint32_t t = atomic_load(&take.tail), n = atomic_load_explicit(&take.head, memory_order_acquire) - t;
    int16_t *b = &take.ring[t % RING];
    if (n < CHUNK) memset(b + n, 0, (CHUNK - n) * 2);       // (its last; the audio task is through with it)
    UINT bw = 0;
    if (f_lseek(&tape->pool, (FSIZE_t)(take.pool + t) * 2) != FR_OK || f_write(&tape->pool, b, CHUNK * 2, &bw) != FR_OK ||
        bw != CHUNK * 2) return false;
    atomic_store_explicit(&take.tail, t + (n < CHUNK ? n : CHUNK), memory_order_release);
    return true;
}

// a take that is all on the card gets its place on the tape
static void take_finish(uint32_t len)
{
    tape_err_t err = f_sync(&tape->pool) == FR_OK ? TAPE_OK : TAPE_CARD;
    if (err == TAPE_OK && len > 0) err = tape_take_end(tape, take.track, take.at, take.pool, len);
    if (err != TAPE_OK) ESP_LOGE(TAG, "The take: %s", deck_err_name(err));
    atomic_store(&last_err, err);
    uint32_t from = 0, max = 0;
    show_counts(&from, &max);           // (before it no longer counts as busy)
    atomic_store_explicit(&take.state, TAKE_FREE, memory_order_release);
    show();
}

static void free_memory(void)
{
    for (int k = 0; k < DECK_TRACKS; k++) heap_caps_free(trk[k].ring), trk[k].ring = NULL;
    heap_caps_free(take.ring);
    heap_caps_free(io_buf);
    take.ring = io_buf = NULL;
}

static bool get_memory(void)
{
    bool ok = true;
    for (int k = 0; k < DECK_TRACKS; k++) ok = (trk[k].ring = heap_caps_malloc(RING * 2, MALLOC_CAP_SPIRAM)) && ok;
    ok = (take.ring = heap_caps_malloc(RING * 2, MALLOC_CAP_SPIRAM)) && ok;
    ok = (io_buf = heap_caps_malloc((CHUNK + SECTOR) * 2, MALLOC_CAP_SPIRAM)) && ok;
    if (!ok) free_memory();
    return ok;
}

static void shut(void)
{
    if (!tape) return;
    atomic_store(&want_play, false);
    atomic_store(&want_rec, false);
    atomic_store(&is_open, false);
    vTaskDelay(2);                      // (a block of the audio task that is under way)
    atomic_store(&held, false);
    atomic_store(&moving, false);
    tape_close(tape);
    tape = NULL;
    free_memory();
    show();
}

static tape_err_t open_it(const char *name, bool make)
{
    if (!get_memory()) return TAPE_MEMORY;
    const tape_err_t err = make ? tape_make(&tape, name) : tape_open(&tape, name);
    if (err != TAPE_OK)
    {
        free_memory();
        return err;
    }
    strcpy(open_name, name);
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        gains(k);
        trk[k].gl = trk[k].gr = 0.0f;
    }
    deck_gain = 0.0f;
    broken = false;
    atomic_store(&last_err, TAPE_OK);
    atomic_store(&n_dry, 0);
    atomic_store(&n_cut, 0);
    atomic_store(&least, RING);
    atomic_store(&take.state, TAKE_FREE);
    atomic_store(&want_play, false);
    atomic_store(&want_rec, false);
    show();
    atomic_store(&hold, false);
    atomic_store(&held, false);
    cue(0);
    atomic_store_explicit(&is_open, true, memory_order_release);
    return atomic_load(&last_err);
}

// the audio task has been asked to hold and does, no take is under way
static void serve(const request_t *r)
{
    tape_err_t err = TAPE_OK;
    if (tape && broken) broken = !tape_reopen(tape);
    switch (r->what)
    {
        case RQ_OPEN:
        case RQ_MAKE:
        {
            const bool had = tape != NULL;
            char old[TAPE_NAME_MAX + 1];
            strcpy(old, open_name);
            shut();
            err = open_it(r->name, r->what == RQ_MAKE);
            if (err != TAPE_OK && !tape && had) open_it(old, false);        // the one there was stays
            break;
        }
        case RQ_CLOSE:
            shut();
            break;
        case RQ_SEEK:
            atomic_store(&last_err, TAPE_OK);
            cue(r->pos < TAPE_LEN ? r->pos / FRAMES * FRAMES : TAPE_LEN);
            err = atomic_load(&last_err);
            break;
        case RQ_UNDO:
        case RQ_REDO:
            err = atomic_load(&take.state) != TAKE_FREE ? TAPE_NOTHING : r->what == RQ_UNDO ? tape_undo(tape) : tape_redo(tape);
            if ((err == TAPE_OK || err == TAPE_NOT_SAVED) && atomic_load(&held))
            {
                atomic_store(&last_err, err);
                cue(atomic_load(&pos));
                err = atomic_load(&last_err);
            }
            else if (err == TAPE_OK || err == TAPE_NOT_SAVED)
                for (int k = 0; k < DECK_TRACKS; k++)
                    if (!read_again(k)) err = TAPE_CARD;
            show();
            break;
        case RQ_MIXER:
            tape->track[r->track] = r->mix;
            gains(r->track);
            err = tape_save(tape);
            break;
    }
    atomic_store(&last_err, err);
}

static void deck_task(void *arg)
{
    request_t r;
    int fails = 0;                      // writes of the take in a row
    for (;;)
    {
        // a request; a take that is over is put away first, and one that is under way is ended for some
        const int st = tape ? atomic_load_explicit(&take.state, memory_order_acquire) : TAKE_FREE;
        if (st != TAKE_DONE && xQueuePeek(requests, &r, 0) == pdTRUE)
        {
            const bool alone = r.what == RQ_SEEK || r.what == RQ_CLOSE || r.what == RQ_OPEN || r.what == RQ_MAKE ||
                               ((r.what == RQ_UNDO || r.what == RQ_REDO) && !atomic_load(&moving));
            if (tape && alone && !atomic_load(&held)) take_hold();
            if (!tape || !alone || (atomic_load(&held) && atomic_load(&take.state) == TAKE_FREE))
            {
                if (!tape && r.what != RQ_OPEN && r.what != RQ_MAKE) atomic_store(&last_err, r.what == RQ_CLOSE ? TAPE_OK : TAPE_NONE);
                else serve(&r);
                atomic_store(&hold, false);
                while (atomic_load(&is_open) && atomic_load(&held)) vTaskDelay(1);
                xQueueReceive(requests, &r, 0);     // (it counts as busy until now)
                continue;
            }
        }
        if (!tape)
        {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }

        if (st != TAKE_FREE && !take.begun)
        {
            uint32_t from, max;             // (as show() said: only the redo steps go now)
            tape_take_begin(tape, &from, &max);
            take.begun = true;
            atomic_store(&redo_n, 0);
        }
        // the stream nearest to its end first; the take counts by the room it has left
        const uint32_t at = atomic_load_explicit(&pos, memory_order_acquire);
        const bool running = atomic_load(&moving);
        int which = -1;
        uint32_t close = RING - CHUNK + 1;      // (only with room for a chunk)
        for (int k = 0; k < DECK_TRACKS; k++)
        {
            uint32_t h = atomic_load(&trk[k].head);
            if (h >= TAPE_LEN) continue;
            if (h < at)                         // ran dry: on from a moment ahead
            {
                start_at(k, at + CHUNK < TAPE_LEN ? (at / CHUNK + 1) * CHUNK : TAPE_LEN);
                h = atomic_load(&trk[k].head);
                if (h >= TAPE_LEN) continue;
            }
            if (h - at < close) close = h - at, which = k;
        }
        const uint32_t wait = st == TAKE_FREE ? 0 : atomic_load_explicit(&take.head, memory_order_acquire) - atomic_load(&take.tail);
        if (st == TAKE_DONE ? wait > 0 || which < 0 || close > RING / 2 : wait >= CHUNK && RING - wait < close + CHUNK) which = DECK_TRACKS;
        // a sample voice needs the card: it goes first while every stream has a second in hand
        if (which >= 0 && running && close > TAPE_RATE && RING - wait > TAPE_RATE && audioReadersShort())
        {
            vTaskDelay(1);
            continue;
        }
        if (which < 0)
        {
            ulTaskNotifyTake(pdTRUE, running ? 1 : pdMS_TO_TICKS(50));
            continue;
        }
        bool ok = true;
        if (which < DECK_TRACKS) ok = read_on(which);
        else if (wait > 0) ok = write_on();
        else take_finish(take.len);
        if (ok)
        {
            if (which == DECK_TRACKS) fails = 0;
            continue;
        }
        // The card failed: everything stops, and it is tried again. The rest of a take waits in memory for that;
        // after 5 s what is on the card of it is kept
        ESP_LOGE(TAG, "The card failed");
        atomic_store(&want_rec, false);
        atomic_store(&want_play, false);
        atomic_store(&last_err, TAPE_CARD);
        broken = !tape_reopen(tape);
        if (which == DECK_TRACKS && ++fails > 25)
        {
            while (atomic_load(&take.state) != TAKE_DONE) vTaskDelay(1);
            take_finish(atomic_load(&take.tail));
            atomic_store(&last_err, TAPE_CARD);
            fails = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

// ---- for the menus and the harness

static bool request(const request_t *r)
{
    if (!task)
    {
        requests = xQueueCreate(4, sizeof(request_t));
        // core 1, below the audio task and the voices' readers: measured (PROGRESS.md, tapebench)
        if (!requests || xTaskCreatePinnedToCore(deck_task, "tape_deck", 6144, NULL, 20, &task, 1) != pdPASS)
        {
            if (requests) vQueueDelete(requests);
            requests = NULL;
            task = NULL;
            return false;
        }
    }
    if (xQueueSend(requests, r, 0) != pdTRUE) return false;
    xTaskNotifyGive(task);
    return true;
}

bool deck_open(const char *name, bool make)
{
    request_t r = {.what = make ? RQ_MAKE : RQ_OPEN};
    if (strlen(name) > TAPE_NAME_MAX) return false;
    strcpy(r.name, name);
    return request(&r);
}

void deck_close(void) { request(&(request_t){.what = RQ_CLOSE}); }
bool deck_seek(uint32_t p) { return request(&(request_t){.what = RQ_SEEK, .pos = p}); }
bool deck_undo(void) { return request(&(request_t){.what = RQ_UNDO}); }
bool deck_redo(void) { return request(&(request_t){.what = RQ_REDO}); }

bool deck_mixer(int track, float level, float pan, bool mute)
{
    if (track < 0 || track >= DECK_TRACKS || !(level >= 0.0f && level <= 1.0f) || !(pan >= -1.0f && pan <= 1.0f)) return false;
    return request(&(request_t){.what = RQ_MIXER, .track = track, .mix = {.level = level, .pan = pan, .mute = mute}});
}

void deck_play(bool on)
{
    if (!atomic_load(&is_open)) return;
    if (!on) atomic_store(&want_rec, false);
    atomic_store(&want_play, on);
    xTaskNotifyGive(task);
}

void deck_record(bool on)
{
    if (atomic_load(&is_open)) atomic_store(&want_rec, on);
}

void deck_target(int track, deck_src_t src)
{
    if (track >= 0 && track < DECK_TRACKS) atomic_store(&rec_track, track);
    if ((unsigned)src < DECK_SRC_COUNT) atomic_store(&rec_src, src);
}

void deck_input_delay(int samples)
{
    if (samples >= 0 && samples <= TAPE_RATE / 10) atomic_store(&input_delay, samples);
}

void deck_status(deck_status_t *st)
{
    memset(st, 0, sizeof(*st));
    st->open = atomic_load(&is_open);
    st->err = (tape_err_t)atomic_load(&last_err);
    const int tk = atomic_load(&take.state);
    st->busy = (requests && uxQueueMessagesWaiting(requests) > 0) || (st->open && (tk == TAKE_TAIL || tk == TAKE_DONE));
    st->track = atomic_load(&rec_track);
    st->src = (deck_src_t)atomic_load(&rec_src);
    if (!st->open) return;
    strcpy(st->name, open_name);
    st->playing = atomic_load(&moving) && atomic_load(&want_play);
    st->recording = tk == TAKE_ON;
    st->pos = atomic_load(&pos);
    st->pool_left = atomic_load(&pool_left);
    st->undo = atomic_load(&undo_n);
    st->redo = atomic_load(&redo_n);
    st->clips = atomic_load(&clips_n);
    st->dry = atomic_load(&n_dry);
    st->cut_short = atomic_load(&n_cut);
    st->least = atomic_load(&least);
}

const char *deck_err_name(tape_err_t e)
{
    static const char *const names[] = {"ok", "not a name", "there is one of that name", "no such tape", "TAPE.JSN cannot be read",
        "no room on the card", "the card failed", "no memory", "the pool is full", "too many clips", "not saved", "nothing to do"};
    return (unsigned)e < sizeof(names) / sizeof(names[0]) ? names[e] : "?";
}

const char *deck_src_name(deck_src_t s)
{
    static const char *const names[] = {"voice1", "voice2", "input", "mix"};
    return (unsigned)s < DECK_SRC_COUNT ? names[s] : "?";
}
