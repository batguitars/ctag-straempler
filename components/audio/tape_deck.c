// tape_deck.c: the tape's playing and recording (tape_deck.h)
//
// Time runs in samples played, v, which goes on where the tape's place jumps back (a loop, a seek): the tracks'
// memory and the take follow v, and loops_t says which place a v has, the same to everyone.
//
// Audio task and deck's task share: v and place (the audio task's; the deck's while held), each track's head and
// from (the deck's), the take's head and segments (the audio task's) and its tail (the deck's). In the audio task
// only loads and stores of 32-bit atomics: the others call a helper in IRAM, which is full.
//
// A cut (a clip's start or end, a punch, a loop's jump) would click. There the last level heard goes on into the
// new sound and dies away over FADE samples: a loud note's start stays as it is, and what goes on without a
// change of level is not touched.
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "audio.h"
#include "fileio.h"
#include "close_file.h"
#include "esp_timer.h"
#include "tape_deck.h"
#include "wave.h"

static const char *TAG = "DECK";

#define CHUNK TAPE_ALIGN                // samples a card read or write: 8 KB
// 168 KB, 1.95 s, for each track and the take: 840 KB of PSRAM (until 2026-12-25 2.2 s: the sample voices have the rest).
// On the module the read-ahead fell by 0.23 s at the most
// (tapebench: 4 tracks, a take, two voices at +2 octaves, the web page). Not a power of two: after 27 hours of playing
// without opening the tape again, v wraps and a second or so of what plays is wrong
#define RING (21 * CHUNK)
#define FRAMES 32                       // a block; the tape's place, a loop's points: always a multiple of it
#define SECTOR 256                      // samples
#define FADE 128                        // samples: 2.9 ms
#define RAMP (1.0f * FRAMES / FADE)     // a gain's way in one block
#define CUED (4 * CHUNK)                // read before it plays: 0.37 s
#define REFILL (120 * TAPE_RATE / 1000 / FRAMES * FRAMES)   // a change while it plays is heard after this
#define SPARE (TAPE_RATE / 5)           // a card that fails stops the tape when only this much is in hand
#define DELAY_MAX CHUNK                 // the input's
#define AHEAD (RING - 2 * CHUNK)        // read-ahead at most: the sound of DELAY_MAX ago stays for Add
// What every block runs is in IRAM, for size (it is nearly full): from flash a block took 30 us, but
// at times 250 to 300 (2.4 KB to fetch again once others had pushed them out of the cache).
// COLD: a take's or segment's start and end, and what only a standing tape does
#define HOT IRAM_ATTR __attribute__((optimize("Os")))
#define COLD __attribute__((noinline))
#define UP(x) (((x) + CHUNK - 1) / CHUNK * CHUNK)
#define SAVE_AFTER pdMS_TO_TICKS(1500)  // the mixer's and the loop's changes are written when no more come
// Writing TAPE.JSN anew holds the card up for 0.17 s now and then, longer than the sample voices have in hand. While the
// tape runs and they play it waits until they have been quiet for QUIET, SAVE_LATEST at most: a power cut costs that much
#define QUIET pdMS_TO_TICKS(500)
#ifndef SAVE_LATEST
#define SAVE_LATEST pdMS_TO_TICKS(60000)
#endif
#define LATER_ROOM (120 * TAPE_RATE)    // (with less room in the pool it is saved: only then can what is free be used again)
#define SAVE_TRIES 5

// ---- which place on the tape a v has

typedef struct { bool on; uint32_t in, out, fade; } loop_t;        // fade: samples, a multiple of FRAMES; 0 with the loop off
// (not memcmp: what is in the bytes between on and in is up to the compiler)
static inline bool same_loop(const loop_t *a, const loop_t *b) { return a->on == b->on && a->in == b->in && a->out == b->out && a->fade == b->fade; }
// now holds from v == from on. jump: the place goes to its start then (the tape's next part: from is the end of was's pass)
typedef struct { loop_t was, now; uint32_t from; bool jump; } loops_t;
typedef struct { uint32_t v, place; } cursor_t;

static loops_t loop_sets[2];            // the deck's task writes the one not in use
static atomic_int loop_set;
static inline const loops_t *loops(void) { return &loop_sets[atomic_load(&loop_set)]; }
static inline bool past(uint32_t v, uint32_t from) { return (int32_t)(v - from) >= 0; }

// goes on by n samples at the most, to the next jump (or the tape's end: then 0). Returns how many
static HOT __attribute__((noinline)) uint32_t go(const loops_t *l, cursor_t *c, uint32_t n)
{
    const bool now = past(c->v, l->from);
    const loop_t *x = now ? &l->now : &l->was;
    const bool in = x->on && c->place < x->out;
    if (!now && n > l->from - c->v) n = l->from - c->v;
    const uint32_t left = (in ? x->out : TAPE_LEN) - c->place;
    if (n > left) n = left;
    c->v += n;
    c->place += n;
    if (in && c->place == x->out) c->place = x->in;
    // it was in a loop, and the new one ends before this place: to its start (else it would run on to the tape's end)
    if (!now && c->v == l->from && (l->jump || (in && l->now.on && c->place >= l->now.out))) c->place = l->now.in;
    return n;
}
static cursor_t ahead(cursor_t c, uint32_t n)
{
    const loops_t *l = loops();
    for (uint32_t d; n > 0 && (d = go(l, &c, n)) > 0;) n -= d;
    return c;
}

// ---- the tracks

// The sample of v is at ring[v % RING], there for from <= v < head
typedef struct
{
    int16_t *ring;
    atomic_uint from, head;
    float gl, gr;                       // the audio task's: the gains now
    atomic_uint want_l, want_r;         // floats: the pan (muted: 0), and the level
    atomic_uint level;
    float send[TAPE_SENDS];             // the audio task's: the sends now
    atomic_uint want_send[TAPE_SENDS];
    float moved_level;                  // the audio task's: the level as the CV Matrix moves it
    bool moved;
    // the reader's: head's place; the sample before it, what would go on from it, and the cut dying away
    uint32_t place, next;
    int last, step, left;
} track_t;
static track_t trk[DECK_TRACKS];
// a bit for tracks 1+2, one for 3+4: a stereo pair, left and right (the tape's `stereo`). The first one's mixer is both's
static atomic_int pairs;
static inline bool paired(int k) { return atomic_load_explicit(&pairs, memory_order_relaxed) >> (k >> 1) & 1; }
static inline int first_of(int k) { return paired(k) ? k & ~1 : k; }
#define NEXT_ANY (UINT32_MAX - 1)       // nothing before it
#define NEXT_CUT (UINT32_MAX - 2)       // a cut whatever comes

// ---- the loop's crossfade: its last samples fade out while what lies before its start fades in, so that the jump goes
// on without a seam and the first beat keeps its attack. The tracks' memory holds the tape as it is (Add records
// that): the fade is made as it plays, from a copy of what lies before the start, for each of loop_sets one

#define FADE_MAX 4416                   // 100 ms
static int16_t *fade_buf;               // [2][DECK_TRACKS][FADE_MAX]
// what goes on from it, as track_t's. on: the track has sound all through it. Else it does not fade (into silence, it would be
// a gap: a loop from the tape's start, or from where the first take begins)
static struct { uint32_t next; int last; bool on; } fade_end[2][DECK_TRACKS];
static atomic_int fade_want;            // the setting
static inline int16_t *fade_of(const loops_t *l, int k) { return fade_buf + ((l - loop_sets) * DECK_TRACKS + k) * FADE_MAX; }

// the gains at sample i of the fade: a straight line over each FRAMES, close to a sine and a cosine
static inline float rise(float x) { return x * (1.5708f - 0.5708f * x * x); }
static inline void fade_gains(uint32_t i, uint32_t len, float *in, float *out)
{
    const float a = (float)(i / FRAMES * FRAMES) / len, b = a + (float)FRAMES / len, x = (float)(i % FRAMES) / FRAMES;
    *in = rise(a) + (rise(b) - rise(a)) * x;
    *out = rise(1.0f - a) + (rise(1.0f - b) - rise(1.0f - a)) * x;
}

// ---- the take: one stream into memory and on to the pool, in segments of one place on the tape each (a loop's
// jump starts a new one). Both counted in samples; a segment starts at a multiple of CHUNK, in the pool too

#define SEGS 16
typedef struct { uint32_t at, start, len; int track; bool pair; } seg_t;       // on the tape; in the stream. len once closed
static seg_t seg[SEGS];
static atomic_uint seg_opened, seg_closed;      // the audio task's counts
static atomic_uint seg_done;                    // the deck's: on the tape's list
static int16_t *take_ring;
static int16_t *right_ring;                     // a pair's right side, at the same places; there while the tape has a pair
static atomic_uint take_head, take_tail;        // the audio task's, the deck's
static uint32_t take_base, take_end;            // the pool's place is base + the stream's; its end. Set while !room
static uint32_t take_right;                     // a right side's place is so much further on
static bool left_done;                          // the deck's: the chunk at take_tail is on the card, its right side not yet
static atomic_int room;                         // a take can start
static atomic_int rec_on;                       // the audio task's: a take is under way
static struct                                   // the audio task's
{
    bool ending, add, pair;
    int track;
    deck_src_t src;
    uint32_t skip;                      // samples of the input to leave out
    uint32_t stop;                      // ending: at this v
    cursor_t c;                         // where the next sample goes
} rec;

static atomic_int is_open, want_play, want_rec;     // want_play 2: with the next beat, 3: the next trigger, 4: after the count-in; want_rec 2: from that on
static atomic_int count_in, count_left;             // beats: the setting; still to come (each with a click), then it starts
static atomic_int click_left;                       // samples
static atomic_int hold, held;           // the deck's task has the tracks and the place to itself once held
static atomic_uint now_v, now_place;
static atomic_int rec_track, rec_src, rec_add, on_beat, on_trigger, input_delay;
static atomic_int moving;
static atomic_int runs_low;              // the deck's: less of the tracks in hand, or more of the take, than there should be
static float deck_gain;                 // the audio task's
static atomic_uint n_dry, n_cut, least, n_fault, slow_read, slow_write, long_writes;

static tape_t *tape;                    // the deck's task's; its list changes only with list_m
static bool broken;                     // the pool could not be opened again
// The pool's waveform: the highest level of each PEAK samples, 1 to 255; 0: not read yet. It comes from what the
// deck writes and reads anyway; the rest is read while the tape stands. Nothing of it is on the card
#define PEAK 1024                       // (CHUNK is a multiple)
static uint8_t *pool_level;             // NULL: no memory for it
static uint32_t level_from;             // the clip looked at next for some that are missing
static bool level_whole;                // none are
static atomic_uint level_n;             // counts the changes
static volatile bool dirty;     // not on the card yet: a change of the mixer or the loop, takes
static bool takes_dirty;        // takes, edits, undo or redo among them
static TickType_t dirty_at, dirty_from, busy_at;        // the last change, the first; a sample voice played
static int save_fails;
static void changed(void)
{
    dirty_at = xTaskGetTickCount();
    if (!dirty) dirty_from = dirty_at;
    dirty = true;
    save_fails = 0;
}
static bool voices_play(void)
{
    const TickType_t now = xTaskGetTickCount();
    if (audioVoicesRead()) busy_at = now;
    return now - busy_at < QUIET;
}
static SemaphoreHandle_t list_m;
static TaskHandle_t task;
static QueueHandle_t requests;
static int16_t *io_buf;                 // a chunk and a sector more
#define RIGHT_MOST (10 * 60 * TAPE_RATE / CHUNK * CHUNK)    // take_right at the most
static atomic_int last_err;
static atomic_uint pool_left;
static atomic_int undo_n, redo_n, clips_n;
static atomic_int mix_percent = -1, mix_stop, copy_percent = -1, copy_stop;
static atomic_uint part_next, part_prev;        // the audio task's counts: triggers of the CV Matrix
static uint32_t part_seen;                      // next - prev that has been asked for
static char mixed_name[16];
static atomic_int mixed_track, mixed_cut;
static atomic_uint held_n;              // samples lifted or copied
static atomic_int held_all;
// the level of what Rec records: measured while meter_left counts the blocks down
#define METER_BLOCKS (TAPE_RATE / FRAMES)
static atomic_int meter_left, meter_seen;
static volatile float meter_peak;
static tape_track_t mix_shown[DECK_TRACKS];
static char open_name[TAPE_NAME_MAX + 1];

typedef struct
{
    enum { RQ_OPEN, RQ_MAKE, RQ_CLOSE, RQ_SEEK, RQ_UNDO, RQ_REDO, RQ_MIXER, RQ_SENDS, RQ_LOOP, RQ_ONSET, RQ_PART, RQ_MIXDOWN, RQ_DELETE, RQ_RENAME, RQ_COPY, RQ_EDIT, RQ_STEREO } what;
    uint32_t pos;
    loop_t loop;
    int track;
    deck_edit_t edit;
    deck_part_t part;
    tape_track_t mix;
    char name[TAPE_NAME_MAX + 1];
} request_t;

static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline float unbits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline float toward(float g, float want, float by) { return g < want - by ? g + by : g > want + by ? g - by : want; }
// The audio task's reading of what it alone writes, or of a value on its own: no order to keep. (A plain atomic_load
// waits for memory twice, and 12 bytes of code)
#define MINE(x) atomic_load_explicit(x, memory_order_relaxed)
static inline void count(atomic_uint *n) { atomic_store_explicit(n, MINE(n) + 1, memory_order_relaxed); }

// ---- the audio task

HOT int deck_wants(void)
{
    if (!atomic_load_explicit(&is_open, memory_order_acquire)) return 0;
    return (MINE(&rec_on) ? 1 << rec.src : 0) |
           (atomic_load_explicit(&want_rec, memory_order_acquire) || MINE(&meter_left) ? 1 << MINE(&rec_src) : 0);
}
bool deck_moving(void) { return atomic_load(&moving); }
bool deck_runs_low(void) { return atomic_load(&runs_low) && atomic_load(&moving); }

static inline int clip16(int x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : x; }
static inline int to16(float x)
{
    x *= 32768.0f;
    return x >= 32767.0f ? 32767 : x <= -32768.0f ? -32768 : (int)(x < 0.0f ? x - 0.5f : x + 0.5f);
}

static COLD void close_seg(void)
{
    const uint32_t n = MINE(&seg_opened);
    if (MINE(&seg_closed) == n) return;
    seg_t *s = &seg[(n - 1) % SEGS];
    const uint32_t h = MINE(&take_head);
    s->len = h - s->start;
    atomic_store_explicit(&seg_closed, n, memory_order_release);
    atomic_store_explicit(&take_head, UP(h), memory_order_release);     // (what is between is never played)
    xTaskNotifyGive(task);
}

static COLD void rec_over(void)
{
    close_seg();
    atomic_store_explicit(&rec_on, false, memory_order_release);
}

static COLD void open_seg(uint32_t place, uint32_t h)
{
    const uint32_t k = MINE(&seg_opened);
    seg[k % SEGS] = (seg_t){.at = place, .start = h, .track = rec.track, .pair = rec.pair};
    atomic_store_explicit(&seg_opened, k + 1, memory_order_release);
}

static COLD void rec_start(cursor_t at)
{
    rec.track = first_of(atomic_load(&rec_track));
    rec.pair = paired(rec.track) && right_ring;
    rec.src = (deck_src_t)atomic_load(&rec_src);
    rec.add = atomic_load(&rec_add);
    rec.skip = rec.src == DECK_SRC_INPUT ? atomic_load(&input_delay) : 0;
    rec.c = at;
    rec.ending = false;
    atomic_store_explicit(&rec_on, true, memory_order_release);
}

static COLD void rec_cut(bool counts, uint32_t v)
{
    if (counts) count(&n_cut);
    atomic_store(&want_rec, false);
    rec.ending = true;
    rec.stop = v;
}

// n frames of the source from frame i on into both sides of the take, at h
static HOT __attribute__((noinline)) void push_pair(const float *v, const int32_t *in, uint32_t i, uint32_t n, uint32_t h, uint32_t at)
{
    for (int side = 0; side < 2; side++)
    {
        int16_t *const out = side ? right_ring : take_ring;
        const int16_t *const had = trk[rec.track + side].ring;
        const float *f = v ? v + 2 * i + side : NULL;
        const int32_t *x = !v && in && rec.src == DECK_SRC_INPUT ? in + 2 * i + side : NULL;
        for (uint32_t j = 0; j < n; j++)
        {
            int s = f ? to16(f[2 * j]) : x ? x[2 * j] >> 16 : 0;
            if (rec.add) s = clip16(s + had[(at + j) % RING]);
            out[(h + j) % RING] = s;
        }
    }
}

// a block of the source behind the take
static HOT void rec_push(const float *sum, const int32_t *in, float *const voice[2])
{
    const float *v = rec.src == DECK_SRC_MIX ? sum : rec.src == DECK_SRC_INPUT ? NULL : voice[rec.src - DECK_SRC_VOICE1];
    const loops_t *l = loops();
    uint32_t i = rec.skip < FRAMES ? rec.skip : FRAMES;
    rec.skip -= i;
    while (i < FRAMES && !(rec.ending && past(rec.c.v, rec.stop)))
    {
        const cursor_t c = rec.c;
        uint32_t n = FRAMES - i;
        if (rec.ending && n > rec.stop - c.v) n = rec.stop - c.v;
        n = go(l, &rec.c, n);
        if (n == 0)                     // the tape's end
        {
            rec.ending = true;
            rec.stop = c.v;
            break;
        }
        const uint32_t h = MINE(&take_head);
        const track_t *t = &trk[rec.track];
        const bool open = MINE(&seg_opened) != MINE(&seg_closed);
        const bool full = h + n > take_end || h + n + CHUNK - atomic_load_explicit(&take_tail, memory_order_acquire) > RING ||
                          (!open && MINE(&seg_opened) - atomic_load_explicit(&seg_done, memory_order_acquire) >= SEGS);
        // (added to a sound that is not there it would take that from the tape)
        bool lost = false;
        for (int k = 0; rec.add && k <= rec.pair; k++)
            lost = lost || !past(c.v, MINE(&t[k].from)) || !past(atomic_load_explicit(&t[k].head, memory_order_acquire), c.v + n);
        if (full || lost)               // what there is of it is kept
        {
            rec_cut(h + n <= take_end, c.v);
            break;
        }
        if (!open) open_seg(c.place, h);
        int16_t *out = take_ring;
        if (rec.pair) push_pair(v, in, i, n, h, c.v), i += n;
        else for (uint32_t j = 0; j < n; j++, i++)
        {
            int s = 0;
            if (v) s = to16((v[2 * i] + v[2 * i + 1]) * 0.5f);
            else if (rec.src == DECK_SRC_INPUT && in) s = ((in[2 * i] >> 16) + (in[2 * i + 1] >> 16)) / 2;
            if (rec.add) s = clip16(s + t->ring[(c.v + j) % RING]);
            out[(h + j) % RING] = s;
        }
        atomic_store_explicit(&take_head, h + n, memory_order_release);
        if (rec.c.place != c.place + n) close_seg();    // it jumped
    }
    if (rec.ending && past(rec.c.v, rec.stop)) rec_over();
}

static HOT void rec_block(const float *sum, const int32_t *in, float *const voice[2], bool rolling, cursor_t at)
{
    const bool want = rolling && atomic_load_explicit(&want_rec, memory_order_acquire) == 1;
    if (!MINE(&rec_on))
    {
        if (!want || !atomic_load_explicit(&room, memory_order_acquire)) return;
        rec_start(at);
    }
    else if (!want && !rec.ending)      // punched out here; the input has some more to come
    {
        rec.ending = true;
        rec.stop = at.v;
    }
    rec_push(sum, in, voice);
}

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

// the same into a mono sum: g the middle of left and right
static IRAM_ATTR __attribute__((noinline)) void mix_mono(float *sum, const int16_t *s, float g0, float g1)
{
    const float sc = 1.0f / 32768.0f, dg = (g1 - g0) * (sc / FRAMES);
    float g = g0 * sc;
    for (int i = 0; i < FRAMES; i++)
    {
        g += dg;
        sum[i] += s[i] * g;
    }
}

// what goes into the delay, the reverb and (mono) the chorus in the next block (deck_send)
static float send_buf[TAPE_SENDS + 1][2 * FRAMES];           // (the last: for a send that is not used, not read)
static bool send_there[TAPE_SENDS];
HOT const float *deck_send(int which) { return send_there[which] ? send_buf[which] : NULL; }

// a track into the sum and its sends: its gains in this block (l0, r0 to t->gl, t->gr), for a send times its own.
// Into the sum and all its sends in one go: two or more used, that is a third cheaper than one after the other
static IRAM_ATTR __attribute__((noinline)) void mix_all(float *sum, const int16_t *s, const float *l, const float *r, const float (*q)[2], float *const *to)
{
    const float sc = 1.0f / 32768.0f, per = 1.0f / FRAMES;
    const float dgl = (l[1] - l[0]) * (sc * per), dgr = (r[1] - r[0]) * (sc * per);
    const float d0 = (q[0][1] - q[0][0]) * per, d1 = (q[1][1] - q[1][0]) * per, d2 = (q[2][1] - q[2][0]) * (0.5f * per);
    float gl = l[0] * sc, gr = r[0] * sc, a = q[0][0], b = q[1][0], c = 0.5f * q[2][0];
    float *restrict o = sum, *restrict x = to[0], *restrict y = to[1], *restrict z = to[2];
    for (int i = 0; i < FRAMES; i++)
    {
        gl += dgl, gr += dgr, a += d0, b += d1, c += d2;
        const float v = s[i], u = v * gl, w = v * gr;
        o[2 * i] += u;
        o[2 * i + 1] += w;
        x[2 * i] += u * a;
        x[2 * i + 1] += w * a;
        y[2 * i] += u * b;
        y[2 * i + 1] += w * b;
        z[i] += (u + w) * c;
    }
}

static HOT __attribute__((noinline)) void play_track(track_t *t, float *sum, const int16_t *s, float l0, float r0)
{
    float q[TAPE_SENDS][2], *to[TAPE_SENDS];
    int used = 0;
    for (int j = 0; j < TAPE_SENDS; j++)
    {
        q[j][0] = t->send[j];
        t->send[j] = q[j][1] = toward(q[j][0], unbits(MINE(&t->want_send[j])), RAMP);
        const bool on = q[j][0] != 0.0f || q[j][1] != 0.0f;
        to[j] = send_buf[on ? j : TAPE_SENDS];
        if (!on) continue;
        used++;
        if (!send_there[j]) memset(send_buf[j], 0, sizeof(send_buf[j]));
        send_there[j] = true;
    }
    if (used > 1)
    {
        const float l[2] = {l0, t->gl}, r[2] = {r0, t->gr};
        mix_all(sum, s, l, r, q, to);
        return;
    }
    mix_track(sum, s, l0, r0, t->gl, t->gr);
    for (int j = 0; used && j < TAPE_SENDS; j++)
    {
        const float was = q[j][0], now = q[j][1];
        if (to[j] != send_buf[j]) continue;
        if (j == TAPE_SEND_CHORUS) mix_mono(to[j], s, 0.5f * (l0 + r0) * was, 0.5f * (t->gl + t->gr) * now);
        else mix_track(to[j], s, l0 * was, r0 * was, t->gl * now, t->gr * now);
    }
}

static COLD void stands(bool holding)
{
    for (int k = 0; k < DECK_TRACKS; k++) trk[k].gl = trk[k].gr = 0.0f;
    const bool busy = MINE(&rec_on);
    if (MINE(&moving) != busy) atomic_store(&moving, busy);
    if (holding && !busy) atomic_store_explicit(&held, true, memory_order_release);
}

// (in flash: only a loop's last blocks run it)
static COLD void loop_fade(float *sum, const loops_t *l, cursor_t at)
{
    if (!past(at.v, l->from)) return;
    const uint32_t i = at.place + l->now.fade - l->now.out;
    float g[FRAMES], h[FRAMES];
    for (int j = 0; j < FRAMES; j++) fade_gains(i + j, l->now.fade, &g[j], &h[j]);
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        const track_t *t = &trk[k];
        if ((t->gl == 0.0f && t->gr == 0.0f) || !fade_end[l - loop_sets][k].on) continue;
        const int16_t *s = &t->ring[at.v % RING], *p = fade_of(l, k) + i;
        for (int j = 0; j < FRAMES; j++)
        {
            const float x = (p[j] * g[j] + s[j] * (h[j] - 1.0f)) * (1.0f / 32768.0f);       // (s is in the sum already)
            sum[2 * j] += x * t->gl;
            sum[2 * j + 1] += x * t->gr;
            for (int q = 0; q < TAPE_SENDS; q++)
                if (q == TAPE_SEND_CHORUS && send_there[q]) send_buf[q][j] += x * 0.5f * (t->gl + t->gr) * t->send[q];
                else if (send_there[q])
                {
                    send_buf[q][2 * j] += x * t->gl * t->send[q];
                    send_buf[q][2 * j + 1] += x * t->gr * t->send[q];
                }
        }
    }
}

// the count-in's: a bar's first beat higher
#define CLICK (TAPE_RATE / 40 / FRAMES * FRAMES)
static COLD void click(float *sum)
{
    const int left = MINE(&click_left);
    const float w = 6.2832f / TAPE_RATE * (MINE(&count_left) % 4 == 3 ? 1760.0f : 1175.0f);
    for (int i = 0; i < FRAMES; i++)
    {
        const float env = (float)(left - i) / CLICK, x = 0.4f * env * env * sinf(w * (CLICK - left + i));
        sum[2 * i] += x;
        sum[2 * i + 1] += x;
    }
    atomic_store_explicit(&click_left, left - FRAMES, memory_order_relaxed);
}

// something it can wait for begins in this block: want_play then
static COLD int begins(int want, int what)
{
    const int src = MINE(&rec_src), by = src == DECK_SRC_VOICE1 ? DECK_AT_TRIG1 : src == DECK_SRC_VOICE2 ? DECK_AT_TRIG2 : DECK_AT_TRIG1 | DECK_AT_TRIG2;
    if ((want == 2 && (what & DECK_AT_BEAT)) || (want == 3 && (what & by))) atomic_store(&want_play, want = 1);
    if (want == 4 && (what & DECK_AT_BEAT))
    {
        const int left = MINE(&count_left);
        if (left == 0) atomic_store(&want_play, want = 1);
        else
        {
            atomic_store_explicit(&count_left, left - 1, memory_order_relaxed);
            atomic_store_explicit(&click_left, CLICK, memory_order_relaxed);
        }
    }
    if (want == 1 && (what & by) && MINE(&want_rec) == 2) atomic_store_explicit(&want_rec, 1, memory_order_release);
    return want;
}

// the highest level of what Rec records (or would) in this block; of Input, the louder of its two jacks: one that is too loud shows
static HOT __attribute__((noinline)) void meter(const float *sum, const int32_t *in, float *const voice[2])
{
    atomic_store_explicit(&meter_left, MINE(&meter_left) - 1, memory_order_relaxed);
    const int src = MINE(&rec_on) ? (int)rec.src : MINE(&rec_src);
    const float *v = src == DECK_SRC_MIX ? sum : src == DECK_SRC_INPUT ? NULL : voice[src - DECK_SRC_VOICE1];
    const bool pair = paired(MINE(&rec_track));
    float most = MINE(&meter_seen) ? 0.0f : meter_peak;
    for (int i = 0; i < 2 * FRAMES && (v || in); i += 2)
    {
        float a, b;
        if (v && pair) a = v[i], b = v[i + 1];
        else if (v) a = b = 0.5f * (v[i] + v[i + 1]);
        else a = (in[i] >> 16) * (1.0f / 32767.0f), b = (in[i + 1] >> 16) * (1.0f / 32767.0f);
        a = fabsf(a);
        b = fabsf(b);
        if (a > most) most = a;
        if (b > most) most = b;
    }
    meter_peak = most;
    atomic_store_explicit(&meter_seen, false, memory_order_relaxed);
}

HOT void deck_block(float *sum, const int32_t *in, float *const voice[2], int n, int what)
{
    for (int j = 0; j < TAPE_SENDS; j++) send_there[j] = false;
    if (!atomic_load_explicit(&is_open, memory_order_acquire) || n != 2 * FRAMES) return;
    if (MINE(&meter_left) > 0) meter(sum, in, voice);
    const bool holding = atomic_load_explicit(&hold, memory_order_acquire);
    if (MINE(&held))
    {
        if (holding) return;
        atomic_store(&held, false);
    }
    const cursor_t at = {MINE(&now_v), MINE(&now_place)};
    int want = MINE(&want_play);
    if (what && !holding) want = begins(want, what);
    if (MINE(&click_left) > 0) click(sum);
    const bool end = at.place + FRAMES > TAPE_LEN;
    if (want == 1 && end && !holding)
    {
        atomic_store(&want_play, want = 0);
        atomic_store(&want_rec, false);
    }
    const bool rolling = want == 1 && !holding && !end;

    rec_block(sum, in, voice, rolling, at);
    const float was = deck_gain;
    deck_gain = toward(was, rolling ? 1.0f : 0.0f, RAMP);
    if (was == 0.0f && !rolling)        // it stands
    {
        stands(holding);
        return;
    }
    if (!MINE(&moving)) atomic_store(&moving, true);
    if (end) return;                    // (the sound's last 3 ms: there is no more)

    for (int k = 0; k < DECK_TRACKS; k++)
    {
        track_t *t = &trk[k];
        const uint32_t head = atomic_load_explicit(&t->head, memory_order_acquire);
        if (!past(at.v, MINE(&t->from)) || !past(head, at.v + FRAMES))
        {
            count(&n_dry);
            t->gl = t->gr = 0.0f;
            continue;
        }
        if (rolling && head - at.v < MINE(&least)) atomic_store_explicit(&least, head - at.v, memory_order_relaxed);
        // (what is replaced is not heard)
        const float on = !rolling || (MINE(&rec_on) && !rec.ending && !rec.add && (rec.track == k || (rec.pair && rec.track + 1 == k))) ? 0.0f : t->moved ? t->moved_level : unbits(MINE(&t->level));
        const float l0 = t->gl, r0 = t->gr;
        t->gl = toward(l0, on * unbits(MINE(&t->want_l)), RAMP);
        t->gr = toward(r0, on * unbits(MINE(&t->want_r)), RAMP);
        if (l0 == 0.0f && r0 == 0.0f && t->gl == 0.0f && t->gr == 0.0f) continue;
        play_track(t, sum, &t->ring[at.v % RING], l0, r0);
    }
    const loops_t *l = loops();
    if (l->now.fade && at.place < l->now.out && at.place + l->now.fade >= l->now.out) loop_fade(sum, l, at);
    cursor_t to = at;
    go(l, &to, FRAMES);
    atomic_store(&now_place, to.place);
    atomic_store_explicit(&now_v, to.v, memory_order_release);
}

// ---- the deck's task: the card

static cursor_t here(void)              // (a block can come between the two)
{
    cursor_t c;
    do {
        c.v = atomic_load_explicit(&now_v, memory_order_acquire);
        c.place = atomic_load_explicit(&now_place, memory_order_acquire);
    } while (c.v != atomic_load(&now_v));
    return c;
}

static bool take_waits(void) { return atomic_load(&rec_on) || atomic_load(&seg_opened) != atomic_load(&seg_done); }

static void set_err(tape_err_t e) { atomic_store(&last_err, e); }

static void show(void)
{
    uint32_t from = 0, max = 0;
    const bool ok = tape && tape_take_room(tape, &from, &max) == TAPE_OK;
    atomic_store(&undo_n, tape ? tape->now : 0);
    atomic_store(&redo_n, tape ? tape->last - tape->now : 0);
    atomic_store(&clips_n, tape ? tape->list[tape->now].n : 0);
    atomic_store(&held_n, tape ? tape->held_len : 0);
    atomic_store(&held_all, tape && tape->held_all);
    if (take_waits()) return;           // (it goes on behind what the last one got)
    atomic_store(&pool_left, ok ? max : 0);
    atomic_store(&room, false);         // (first: the audio task may start one at any time)
    if (atomic_load(&rec_on)) return;
    const uint32_t h = atomic_load(&take_head);         // (a multiple of CHUNK between takes)
    take_base = from - h;
    // (a tape with a pair: a take's right side goes into the second half of what is free)
    take_right = atomic_load(&pairs) ? max / 2 / CHUNK * CHUNK : 0;
    if (take_right > RIGHT_MOST) take_right = RIGHT_MOST;
    if (atomic_load(&pairs)) max = take_right;
    if (ok) atomic_store(&pool_left, max);
    take_end = h + (ok ? max : 0);
    atomic_store_explicit(&room, ok, memory_order_release);
}

static void gains(int k)
{
    const tape_track_t *m = &tape->track[first_of(k)];
    const float g = m->mute ? 0.0f : 1.0f;
    const bool left = !paired(k) || !(k & 1), right = !paired(k) || (k & 1);      // (of a pair: this side only; the pan is its balance)
    atomic_store(&trk[k].level, bits(m->level));
    atomic_store(&trk[k].want_l, bits(!left ? 0.0f : m->pan > 0.0f ? g * (1.0f - m->pan) : g));
    atomic_store(&trk[k].want_r, bits(!right ? 0.0f : m->pan < 0.0f ? g * (1.0f + m->pan) : g));
    for (int j = 0; j < TAPE_SENDS; j++) atomic_store(&trk[k].want_send[j], bits(m->send[j]));
    mix_shown[k] = *m;
}

// the levels of the PEAKs that lie in n samples of the pool from `from` on
static void see(uint32_t from, uint32_t n, const int16_t *x)
{
    if (!pool_level) return;
    bool new = false;
    for (uint32_t p = (from + PEAK - 1) / PEAK; (p + 1) * PEAK <= from + n; p++)
    {
        const int16_t *s = x + (p * PEAK - from);
        int most = 0;
        for (int i = 0; i < PEAK; i++)
        {
            const int a = s[i] < 0 ? -s[i] : s[i];
            if (a > most) most = a;
        }
        const uint8_t v = most < 128 ? 1 : most > 32767 ? 255 : most >> 7;
        new = new || pool_level[p] != v;
        pool_level[p] = v;
    }
    if (new) atomic_store(&level_n, atomic_load(&level_n) + 1);
}

// what a card read or write took, since t0
static void took(bool write, int64_t t0)
{
    const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
    atomic_uint *most = write ? &slow_write : &slow_read;
    if (us > atomic_load(most)) atomic_store(most, us);
    if (write && us > 50000) atomic_store(&long_writes, atomic_load(&long_writes) + 1);
}

// A read or write of the pool that failed. (One now and then is known from the voices' reading too, FR_DISK_ERR: the file opened
// again, it goes on. FatFS refuses it before that)
static void fault(const char *what, uint32_t at, FRESULT fr)
{
    atomic_store(&n_fault, atomic_load(&n_fault) + 1);
    ESP_LOGW(TAG, "%s the pool at %u: FatFS error %d", what, (unsigned)at, fr);
    broken = true;
    for (int tries = 0; broken && tries < 3; tries++) broken = !tape_reopen(tape);
}

// n samples of the pool, in one card read, not over its end
static bool pool_read(uint32_t from, uint32_t n, int16_t *out)
{
    // whole sectors in one go: FatFS makes three reads of one that starts and ends in between
    const uint32_t first = from / SECTOR * SECTOR, all = (from + n - first + SECTOR - 1) / SECTOR * SECTOR;
    for (int tries = 0;; tries++)
    {
        UINT br = 0;
        const int64_t t0 = esp_timer_get_time();
        FRESULT fr = f_lseek(&tape->pool, (FSIZE_t)first * 2);
        if (fr == FR_OK) fr = f_read(&tape->pool, io_buf, all * 2, &br);
        took(false, t0);
        if (fr == FR_OK && br >= (from + n - first) * 2) break;
        fault("Reading", from, fr);
        if (tries > 0 || broken) return false;
    }
    memcpy(out, io_buf + (from - first), n * 2);
    if (!level_whole) see(from, n, out);
    return true;
}

// a chunk with a PEAK that a clip shows and nobody has read. false: there is none, or the card failed
static bool see_more(void)
{
    if (!pool_level || level_whole) return false;
    const tape_list_t *l = &tape->list[tape->now];
    for (; level_from < l->n; level_from++)
    {
        const tape_clip_t *c = &l->clip[level_from];
        if (c->track >= DECK_TRACKS) continue;
        for (uint32_t p = c->from / PEAK; p <= (c->from + c->len - 1) / PEAK; p++)
        {
            if (pool_level[p]) continue;
            const uint32_t from = p * PEAK / CHUNK * CHUNK, n = tape->pool_len - from < CHUNK ? tape->pool_len - from : CHUNK;
            UINT br = 0;
            if (n < PEAK) break;
            if (f_lseek(&tape->pool, (FSIZE_t)from * 2) != FR_OK || f_read(&tape->pool, io_buf, n * 2, &br) != FR_OK || br != n * 2)
            {
                broken = !tape_reopen(tape);        // (FatFS refuses the pool after an error)
                level_whole = true;
                return false;
            }
            see(from, n, io_buf);
            return true;
        }
    }
    level_whole = true;
    return false;
}
static void see_again(void) { level_from = 0; level_whole = false; }     // the list is another

// what plays at a place, as tape_find; a take that is not on the list yet counts, as far as it is recorded.
// in_ring: it is still at that place of take_ring (RING more: of right_ring)
static uint32_t find(int k, uint32_t place, uint32_t max, uint32_t *from, int32_t *in_ring)
{
    *in_ring = -1;
    // (in this order: when a segment is closed the head goes on to the next chunk)
    const uint32_t opened = atomic_load_explicit(&seg_opened, memory_order_acquire), head = atomic_load_explicit(&take_head, memory_order_acquire);
    const uint32_t closed = atomic_load_explicit(&seg_closed, memory_order_acquire);
    for (uint32_t i = opened; i != atomic_load(&seg_done); i--)     // the newest first
    {
        const seg_t s = seg[(i - 1) % SEGS];
        const bool right = s.pair && s.track + 1 == k;
        if (s.track != k && !right) continue;
        const uint32_t len = past(closed, i) ? s.len : head - s.start;
        if (place < s.at)
        {
            if (len > 0 && max > s.at - place) max = s.at - place;
            continue;
        }
        const uint32_t off = place - s.at;
        if (off >= len) continue;
        if (max > len - off) max = len - off;
        const uint32_t x = s.start + off, tail = atomic_load(&take_tail);
        *from = take_base + x + (right ? take_right : 0);
        if (past(x, tail)) *in_ring = x % RING + (right ? RING : 0);
        else if (max > tail - x) max = tail - x;
        return max;
    }
    return tape_find(tape, k, place, max, from);
}

// n samples of what find found, to go on in t from what it had last
static bool fetch(track_t *t, uint32_t from, int32_t in_ring, uint32_t n, int16_t *out)
{
    if (from == TAPE_SILENCE) memset(out, 0, n * 2);
    else if (in_ring >= 0)
    {
        const int16_t *ring = in_ring >= (int32_t)RING ? right_ring : take_ring;
        for (uint32_t i = 0; i < n; i++) out[i] = ring[(in_ring + i) % RING];
    }
    else if (!pool_read(from, n, out)) return false;
    if (t->next != from && t->next != NEXT_ANY)
    {
        t->step = t->last - out[0];
        t->left = FADE;
    }
    for (uint32_t i = 0; t->left > 0 && i < n; i++, t->left--) out[i] = clip16(out[i] + t->step * t->left / FADE);
    t->last = out[n - 1];
    t->next = from == TAPE_SILENCE ? TAPE_SILENCE : from + n;
    return true;
}

// the next chunk of a track (up to a multiple of CHUNK)
static bool read_on(int k)
{
    track_t *t = &trk[k];
    const loops_t *l = loops();
    const uint32_t h = atomic_load(&t->head), end = h + CHUNK - h % CHUNK;
    cursor_t c = {h, t->place};
    bool ok = true;
    while (c.v != end)
    {
        const cursor_t at = c;
        uint32_t n = go(l, &c, end - c.v), from;
        if (n == 0) break;              // the tape's end
        int32_t in_ring;
        const uint32_t m = find(k, at.place, n, &from, &in_ring);
        if (m < n)
        {
            c = at;
            n = go(l, &c, m);
        }
        if (!fetch(t, from, in_ring, n, &t->ring[at.v % RING]))
        {
            c = at;
            ok = false;
            break;
        }
        if (l->now.fade && c.place != at.place + n && past(at.v, l->from) && fade_end[l - loop_sets][k].on)      // it jumped, faded into what lies before the start
        {
            t->last = fade_end[l - loop_sets][k].last;
            t->next = fade_end[l - loop_sets][k].next;
            t->left = 0;
        }
    }
    t->place = c.place;
    atomic_store_explicit(&t->head, c.v, memory_order_release);
    return ok;
}

static void start_at(int k, cursor_t c)
{
    track_t *t = &trk[k];
    atomic_store(&t->head, c.v);
    atomic_store(&t->from, c.v);
    t->place = c.place;
    t->next = NEXT_ANY;
    t->left = 0;
}

static bool cue(uint32_t place)         // while held
{
    const cursor_t c = {atomic_load(&now_v), place};
    atomic_store(&now_place, place);
    for (int k = 0; k < DECK_TRACKS; k++) start_at(k, c);
    for (int k = 0; k < DECK_TRACKS; k++)
        while (trk[k].place < TAPE_LEN && atomic_load(&trk[k].head) - c.v < CUED)
            if (!read_on(k)) return false;
    return true;
}

// what the tracks have before the loop's start. (If the card fails: no fade)
static void read_fade(const loops_t *l)
{
    const uint32_t len = l->now.fade;
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        track_t t = {.next = NEXT_ANY};
        int16_t *out = fade_of(l, k);
        bool whole = true;
        for (uint32_t i = 0, n; i < len; i += n)
        {
            uint32_t from = TAPE_SILENCE;
            int32_t in_ring = -1;
            if (l->now.in + i < len) n = len - l->now.in - i;           // (before the tape's start)
            else n = find(k, l->now.in + i - len, len - i < CHUNK ? len - i : CHUNK, &from, &in_ring);
            if (from != TAPE_SILENCE && !fetch(&t, from, in_ring, n, out + i)) from = TAPE_SILENCE;
            if (from == TAPE_SILENCE)
            {
                whole = false;
                break;
            }
        }
        fade_end[l - loop_sets][k].next = t.next;
        fade_end[l - loop_sets][k].last = t.last;
        fade_end[l - loop_sets][k].on = whole;
    }
}

static void set_loops(loops_t l)
{
    const int i = !atomic_load(&loop_set);
    loop_sets[i] = l;
    if (l.now.fade) read_fade(&loop_sets[i]);
    atomic_store_explicit(&loop_set, i, memory_order_release);
}

// What was read ahead is no longer right (undo, a new loop): from v on it is read again
static void read_again(uint32_t v)
{
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        track_t *t = &trk[k];
        if (past(v, atomic_load(&t->head)) || !past(v, atomic_load(&t->from) + 1)) continue;
        const cursor_t now = here();
        if (!past(v, now.v)) continue;
        t->last = t->ring[(v - 1) % RING];
        t->next = NEXT_CUT;
        t->left = 0;
        t->place = ahead(now, v - now.v).place;
        atomic_store(&t->head, v);
    }
}

// how far to read: with a loop so that a pass hears what was recorded in the one before
static uint32_t read_limit(void)
{
    const loops_t *l = loops();
    uint32_t lim = AHEAD;
    if (l->now.on && l->now.out - l->now.in - 2 * CHUNK < lim) lim = l->now.out - l->now.in - 2 * CHUNK;
    if (l->was.on && l->was.out - l->was.in - 2 * CHUNK < lim) lim = l->was.out - l->was.in - 2 * CHUNK;
    return lim;
}

// a chunk of the take; of a pair: its left side, and with the next call its right one (the tracks can read in between)
static bool write_on(void)
{
    const uint32_t t = atomic_load(&take_tail);
    UINT bw = 0;
    if (tape->last != tape->now)        // (the redo steps' recordings are overwritten)
    {
        uint32_t from, max;
        xSemaphoreTake(list_m, portMAX_DELAY);
        tape_take_begin(tape, &from, &max);
        xSemaphoreGive(list_m);
        atomic_store(&redo_n, 0);
    }
    bool pair = false;                  // the segment it is of
    for (uint32_t i = atomic_load(&seg_done), n = atomic_load_explicit(&seg_opened, memory_order_acquire); i != n; i++)
        if (past(t, seg[i % SEGS].start)) pair = seg[i % SEGS].pair;
    const bool right = pair && left_done;
    // what follows a segment in its last chunk is an older take: silence, for the waveform
    for (uint32_t i = atomic_load(&seg_done), n = atomic_load_explicit(&seg_closed, memory_order_acquire); i != n; i++)
    {
        const uint32_t end = seg[i % SEGS].start + seg[i % SEGS].len - t;
        if (end > 0 && end < CHUNK) memset(&(right ? right_ring : take_ring)[(t + end) % RING], 0, (CHUNK - end) * 2);
    }
    const int64_t t0 = esp_timer_get_time();
    const int16_t *x = &(right ? right_ring : take_ring)[t % RING];
    const uint32_t to = take_base + t + (right ? take_right : 0);
    FRESULT fr = f_lseek(&tape->pool, (FSIZE_t)to * 2);
    if (fr == FR_OK) fr = f_write(&tape->pool, x, CHUNK * 2, &bw);
    took(true, t0);
    if (fr != FR_OK || bw != CHUNK * 2)
    {
        fault("Writing", to, fr);
        return false;
    }
    see(to, CHUNK, x);
    left_done = pair && !right;
    if (left_done) return true;
    atomic_store_explicit(&take_tail, t + CHUNK, memory_order_release);
    return true;
}

// The oldest segment, that is all on the card, gets its place on the tape. false: the card failed, once more.
// Given up: with as much of it as is written
static bool seg_finish(bool give_up)
{
    const uint32_t i = atomic_load(&seg_done);
    const seg_t *s = &seg[i % SEGS];
    const uint32_t tail = atomic_load(&take_tail), written = past(tail, s->start) ? tail - s->start : 0;
    const uint32_t len = s->len < written ? s->len : written, at = s->at;
    tape_err_t err = TAPE_OK;
    const int64_t t0 = esp_timer_get_time();
    const bool later = !give_up && atomic_load(&moving) && voices_play();
    const FRESULT fr = later ? FR_OK : f_sync(&tape->pool);
    if (fr != FR_OK && !give_up)
    {
        fault("Closing a take in", take_base + s->start, fr);
        return false;
    }
    if (len > 0)
    {
        xSemaphoreTake(list_m, portMAX_DELAY);
        tape->later = later;
        const uint32_t from = take_base + s->start;
        err = s->pair ? tape_put_pair(tape, s->track, 0, s->at, from, from + take_right, len, NULL) : tape_take_end(tape, s->track, s->at, from, len);
        tape->later = false;
        xSemaphoreGive(list_m);
        if (err == TAPE_OK && later)
        {
            changed();
            takes_dirty = true;
        }
        else if (err == TAPE_OK) dirty = takes_dirty = false;
        else if (err == TAPE_NOT_SAVED) changed(), takes_dirty = true;
    }
    if (!later) took(true, t0);
    if (err != TAPE_OK) ESP_LOGE(TAG, "The take: %s", deck_err_name(err));
    set_err(err);
    show();                                         // (the counts, before it no longer counts as busy)
    atomic_store_explicit(&seg_done, i + 1, memory_order_release);
    if (!take_waits()) show();                      // (the pool's place for the next one)
    const loops_t l = *loops();
    if (l.now.fade && at < l.now.in && at + len + l.now.fade > l.now.in) set_loops(l);      // (it is in the fade)
    return true;
}

static void save_now(void)
{
    if (!tape || !dirty) return;
    const int64_t t0 = esp_timer_get_time();
    // (first what the takes recorded, then the list that plays it)
    const FRESULT fr = f_sync(&tape->pool);
    if (fr != FR_OK) fault("Saving the list of", 0, fr);
    const tape_err_t e = fr == FR_OK ? tape_save(tape) : TAPE_NOT_SAVED;
    took(true, t0);
    if (e != TAPE_OK) set_err(e);
    else if (atomic_load(&last_err) == TAPE_NOT_SAVED) set_err(TAPE_OK);     // (tried again: it is saved now; before dirty says so)
    if (e == TAPE_OK || ++save_fails >= SAVE_TRIES) dirty = takes_dirty = false;
    else dirty_at = xTaskGetTickCount();
    show();                             // (the pool's place for the next take can be another one)
}

static bool time_to_save(bool running)
{
    if (!dirty) return false;
    const TickType_t now = xTaskGetTickCount(), age = now - dirty_from;
    if (save_fails) return now - dirty_at >= SAVE_AFTER;
    if (!running) return takes_dirty || now - dirty_at >= SAVE_AFTER;
    if (!voices_play()) return now - dirty_at >= SAVE_AFTER;
    if (age >= SAVE_LATEST) return age >= SAVE_LATEST + 4 * SAVE_AFTER || !audioReadersShort(true);
    if (!takes_dirty || take_waits()) return false;
    uint32_t from, max;
    return tape_take_room(tape, &from, &max) != TAPE_OK || max < LATER_ROOM;
}

static void free_memory(void)
{
    for (int k = 0; k < DECK_TRACKS; k++) heap_caps_free(trk[k].ring), trk[k].ring = NULL;
    heap_caps_free(take_ring);
    heap_caps_free(right_ring);
    right_ring = NULL;
    atomic_store(&pairs, 0);
    heap_caps_free(io_buf);
    heap_caps_free(fade_buf);
    take_ring = io_buf = fade_buf = NULL;
    heap_caps_free(pool_level);         // (deck_columns: with list_m, and no tape by now)
    pool_level = NULL;
}

bool (*deck_make_room)(void);

static bool get_memory(void)
{
    bool ok = true;
    const size_t all = (DECK_TRACKS + 1) * RING * 2 + (CHUNK + SECTOR) * 2 + 4 * DECK_TRACKS * FADE_MAX + 150 * 1024;   // (its lists, too)
    if (deck_make_room && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < all) deck_make_room();
    for (int k = 0; k < DECK_TRACKS; k++) ok = (trk[k].ring = heap_caps_malloc(RING * 2, MALLOC_CAP_SPIRAM)) && ok;
    ok = (take_ring = heap_caps_malloc(RING * 2, MALLOC_CAP_SPIRAM)) && ok;
    ok = (io_buf = heap_caps_malloc((CHUNK + SECTOR) * 2, MALLOC_CAP_SPIRAM)) && ok;
    ok = (fade_buf = heap_caps_malloc(2 * DECK_TRACKS * FADE_MAX * 2, MALLOC_CAP_SPIRAM)) && ok;
    if (!ok) free_memory();
    return ok;
}

// the memory for a tape with these pairs, and they are in force. false: there is none, and all stays
static bool set_pairs(int which)
{
    if (which && !right_ring)
    {
        if (deck_make_room && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < RING * 2 + 32 * 1024) deck_make_room();
        right_ring = heap_caps_malloc(RING * 2, MALLOC_CAP_SPIRAM);
        if (!right_ring) return false;
    }
    atomic_store(&pairs, which);
    if (which) return true;
    heap_caps_free(right_ring);
    right_ring = NULL;
    return true;
}

static void shut(void)
{
    if (!tape) return;
    for (int i = 0; dirty && i < SAVE_TRIES; i++)
    {
        if (i) vTaskDelay(pdMS_TO_TICKS(50));
        save_now();
    }
    atomic_store(&want_play, false);
    atomic_store(&want_rec, false);
    atomic_store(&is_open, false);
    vTaskDelay(2);                      // (a block of the audio task that is under way)
    atomic_store(&held, false);
    atomic_store(&moving, false);
    atomic_store(&runs_low, false);
    xSemaphoreTake(list_m, portMAX_DELAY);
    tape_close(tape);
    tape = NULL;
    xSemaphoreGive(list_m);
    audioReadAhead(false);
    free_memory();
    show();
}

static tape_err_t open_it(const char *name, bool make)
{
    if (!get_memory()) return TAPE_MEMORY;
    tape_t *t;
    tape_err_t err = make ? tape_make(&t, name) : tape_open(&t, name);
    if (err == TAPE_OK && !set_pairs(t->stereo))
    {
        tape_close(t);
        err = TAPE_MEMORY;
    }
    if (err != TAPE_OK)
    {
        free_memory();
        return err;
    }
    xSemaphoreTake(list_m, portMAX_DELAY);
    tape = t;
    pool_level = heap_caps_calloc(t->pool_len / PEAK + 1, 1, MALLOC_CAP_SPIRAM);     // (up to 78 KB)
    xSemaphoreGive(list_m);
    see_again();
    strcpy(open_name, name);
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        gains(k);
        trk[k].gl = trk[k].gr = 0.0f;
    }
    deck_gain = 0.0f;
    broken = dirty = takes_dirty = left_done = false;
    save_fails = 0;
    busy_at = xTaskGetTickCount() - QUIET;
    set_err(TAPE_OK);
    atomic_store(&n_dry, 0);
    atomic_store(&n_cut, 0);
    atomic_store(&n_fault, 0);
    atomic_store(&slow_read, 0);
    atomic_store(&slow_write, 0);
    atomic_store(&long_writes, 0);
    atomic_store(&least, RING);
    atomic_store(&rec_on, false);
    atomic_store(&take_head, 0);
    atomic_store(&take_tail, 0);
    atomic_store(&seg_opened, 0);
    atomic_store(&seg_closed, 0);
    atomic_store(&seg_done, 0);
    atomic_store(&want_play, false);
    atomic_store(&want_rec, false);
    mixed_name[0] = '\0';
    atomic_store(&mixed_track, 0);
    part_seen = atomic_load(&part_next) - atomic_load(&part_prev);
    loop_t l = {t->loop, t->loop_in / FRAMES * FRAMES, t->loop_out / FRAMES * FRAMES, 0};
    if (l.out < l.in + DECK_LOOP_MIN) l.on = false;
    if (l.on) l.fade = atomic_load(&fade_want);
    set_loops((loops_t){l, l, 0});
    show();
    atomic_store(&hold, false);
    atomic_store(&held, false);
    atomic_store(&now_v, 0);
    audioReadAhead(true);               // (the voices more in hand: a card write can take long)
    const bool ok = cue(0);
    atomic_store_explicit(&is_open, true, memory_order_release);
    return ok ? TAPE_OK : TAPE_CARD;
}

// ---- mix down

static int next_number(void)
{
    EXT_RAM_BSS_ATTR static FILINFO info;
    FF_DIR dir;
    int next = 1;
    if (f_opendir(&dir, "/USR") != FR_OK) return next;
    while (f_readdir(&dir, &info) == FR_OK && info.fname[0])
    {
        if (strncasecmp(info.fname, "TAPE_", 5) != 0) continue;
        const int n = atoi(info.fname + 5);
        if (n >= next && n < 1000000) next = n + 1;
    }
    f_closedir(&dir);
    return next;
}

static bool heard(int k) { return !tape->track[first_of(k)].mute && tape->track[first_of(k)].level > 0.0f; }

// Where the mix goes: a sound (file), or the pool, from its place `from` on, in whole CHUNKs
// (right: a pair's right side there; 0: a mono track)
typedef struct { FIL *file; uint32_t from, right; int16_t *peaks; } mix_to_t;

static tape_err_t mix_chunk(uint32_t from, uint32_t done, uint32_t n, int16_t *b)
{
    UINT bw = 0;
    memset(b + n, 0, (CHUNK - n) * 2);
    for (int tries = 0;; tries++)
    {
        FRESULT fr = f_lseek(&tape->pool, (FSIZE_t)(from + done) * 2);
        if (fr == FR_OK) fr = f_write(&tape->pool, b, CHUNK * 2, &bw);
        if (fr == FR_OK && bw == CHUNK * 2) break;
        fault("Writing", from + done, fr);
        if (tries > 0 || broken) return TAPE_CARD;
    }
    see(from + done, CHUNK, b);
    return TAPE_OK;
}

static tape_err_t mix_write(const mix_to_t *o, uint32_t done, uint32_t n, int16_t *b)
{
    UINT bw = 0;
    if (!o->file)
    {
        const tape_err_t err = mix_chunk(o->from, done, n, b);
        return err == TAPE_OK && o->right ? mix_chunk(o->right, done, n, b + CHUNK) : err;
    }
    if (f_write(o->file, b, n * 4, &bw) != FR_OK) return TAPE_CARD;
    return bw == n * 4 ? TAPE_OK : TAPE_NO_ROOM;
}

// The tracks as they play from `from` on, without the loop; the mix is made in the take's memory. was: the loop as it was: its
// fade is in a sound's end. (On a track it is made as it plays, as before)
static tape_err_t mix(const mix_to_t *o, uint32_t from, uint32_t frames, loop_t was)
{
    set_loops((loops_t){{0}, {0}, atomic_load(&now_v)});
    cursor_t at = {UP(atomic_load(&now_v)), from};
    for (int k = 0; k < DECK_TRACKS; k++) start_at(k, at);
    int16_t *b = take_ring;
    const int faded = !atomic_load(&loop_set);
    const uint32_t fade = o->file ? was.fade : 0;
    float l[DECK_TRACKS], r[DECK_TRACKS];
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        const float level = unbits(atomic_load(&trk[k].level));
        l[k] = level * unbits(atomic_load(&trk[k].want_l));
        r[k] = level * unbits(atomic_load(&trk[k].want_r));
    }
    for (uint32_t done = 0; done < frames;)
    {
        while (audioReadersShort(false)) vTaskDelay(1);
        const uint32_t n = frames - done < CHUNK ? frames - done : CHUNK;
        for (int k = 0; k < DECK_TRACKS; k++)
            if (!past(atomic_load(&trk[k].head), at.v + n) && !read_on(k)) return TAPE_CARD;
        for (uint32_t i = 0; i < n; i++)
        {
            float x = 0.0f, y = 0.0f, fade_in = 0.0f, fade_out = 1.0f;
            const uint32_t i_fade = done + i + fade - frames;           // (before it: a very large number)
            if (i_fade < fade) fade_gains(i_fade, fade, &fade_in, &fade_out);
            for (int k = 0; k < DECK_TRACKS; k++)
            {
                float s = trk[k].ring[(at.v + i) % RING];
                if (i_fade < fade && fade_end[faded][k].on) s = s * fade_out + fade_of(&loop_sets[faded], k)[i_fade] * fade_in;
                x += s * l[k];
                y += s * r[k];
            }
            if (!o->file && !o->right) x = y = (x + y) * 0.5f;
            if (x > 32767.5f || x < -32768.5f || y > 32767.5f || y < -32768.5f) atomic_store(&mixed_cut, true);
            const int a = to16(x * (1.0f / 32768.0f)), c = to16(y * (1.0f / 32768.0f));
            if (!o->file)
            {
                b[i] = a;
                if (o->right) b[CHUNK + i] = c;
                continue;
            }
            b[2 * i] = a;
            b[2 * i + 1] = c;
            int16_t *p = &o->peaks[(done + i) / WAVE_BLOCK_FRAMES * 2];
            const int lo = a < c ? a : c, hi = a < c ? c : a;
            if ((done + i) % WAVE_BLOCK_FRAMES == 0) p[0] = lo, p[1] = hi;
            if (lo < p[0]) p[0] = lo;
            if (hi > p[1]) p[1] = hi;
        }
        const tape_err_t err = mix_write(o, done, n, b);
        if (err != TAPE_OK) return err;
        done += n;
        at.v += n;
        atomic_store(&mix_percent, (int)((uint64_t)done * 100 / frames));
        if (atomic_load(&mix_stop)) return TAPE_NOTHING;
        vTaskDelay(1);                  // (the tasks below it)
    }
    return TAPE_OK;
}

static tape_err_t mix_sound(uint32_t from, uint32_t frames, loop_t was)
{
    const uint32_t blocks = (frames + WAVE_BLOCK_FRAMES - 1) / WAVE_BLOCK_FRAMES;
    FIL *f = heap_caps_calloc(1, sizeof(FIL), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int16_t *peaks = heap_caps_malloc(blocks * 4, MALLOC_CAP_SPIRAM);
    if (!f || !peaks)
    {
        heap_caps_free(f);
        heap_caps_free(peaks);
        return TAPE_MEMORY;
    }
    tape_err_t err = TAPE_OK;
    f_mkdir("/USR");
    if (f_open(f, "/USR/TAPEMIX.TMP", FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) err = TAPE_CARD;
    else
    {
        err = mix(&(mix_to_t){.file = f, .peaks = peaks}, from, frames, was);
        if (close_file(f) != FR_OK && err == TAPE_OK) err = TAPE_CARD;
    }
    char name[24], path[48];
    if (err == TAPE_OK)
    {
        FRESULT fr = FR_EXIST;
        for (int n = next_number(), tries = 0; tries < 20 && fr == FR_EXIST; tries++, n++)
        {
            snprintf(name, sizeof(name), "TAPE_%04d", n);
            snprintf(path, sizeof(path), "/USR/%s.RAW", name);
            fr = f_rename("/USR/TAPEMIX.TMP", path);
        }
        if (fr != FR_OK) err = TAPE_CARD;
    }
    if (err == TAPE_OK)
    {
        cJSON *j = cJSON_CreateObject();
        char s[80];
        snprintf(s, sizeof(s), "%s.raw", name);
        cJSON_AddStringToObject(j, "name", s);
        cJSON_AddStringToObject(j, "id", name);
        snprintf(s, sizeof(s), "Mixed down from the tape %s, %.1f s", open_name, frames / (float)TAPE_RATE);
        cJSON_AddStringToObject(j, "description", s);
        cJSON_AddStringToObject(j, "tags_s", "tape");
        cJSON_AddStringToObject(j, "username", "myself");
        cJSON_AddStringToObject(j, "url", "recorded");
        cJSON_AddStringToObject(j, "license", "own license");
        cJSON_AddNumberToObject(j, "frames", frames);
        snprintf(path, sizeof(path), "/sdcard/USR/%s.JSN", name);
        writeJSONObject(path, j);
        cJSON_Delete(j);
        wave_peaks_write(name, frames, peaks, blocks);      // (without it: made when the sound is opened)
        strcpy(mixed_name, name);
    }
    else f_unlink("/USR/TAPEMIX.TMP");
    heap_caps_free(peaks);
    heap_caps_free(f);
    return err;
}

static tape_err_t mix_onto(int track, uint32_t at, uint32_t frames, loop_t was)
{
    save_now();                         // (what is free in the pool can be used again only then)
    track = first_of(track);
    const bool pair = paired(track);
    const tape_list_t *list = &tape->list[tape->now];
    unsigned tracks = 0;                // those that are in the mix
    bool other = false;                 // the track has something outside of it
    for (int k = 0; k < DECK_TRACKS; k++) if (heard(k)) tracks |= 1u << k;
    for (int i = 0; i < list->n; i++)
        if (first_of(list->clip[i].track) == track && (list->clip[i].at < at || list->clip[i].at + list->clip[i].len > at + frames)) other = true;
    uint32_t from, max;
    tape_err_t err = tape_take_room(tape, &from, &max);
    if (err != TAPE_OK) return err;
    if (max < (pair ? 2 * UP(frames) : frames)) return TAPE_POOL_FULL;
    xSemaphoreTake(list_m, portMAX_DELAY);
    tape_take_begin(tape, &from, &max);
    xSemaphoreGive(list_m);
    const uint32_t right = pair ? from + UP(frames) : 0;
    err = mix(&(mix_to_t){.from = from, .right = right}, at, frames, was);
    // (first what was recorded, then the list that plays it)
    for (int tries = 0; err == TAPE_OK; tries++)
    {
        const FRESULT fr = f_sync(&tape->pool);
        if (fr == FR_OK) break;
        fault("Closing a mix in", from, fr);
        if (tries > 0 || broken) err = TAPE_CARD;
    }
    if (err != TAPE_OK) return err;
    xSemaphoreTake(list_m, portMAX_DELAY);
    const tape_track_t *mixer = other ? NULL : &(tape_track_t){.level = 1.0f};
    err = pair ? tape_put_pair(tape, track, tracks, at, from, right, frames, mixer) : tape_bounce(tape, track, tracks, at, from, frames, mixer);
    xSemaphoreGive(list_m);
    if (err == TAPE_OK) dirty = takes_dirty = false;
    else if (err == TAPE_NOT_SAVED) changed(), takes_dirty = true;
    else return err;
    for (int k = 0; k < DECK_TRACKS; k++) gains(k);
    see_again();
    atomic_store(&mixed_track, track + 1);
    return err;
}

// what was pressed or triggered while a copy or a mixdown ran is not done afterwards
static void forget_triggers(void)
{
    atomic_store(&want_play, false);
    atomic_store(&want_rec, false);
    part_seen = atomic_load(&part_next) - atomic_load(&part_prev);
}

static tape_err_t mixdown(int onto)
{
    const tape_list_t *list = &tape->list[tape->now];
    const loops_t was = *loops();
    const uint32_t back = atomic_load(&now_place);
    uint32_t from = onto < 0 ? 0 : TAPE_LEN, to = 0;
    bool any = onto < 0;
    for (int i = 0; i < list->n; i++)
    {
        const tape_clip_t *c = &list->clip[i];
        if (c->track >= DECK_TRACKS || (onto >= 0 && !heard(c->track))) continue;
        if (c->at + c->len > to) to = c->at + c->len;
        if (c->at < from) from = c->at / FRAMES * FRAMES;
        if (c->at < was.now.out && c->at + c->len > was.now.in) any = true;
    }
    if (was.now.on) from = was.now.in, to = was.now.out;
    if (to <= from || (was.now.on && !any)) return TAPE_NOTHING;
    atomic_store(&want_play, false);
    atomic_store(&want_rec, false);
    mixed_name[0] = '\0';
    atomic_store(&mixed_track, 0);
    atomic_store(&mixed_cut, false);
    atomic_store(&mix_percent, 0);
    tape_err_t err = onto < 0 ? mix_sound(from, to - from, was.now) : mix_onto(onto, from, to - from, was.now);
    set_loops((loops_t){was.now, was.now, atomic_load(&now_v)});
    if (!cue(back) && err == TAPE_OK) err = TAPE_CARD;
    show();
    forget_triggers();
    atomic_store(&mix_percent, -1);
    return err;
}

// ---- where the sound starts

#define LOUD 256                        // -42 dB: a sound (and what pool_level has as 1 is none)
#define BEFORE FADE                     // samples kept before it: what the loop's end leaves has died away by then

// The first sound from `from` on, in the tracks that are heard, less than max samples on; max: there is none.
// (What pool_level knows as silent is not read. Meanwhile it plays on)
static bool onset(uint32_t from, uint32_t max, uint32_t *at)
{
    EXT_RAM_BSS_ATTR static int16_t x[CHUNK];
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        if (!heard(k)) continue;
        for (uint32_t p = 0, n; p < max; p += n)
        {
            uint32_t src;
            int32_t in_ring;
            n = find(k, from + p, max - p, &src, &in_ring);
            if (src == TAPE_SILENCE) continue;
            const int level = pool_level ? pool_level[src / PEAK] : 0;
            const uint32_t most = level ? PEAK - src % PEAK : CHUNK;
            if (n > most) n = most;
            if (level == 1) continue;
            if (!pool_read(src, n, x)) return false;
            uint32_t i = 0;
            while (i < n && x[i] < LOUD && x[i] > -LOUD) i++;
            if (i < n) max = p + i;             // (the other tracks: only before it)
            for (int j = 0; j < DECK_TRACKS && atomic_load(&moving); j++)
            {
                const uint32_t v = atomic_load(&now_v), h = atomic_load(&trk[j].head);
                if (past(h, v) && h - v < read_limit() / 2 && trk[j].place < TAPE_LEN && !read_on(j)) return false;
            }
        }
    }
    *at = max;
    return true;
}

// ---- the requests

static loop_t loop_checked(loop_t l)
{
    l.in = l.in / FRAMES * FRAMES;
    l.out = l.out / FRAMES * FRAMES;
    const uint32_t min = (DECK_LOOP_MIN + FRAMES - 1) / FRAMES * FRAMES;
    if (l.in > TAPE_LEN - min) l.in = TAPE_LEN - min;       // (TAPE_LEN is a multiple of FRAMES)
    if (l.out > TAPE_LEN) l.out = TAPE_LEN;
    if (l.out < l.in + min) l.out = l.in + min;
    l.fade = l.on ? atomic_load(&fade_want) : 0;
    return l;
}

// a new part waits for the end of the loop's pass
static bool part_waits(void) { return loops()->jump && !past(atomic_load(&now_v), loops()->from); }

// what needs the tape to stand still for a moment
static bool needs_hold(const request_t *r)
{
    switch (r->what)
    {
        case RQ_MIXER: case RQ_SENDS: case RQ_RENAME: return false;
        case RQ_UNDO: case RQ_REDO: case RQ_EDIT: case RQ_LOOP: case RQ_ONSET: case RQ_PART: return !atomic_load(&moving);
        default: return true;
    }
}

// place: where the tape stands, and goes on to if it does. (With list_m)
static tape_err_t edit(const request_t *r, uint32_t *place)
{
    const int track = paired(r->track) ? first_of(r->track) | TAPE_PAIR : r->track;
    if (r->edit == DECK_SPLIT) return tape_split(tape, track, r->pos);
    if (r->edit == DECK_DROP)
    {
        const tape_err_t err = tape_drop(tape, track, r->pos);
        const uint32_t to = r->pos + tape->held_len;
        if (err == TAPE_OK || err == TAPE_NOT_SAVED) *place = to < TAPE_LEN ? (to + FRAMES - 1) / FRAMES * FRAMES : TAPE_LEN;
        return err;
    }
    const bool cut = r->edit == DECK_LIFT;
    if (r->part == DECK_TAKE)
    {
        const tape_clip_t *c = tape_clip_at(tape, first_of(r->track), r->pos);
        if (!c) c = tape_clip_at(tape, r->track | paired(r->track), r->pos);
        return c ? tape_lift(tape, track, c->at, c->at + c->len, cut) : TAPE_NOTHING;
    }
    const loop_t l = loops()->now;
    return l.on ? tape_lift(tape, r->part == DECK_LOOP_ALL ? TAPE_ALL : track, l.in, l.out, cut) : TAPE_NOTHING;
}

// The pass of the loop that plays is over in a moment (n samples): what is read of its end has its fade already, and there is
// no time to read it anew. A change of the loop waits for the next pass; one of a part that is about to begin too
static bool pass_ends(uint32_t n)
{
    const loops_t *l = loops();
    const cursor_t at = here();
    if (!atomic_load(&moving)) return false;
    if (part_waits()) return l->from - at.v <= n;
    return l->now.on && at.place < l->now.out && l->now.out - at.place <= n;
}

// Another loop while the tape plays: soon, or (on_pass) when the one that plays comes round, and at its start then. false: too
// late for this pass, nothing is done. (What takes time comes before the moment is chosen: the card can be slow)
static bool new_loop(loop_t now, bool on_pass)
{
    const int i = !atomic_load(&loop_set);
    loop_sets[i].now = now;
    if (now.fade) read_fade(&loop_sets[i]);
    if (pass_ends(REFILL)) return false;
    const loops_t is = *loops();
    const cursor_t at = here();
    const bool waits = part_waits();
    const loop_t cur = waits ? is.was : is.now;
    uint32_t v = at.v + REFILL;
    if (on_pass && waits) v = is.from;
    else if (on_pass && at.place < cur.out) v = at.v + (cur.out - at.place);
    loop_sets[i] = (loops_t){cur, now, v, on_pass};
    atomic_store_explicit(&loop_set, i, memory_order_release);
    tape->loop = now.on;
    tape->loop_in = now.in;
    tape->loop_out = now.out;
    changed();
    read_again(v);
    return true;
}

// The loop so many lengths on, or back (as far as there are parts): at once if the tape stands, and it stands at its start then; else when the loop comes round.
// *late: as new_loop's false
static tape_err_t part(int by, bool *late)
{
    loop_t l = loops()->now;
    const uint32_t len = l.out - l.in;
    int n = 0;
    // (the loop's points are rounded to blocks: the tape's first part can begin a little late)
    for (; l.on && n < abs(by) && (by > 0 ? TAPE_LEN - l.out >= len : l.in + TAPE_RATE / 100 >= len); n++)
    {
        l.in = by > 0 ? l.in + len : l.in < len ? 0 : l.in - len;
        l.out = l.in + len;
    }
    if (n == 0) return TAPE_NOTHING;
    if (!atomic_load(&held))
    {
        *late = !new_loop(l, true);
        return TAPE_OK;
    }
    tape->loop_in = l.in;
    tape->loop_out = l.out;
    changed();
    set_loops((loops_t){l, l, atomic_load(&now_v)});
    return cue(l.in) ? TAPE_OK : TAPE_CARD;
}

static bool copy_goes(int percent)
{
    atomic_store(&copy_percent, percent);
    do vTaskDelay(1); while (audioReadersShort(false));     // (the tasks below it; the sample voices' reading)
    return !atomic_load(&copy_stop);
}

// false: not now, it is to be asked again
static bool serve(const request_t *r)
{
    tape_err_t err = TAPE_OK;
    bool late = false;
    if (tape && broken) broken = !tape_reopen(tape);
    if (tape && atomic_load(&held) && part_waits())     // (it stopped before the loop came round: the part is there now)
    {
        const loop_t l = loops()->now;
        set_loops((loops_t){l, l, atomic_load(&now_v)});
        cue(l.in);
    }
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
        case RQ_DELETE:
        {
            char old[TAPE_NAME_MAX + 1];
            strcpy(old, open_name);
            shut();
            err = tape_delete(old);
            break;
        }
        case RQ_SEEK:
            if (!cue(r->pos < TAPE_LEN ? r->pos / FRAMES * FRAMES : TAPE_LEN)) err = TAPE_CARD;
            break;
        case RQ_UNDO:
        case RQ_REDO:
        case RQ_EDIT:
        {
            if (take_waits())
            {
                err = TAPE_NOTHING;
                break;
            }
            uint32_t place = atomic_load(&now_place);
            xSemaphoreTake(list_m, portMAX_DELAY);
            if (r->what == RQ_EDIT && r->edit == DECK_COPY)     // (the tape stays as it is)
            {
                err = edit(r, &place);
                xSemaphoreGive(list_m);
                show();
                break;
            }
            tape->later = atomic_load(&moving) && voices_play();
            err = r->what == RQ_UNDO ? tape_undo(tape) : r->what == RQ_REDO ? tape_redo(tape) : edit(r, &place);
            if ((err == TAPE_OK && tape->later) || err == TAPE_NOT_SAVED) changed(), takes_dirty = true;
            else if (err == TAPE_OK) dirty = takes_dirty = false;
            tape->later = false;
            xSemaphoreGive(list_m);
            show();
            see_again();
            if (err != TAPE_OK && err != TAPE_NOT_SAVED) break;
            for (int k = 0; k < DECK_TRACKS; k++) gains(k);     // (a mix onto a track is a step of its mixer too)
            atomic_store(&mixed_track, 0);
            if (loops()->now.fade) set_loops(*loops());
            if (!atomic_load(&held)) read_again(atomic_load(&now_v) + REFILL);
            else if (!cue(place)) err = TAPE_CARD;
            break;
        }
        case RQ_MIXER:
        case RQ_SENDS:
        {
            tape_track_t *const m = &tape->track[first_of(r->track)], was = *m;
            *m = r->mix;
            if (r->what == RQ_MIXER) memcpy(m->send, was.send, sizeof(m->send));
            else m->level = was.level, m->pan = was.pan, m->mute = was.mute;
            for (int k = 0; k < DECK_TRACKS; k++) gains(k);
            changed();
            break;
        }
        case RQ_STEREO:
            if (r->track == tape->stereo) break;
            if (!set_pairs(r->track))
            {
                err = TAPE_MEMORY;
                break;
            }
            tape->stereo = r->track;
            for (int k = 0; k < DECK_TRACKS; k++) gains(k);
            changed();
            show();
            break;
        case RQ_LOOP:
        case RQ_ONSET:
        {
            loop_t l = loop_checked(r->loop);
            if (r->what == RQ_ONSET)            // the loop, as long as it is, from where its sound starts
            {
                const uint32_t len = l.out - l.in;
                uint32_t d = len;
                if (take_waits()) err = TAPE_NOTHING;
                else if (!onset(l.in, len, &d)) err = TAPE_CARD;
                else if (d == len) err = TAPE_NOTHING;
                if (err != TAPE_OK) break;
                d = d > BEFORE ? (d - BEFORE) / FRAMES * FRAMES : 0;
                if (d > TAPE_LEN - l.out) d = TAPE_LEN - l.out;
                l.in += d;
                l.out += d;
            }
            if (atomic_load(&held))
            {
                tape->loop = l.on;
                tape->loop_in = l.in;
                tape->loop_out = l.out;
                changed();
                set_loops((loops_t){l, l, atomic_load(&now_v)});
                if (!cue(atomic_load(&now_place))) err = TAPE_CARD;
                break;
            }
            late = !new_loop(l, false);
            break;
        }
        case RQ_PART:
            err = part(r->track, &late);
            break;
        case RQ_COPY:
            atomic_store(&want_play, false);
            atomic_store(&want_rec, false);
            err = tape_copy(tape, r->name, io_buf, copy_goes);
            forget_triggers();
            atomic_store(&copy_percent, -1);
            show();
            break;
        case RQ_RENAME:
            err = tape_rename(tape, r->name);
            if (err == TAPE_OK) strcpy(open_name, tape->name);
            break;
        case RQ_MIXDOWN:
            err = mixdown(r->track);
            break;
    }
    if (!late) set_err(err);
    return !late;
}

static bool request_ready(const request_t *r)
{
    if (!tape) return true;
    if (needs_hold(r))
    {
        if (atomic_load(&held)) return !take_waits();
        if (atomic_load(&rec_on)) atomic_store(&want_rec, false);
        atomic_store(&hold, true);
        return false;
    }
    // (a take that has ended is put away first; the last new loop must have come into force for the take too)
    if ((r->what == RQ_UNDO || r->what == RQ_REDO || r->what == RQ_EDIT) && !atomic_load(&rec_on)) return !take_waits();
    if (r->what == RQ_LOOP || r->what == RQ_ONSET || r->what == RQ_PART)
    {
        // (a part that waits is replaced)
        if (pass_ends(2 * REFILL)) return false;
        if (part_waits()) return true;
        return past(atomic_load(&now_v), loops()->from + DELAY_MAX) || same_loop(&loops()->was, &loops()->now);
    }
    return true;
}

static void deck_task(void *arg)
{
    request_t r;
    int fails = 0;                      // writes of the take in a row
    for (;;)
    {
        const bool asked = xQueuePeek(requests, &r, 0) == pdTRUE;
        if (asked && request_ready(&r))
        {
            if (!tape && r.what != RQ_OPEN && r.what != RQ_MAKE) set_err(r.what == RQ_CLOSE ? TAPE_OK : TAPE_NONE);
            else if (!serve(&r)) continue;
            if (r.what == RQ_MIXDOWN) atomic_store(&mix_stop, false);
            if (r.what == RQ_COPY) atomic_store(&copy_stop, false);
            atomic_store(&hold, false);
            while (atomic_load(&is_open) && atomic_load(&held)) vTaskDelay(1);
            xQueueReceive(requests, &r, 0);     // (it counts as busy until now)
            continue;
        }
        if (!tape)
        {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }

        const uint32_t parts = atomic_load(&part_next) - atomic_load(&part_prev);
        if (!asked && parts != part_seen)
        {
            r = (request_t){.what = RQ_PART, .track = (int)(parts - part_seen)};
            if (xQueueSend(requests, &r, 0) == pdTRUE) part_seen = parts;
            continue;
        }
        const cursor_t at = here();
        const loops_t *l = loops();
        if (!same_loop(&l->was, &l->now) && past(at.v, l->from + DELAY_MAX)) set_loops((loops_t){l->now, l->now, l->from});
        l = loops();
        if (!asked && !part_waits() && l->now.on && l->now.fade != (uint32_t)atomic_load(&fade_want))      // the setting has changed
        {
            r = (request_t){.what = RQ_LOOP, .loop = l->now};
            xQueueSend(requests, &r, 0);
            continue;
        }
        // the stream nearest to its end first; the take counts by the room it has left
        const bool running = atomic_load(&moving);
        if (running) voices_play();         // (seen each time: a pause between two notes is not quiet)
        const uint32_t limit = read_limit();
        int which = -1;
        uint32_t close = limit;                 // (only with room for a chunk)
        for (int k = 0; k < DECK_TRACKS; k++)
        {
            uint32_t h = atomic_load(&trk[k].head);
            if (!past(h, at.v))                 // ran dry: on from a moment ahead
            {
                start_at(k, ahead(at, CHUNK));
                h = atomic_load(&trk[k].head);
            }
            if (trk[k].place >= TAPE_LEN || h - at.v + CHUNK > limit) continue;
            if (h - at.v < close) close = h - at.v, which = k;
        }
        const int track = which;
        const uint32_t wait = atomic_load_explicit(&take_head, memory_order_acquire) - atomic_load(&take_tail);
        atomic_store(&runs_low, running && (close < limit / 8 * 5 || wait > RING / 2));
        const uint32_t i = atomic_load(&seg_done);
        const bool closed = atomic_load_explicit(&seg_closed, memory_order_acquire) != i;
        const bool written = closed && past(atomic_load(&take_tail), seg[i % SEGS].start + seg[i % SEGS].len);
        enum { NONE = -1, WRITE = DECK_TRACKS, FINISH };
        if (wait >= CHUNK && (which < 0 || RING - wait < close + CHUNK || (closed && !written && close > limit / 2))) which = WRITE;
        else if (written && (which < 0 || close > limit / 2)) which = FINISH;
        // a sample voice needs the card: it goes first while every stream has some in hand. (A write that has to wait
        // lets the tracks read meanwhile)
        const bool spare = running && close > (limit < 2 * TAPE_RATE ? limit / 2 : TAPE_RATE) && RING - wait > TAPE_RATE;
        const bool put_off = which >= WRITE && spare && audioReadersShort(true);
        if (put_off) which = track;
        if ((put_off && which < 0) || (which >= 0 && spare && audioReadersShort(false)))
        {
            vTaskDelay(1);
            continue;
        }
        if (which < 0)
        {
            if ((running || !asked) && time_to_save(running)) save_now();
            else if (!running && !asked && !broken && !audioReadersShort(false) && see_more()) vTaskDelay(1);
            else ulTaskNotifyTake(pdTRUE, running || asked ? 1 : pdMS_TO_TICKS(50));
            continue;
        }
        bool ok = true;
        if (which < DECK_TRACKS) ok = read_on(which);
        else if (which == WRITE) ok = write_on();
        else ok = seg_finish(false);
        if (ok)
        {
            if (which >= DECK_TRACKS) fails = 0;
            continue;
        }
        // The card failed (and the pool is opened again: fault). While there is sound in hand, and room for the take, nobody
        // hears of it: tried again. (A take that only cannot be closed: 50 times, so that it does not go on for ever)
        if (running && (close < RING - wait ? close : RING - wait) > SPARE && (which < DECK_TRACKS || ++fails < 50))
        {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (running) fails = 0;
        // Everything stops, and it is tried again. The rest of a take waits in memory for that; after 5 s what is on the
        // card of it is kept
        ESP_LOGE(TAG, "The card failed");
        atomic_store(&want_rec, false);
        atomic_store(&want_play, false);
        if (which >= DECK_TRACKS && ++fails > 25)
        {
            while (atomic_load(&rec_on)) vTaskDelay(1);
            while (atomic_load(&seg_done) != atomic_load(&seg_closed)) seg_finish(true);
            atomic_store(&take_tail, atomic_load(&take_head));
            left_done = false;
            show();
            fails = 0;
        }
        set_err(TAPE_CARD);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

// ---- for the menus and the harness

static bool request(const request_t *r)
{
    if (!task)
    {
        if (!list_m) list_m = xSemaphoreCreateMutex();
        requests = xQueueCreate(8, sizeof(request_t));
        // core 1, below the audio task and the voices' readers: measured (PROGRESS.md, tapebench)
        if (!list_m || !requests || xTaskCreatePinnedToCore(deck_task, "tape_deck", 6144, NULL, 20, &task, 1) != pdPASS)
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
bool deck_delete(void) { return request(&(request_t){.what = RQ_DELETE}); }
bool deck_seek(uint32_t p) { return request(&(request_t){.what = RQ_SEEK, .pos = p}); }
bool deck_part(int dir) { return request(&(request_t){.what = RQ_PART, .track = dir < 0 ? -1 : 1}); }

void deck_part_trigger(int dir)
{
    if (atomic_load(&is_open)) count(dir > 0 ? &part_next : &part_prev);
}

void deck_track_moved(int track, bool moved, float add, float mul)
{
    track_t *t = &trk[track];
    if (paired(track) && (track & 1))       // (moved with the first: it was asked before)
    {
        t->moved_level = trk[track - 1].moved_level;
        t->moved = trk[track - 1].moved;
        return;
    }
    float level = unbits(MINE(&t->level)) + add;
    level = level < 0.0f ? 0.0f : level > 2.0f ? 2.0f : level;
    t->moved_level = level * mul;
    t->moved = moved;
}

bool deck_copy(const char *name)
{
    if (atomic_load(&copy_percent) >= 0)
    {
        atomic_store(&copy_stop, true);
        return true;
    }
    request_t r = {.what = RQ_COPY};
    if (strlen(name) > TAPE_NAME_MAX) return false;
    strcpy(r.name, name);
    return request(&r);
}

bool deck_rename(const char *name)
{
    request_t r = {.what = RQ_RENAME};
    if (strlen(name) > TAPE_NAME_MAX) return false;
    strcpy(r.name, name);
    return request(&r);
}
bool deck_stereo(int which) { return which >= 0 && which < 4 && request(&(request_t){.what = RQ_STEREO, .track = which}); }
bool deck_undo(void) { return request(&(request_t){.what = RQ_UNDO}); }
bool deck_redo(void) { return request(&(request_t){.what = RQ_REDO}); }
bool deck_loop(bool on, uint32_t in, uint32_t out) { return request(&(request_t){.what = RQ_LOOP, .loop = {on, in, out}}); }
bool deck_loop_onset(uint32_t in, uint32_t out) { return request(&(request_t){.what = RQ_ONSET, .loop = {true, in, out}}); }

bool deck_edit(deck_edit_t what, deck_part_t part, int track, uint32_t at)
{
    if (track < 0 || track >= DECK_TRACKS || at > TAPE_LEN) return false;
    return request(&(request_t){.what = RQ_EDIT, .edit = what, .part = part, .track = track, .pos = at});
}

void deck_loop_fade(int ms)
{
    const int n = ms * (TAPE_RATE / 100) / 10 / FRAMES * FRAMES;
    atomic_store(&fade_want, n < 0 ? 0 : n > FADE_MAX ? FADE_MAX : n);
}

float deck_level(void)
{
    const float x = atomic_load(&meter_left) > 0 && !atomic_load(&meter_seen) ? meter_peak : 0.0f;
    atomic_store(&meter_seen, true);
    atomic_store(&meter_left, METER_BLOCKS);
    return x;
}

bool deck_mixdown(int onto)
{
    if (onto >= DECK_TRACKS) return false;
    if (atomic_load(&mix_percent) >= 0)
    {
        atomic_store(&mix_stop, true);
        return true;
    }
    return request(&(request_t){.what = RQ_MIXDOWN, .track = onto < 0 ? -1 : onto});
}

bool deck_mixer(int track, float level, float pan, bool mute)
{
    if (track < 0 || track >= DECK_TRACKS || !(level >= 0.0f && level <= 1.0f) || !(pan >= -1.0f && pan <= 1.0f)) return false;
    return request(&(request_t){.what = RQ_MIXER, .track = track, .mix = {.level = level, .pan = pan, .mute = mute}});
}

bool deck_sends(int track, const float send[TAPE_SENDS])
{
    request_t r = {.what = RQ_SENDS, .track = track};
    if (track < 0 || track >= DECK_TRACKS) return false;
    for (int j = 0; j < TAPE_SENDS; j++)
    {
        if (!(send[j] >= 0.0f && send[j] <= 1.0f)) return false;
        r.mix.send[j] = send[j];
    }
    return request(&r);
}

void deck_on_beat(bool on) { atomic_store(&on_beat, on); }
void deck_on_trigger(bool on) { atomic_store(&on_trigger, on); }
void deck_count_in(int beats) { atomic_store(&count_in, beats < 0 ? 0 : beats); }

void deck_play(bool on)
{
    if (!atomic_load(&is_open)) return;
    if (!on) atomic_store(&want_rec, false);
    if (!on) atomic_store(&want_play, 0);
    else if (!atomic_load(&want_play))
    {
        const int rec = atomic_load(&want_rec), n = rec == 1 && !atomic_load(&moving) ? atomic_load(&count_in) : 0;
        atomic_store(&count_left, n);
        atomic_store(&want_play, rec == 2 ? 3 : n > 0 ? 4 : atomic_load(&on_beat) ? 2 : 1);
    }
    xTaskNotifyGive(task);
}

void deck_button(int which, bool down)
{
    if (which == 0 && down) deck_play(!atomic_load(&want_play));
    if (which == 1 && atomic_load(&is_open)) atomic_store(&want_rec, down);     // (at once)
}

void deck_record(bool on)
{
    if (!atomic_load(&is_open)) return;
    if (!on && atomic_load(&want_play) >= 3) atomic_store(&want_play, 0);       // (it waited to record)
    atomic_store(&want_rec, !on ? 0 : atomic_load(&on_trigger) ? 2 : 1);
}

void deck_target(int track, deck_src_t src)
{
    if (track >= 0 && track < DECK_TRACKS) atomic_store(&rec_track, track);
    if ((unsigned)src < DECK_SRC_COUNT) atomic_store(&rec_src, src);
}

void deck_add(bool on) { atomic_store(&rec_add, on); }

void deck_input_delay(int samples)
{
    if (samples >= 0 && samples <= DELAY_MAX) atomic_store(&input_delay, samples);
}

void deck_status(deck_status_t *st)
{
    memset(st, 0, sizeof(*st));
    st->open = atomic_load(&is_open);
    st->err = (tape_err_t)atomic_load(&last_err);
    st->recording = st->open && atomic_load(&rec_on) && !rec.ending;
    st->busy = (requests && uxQueueMessagesWaiting(requests) > 0) || (st->open && !st->recording && take_waits());
    st->track = first_of(atomic_load(&rec_track));
    st->stereo = atomic_load(&pairs);
    st->src = (deck_src_t)atomic_load(&rec_src);
    st->add = atomic_load(&rec_add);
    st->on_beat = atomic_load(&on_beat);
    st->on_trigger = atomic_load(&on_trigger);
    st->mixdown = atomic_load(&mix_percent);
    st->copying = atomic_load(&copy_percent);
    strcpy(st->mixed, mixed_name);
    st->mixed_track = atomic_load(&mixed_track);
    st->mixed_cut = atomic_load(&mixed_cut);
    if (!st->open) return;
    st->held = atomic_load(&held_n);
    st->held_all = atomic_load(&held_all);
    strcpy(st->name, open_name);
    st->playing = atomic_load(&moving) && atomic_load(&want_play) == 1;
    st->waiting = atomic_load(&want_play) >= 2;
    st->counting = atomic_load(&want_play) == 4;
    st->count = st->counting ? atomic_load(&count_in) - atomic_load(&count_left) : 0;
    st->armed = atomic_load(&want_rec);
    st->for_trigger = atomic_load(&want_rec) == 2;
    st->pos = atomic_load(&now_place);
    const loop_t l = loops()->now;
    st->part_waits = part_waits() && !same_loop(&loops()->was, &l);
    st->loop = l.on;
    st->loop_in = l.in;
    st->loop_out = l.out;
    memcpy(st->mix, mix_shown, sizeof(st->mix));
    st->pool_left = atomic_load(&pool_left);
    st->undo = atomic_load(&undo_n);
    st->redo = atomic_load(&redo_n);
    st->clips = atomic_load(&clips_n);
    st->levels = atomic_load(&level_n);
    st->dry = atomic_load(&n_dry);
    st->cut_short = atomic_load(&n_cut);
    st->least = atomic_load(&least);
    st->faults = atomic_load(&n_fault);
    st->slow_read = atomic_load(&slow_read);
    st->slow_write = atomic_load(&slow_write);
    st->long_writes = atomic_load(&long_writes);
    st->unsaved = st->open && dirty;
}

bool deck_columns(int track, uint32_t from, uint32_t to, uint8_t *col, uint8_t *level, int n)
{
    if (!list_m || to <= from || n <= 0 || xSemaphoreTake(list_m, 0) != pdTRUE) return false;
    const bool ok = tape != NULL;
    if (ok)
    {
        memset(col, 0, n);
        memset(level, 0, n);
        const tape_list_t *l = &tape->list[tape->now];
        const uint64_t w = to - from;
        for (int i = 0; i < l->n; i++)
        {
            const tape_clip_t *c = &l->clip[i];
            if (c->track != track || c->at >= to || c->at + c->len <= from) continue;
            const int a = c->at > from ? (int)((uint64_t)(c->at - from) * n / w) : -1;
            const int b = c->at + c->len < to ? (int)((uint64_t)(c->at + c->len - 1 - from) * n / w) : n - 1;
            for (int x = a < 0 ? 0 : a; x <= b; x++)
            {
                col[x] = x == a ? 2 : 1;
                // the part of the clip in this column, in the pool's PEAKs
                uint32_t p = from + (uint32_t)(w * x / n), q = from + (uint32_t)(w * (x + 1) / n);
                p = p < c->at ? 0 : p - c->at;
                q = q <= c->at ? 1 : q - c->at;
                if (q > c->len) q = c->len;
                if (!pool_level || p >= q) continue;
                for (uint32_t i = (c->from + p) / PEAK; i <= (c->from + q - 1) / PEAK; i++)
                    if (pool_level[i] > level[x]) level[x] = pool_level[i];
            }
        }
    }
    xSemaphoreGive(list_m);
    return ok;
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
