// The tape's storage (components/audio/tape.c) on a card image with the firmware's FatFS: random takes, edits, undo
// and redo against a plain model; the power cut at every write; a full card and one in pieces; damaged files.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ff.h"
#include "diskio.h"
#include "sdcard_sim.h"
#include "fileio.h"
#include "tape.h"
#include "close_file.h"

bool initBank(char *fileName) { (void)fileName; return true; }
static int bad_reads;                   // so many times CONFIG.JSN does not read
int validateConfig() { return bad_reads > 0 ? bad_reads--, -1 : 0; }
static int back_after;                  // waits until a card that failed answers again
void vTaskDelay(TickType_t t);
void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...) { (void)level; (void)tag; (void)format; }
size_t heap_caps_get_free_size(uint32_t caps) { (void)caps; return 0; }

static int failed;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok   " : "FAIL ", what);
    if (!ok) failed++;
}

// ---- the card: its writes can stop at any one, half done, and be taken back
static int power = -1;                  // writes left; -1: no cut; -2: off
static int writes;
static struct { LBA_t at; BYTE old[512]; } *undo_log;
static int n_log = -1, room_log;        // -1: not kept

DRESULT __real_ff_disk_write(BYTE d, const BYTE *b, LBA_t at, UINT n);
DRESULT __wrap_ff_disk_write(BYTE d, const BYTE *b, LBA_t at, UINT n)
{
    if (power == -2) return RES_ERROR;
    writes++;
    const int half = power == 0;
    if (half) n /= 2, power = -2;
    else if (power > 0) power--;
    for (UINT i = 0; n_log >= 0 && i < n; i++)
    {
        if (n_log == room_log) undo_log = realloc(undo_log, (room_log += 4096) * sizeof(*undo_log));
        undo_log[n_log].at = at + i;
        disk_read(d, undo_log[n_log++].old, at + i, 1);
    }
    if (n) __real_ff_disk_write(d, b, at, n);
    return half ? RES_ERROR : RES_OK;
}
void vTaskDelay(TickType_t t) { (void)t; if (back_after > 0 && --back_after == 0) power = -1; }
static FATFS fs;
static void restart(void)
{
    power = -1;
    f_mount(NULL, "", 0);
    if (f_mount(&fs, "", 1) != FR_OK) check(0, "mounting");
}
static void take_back(void)
{
    while (n_log > 0) n_log--, __real_ff_disk_write(0, undo_log[n_log].old, undo_log[n_log].at, 1);
    restart();
}

// ---- a take with known samples
static int16_t sound(uint32_t from, int id) { return (int16_t)((from * 31 + id * 7919) ^ (from >> 5)); }

static tape_err_t record(tape_t *t, int track, uint32_t at, uint32_t len, int id, uint32_t *place)
{
    static int16_t b[TAPE_ALIGN];
    uint32_t from, max;
    tape_err_t e = tape_take_begin(t, &from, &max);
    if (e != TAPE_OK) return e;
    if (len > max) len = max;
    UINT bw;
    if (f_lseek(&t->pool, (FSIZE_t)from * 2) != FR_OK) return TAPE_CARD;
    for (uint32_t i = 0; i < len; i += TAPE_ALIGN)
    {
        for (int k = 0; k < TAPE_ALIGN; k++) b[k] = sound(from + i + k, id);
        if (f_write(&t->pool, b, sizeof(b), &bw) != FR_OK || bw != sizeof(b)) return TAPE_CARD;
    }
    if (f_sync(&t->pool) != FR_OK) return TAPE_CARD;
    if (place) *place = from;
    return tape_take_end(t, track, at, from, len);
}

// what is heard, as one number
static uint64_t heard(tape_t *t)
{
    static int16_t b[8192];
    uint64_t h = 1469598103934665603ull;
    for (int k = 0; k < TAPE_TRACKS; k++)
        for (uint32_t at = 0, n, from; (n = tape_find(t, k, at, 8192, &from)) > 0; at += n)
        {
            if (from == TAPE_SILENCE) continue;
            UINT br = 0;
            if (f_lseek(&t->pool, (FSIZE_t)from * 2) != FR_OK || f_read(&t->pool, b, n * 2, &br) != FR_OK || br != n * 2) return 0;
            for (uint32_t i = 0; i < n; i++) h = (h ^ (uint16_t)b[i] ^ ((uint64_t)(at + i) << 20) ^ k) * 1099511628211ull;
        }
    return h;
}

static void remove_tape(const char *name)
{
    char p[80];
    const char *const f[] = {"/POOL.RAW", "/POOL.NEW", "/TAPE.JSN", "/TAPE.JSN.NEW", ""};
    for (int i = 0; i < 5; i++) snprintf(p, sizeof(p), "/TAPE/%s%s", name, f[i]), f_unlink(p);
}

// ---- random edits against a model: for each track and 1000 samples, the place in the pool
#define UNIT 1000
#define UNITS (TAPE_LEN / UNIT)
typedef uint32_t model_t[TAPE_TRACKS][UNITS];

static int differs(const tape_t *t, model_t m)
{
    for (int k = 0; k < TAPE_TRACKS; k++)
        for (uint32_t at = 0, n, from; at < TAPE_LEN; at += n)
        {
            n = tape_find(t, k, at, TAPE_LEN, &from);
            if (n == 0 || n % UNIT || at + n > TAPE_LEN) return 1;
            for (uint32_t u = 0; u < n / UNIT; u++)
                if (m[k][at / UNIT + u] != (from == TAPE_SILENCE ? TAPE_SILENCE : from + u * UNIT)) return 1;
        }
    return 0;
}

static model_t m[TAPE_UNDO + 1], card, held;           // card: what its TAPE.JSN plays; held: lifted or copied
static int now, last;
static void model_step(void)
{
    if (now == TAPE_UNDO) memmove(m[0], m[1], sizeof(m[0]) * TAPE_UNDO), now--;
    memcpy(m[now + 1], m[now], sizeof(m[0]));
    last = ++now;
}

// a lift, a copy, a drop or a split, in the tape and the model. false: they do not agree. what: counts of each, then those refused
static bool random_edit(tape_t *t, int *what)
{
    static uint32_t held_n;             // UNITs
    static bool all;
    if (t->held_len == 0) held_n = 0;   // (another tape)
    const int op = rand() % 8, k = rand() % TAPE_TRACKS;
    const uint32_t at = rand() % UNITS;
    if (op < 4)                         // 0, 1 a lift, 2, 3 a copy; 0 and 2 of all tracks
    {
        const bool every = op % 2 == 0;
        uint32_t len = 1 + rand() % (rand() % 10 ? 200 : UNITS);
        if (len > UNITS - at) len = UNITS - at;
        bool any = false;
        for (int tr = 0; tr < TAPE_TRACKS; tr++)
            for (uint32_t u = 0; u < len; u++) any |= (every || tr == k) && m[now][tr][at + u] != TAPE_SILENCE;
        const tape_err_t e = tape_lift(t, every ? TAPE_ALL : k, at * UNIT, (at + len) * UNIT, op < 2);
        if (e == TAPE_TOO_MANY) return what[4]++, op < 2;
        if (!any) return what[3]++, e == TAPE_NOTHING;
        if (e != TAPE_OK) return false;
        memset(held, 0xff, sizeof(held));
        for (int tr = 0; tr < TAPE_TRACKS; tr++)
            if (every || tr == k) memcpy(held[every ? tr : 0], &m[now][tr][at], len * sizeof(uint32_t));
        held_n = len;
        all = every;
        if (op < 2)
        {
            model_step();
            for (int tr = 0; tr < TAPE_TRACKS; tr++) if (every || tr == k) memset(&m[now][tr][at], 0xff, len * sizeof(uint32_t));
        }
        what[0]++;
    }
    else if (op < 7)
    {
        const tape_err_t e = tape_drop(t, k, at * UNIT);
        if (e == TAPE_TOO_MANY) return what[4]++, true;
        if (held_n == 0) return what[3]++, e == TAPE_NOTHING;
        if (e != TAPE_OK) return false;
        model_step();
        const uint32_t len = held_n < UNITS - at ? held_n : UNITS - at;
        for (int tr = 0; tr < TAPE_TRACKS; tr++)
        {
            bool any = false;
            for (uint32_t u = 0; u < held_n; u++) any |= held[tr][u] != TAPE_SILENCE;
            if (any) memcpy(&m[now][all ? tr : k][at], held[tr], len * sizeof(uint32_t));
        }
        what[1]++;
    }
    else
    {
        const tape_clip_t *c = tape_clip_at(t, k, at * UNIT);
        const bool can = c && c->at != at * UNIT;
        const int n = t->list[t->now].n;
        const tape_err_t e = tape_split(t, k, at * UNIT);
        if (e == TAPE_TOO_MANY) return what[4]++, true;
        if (!can) return what[3]++, e == TAPE_NOTHING;
        c = tape_clip_at(t, k, at * UNIT);
        if (e != TAPE_OK || t->list[t->now].n != n + 1 || !c || c->at != at * UNIT) return false;
        model_step();
        what[2]++;
    }
    return true;
}

static void test_random(int seed)
{
    int late = 0, cut = 0;
    int edits[5] = {0}, mixes = 0;
    int wrong = 0, takes = 0, undos = 0, redos = 0, reopened = 0, over = 0, refused = 0, again = 0, full = 0, many = 0;
    char msg[320];
    tape_t *t;
    now = last = 0;
    srand(seed);
    if (tape_make(&t, "RANDOM") != TAPE_OK) { check(0, "making a tape"); return; }
    memset(m[0], 0xff, sizeof(m[0]));
    memset(card, 0xff, sizeof(card));
    for (int step = 0; step < 5000 && !wrong; step++)
    {
        const int what = rand() % 100;
        uint32_t from = 0, max = 0;
        if (step % 100 == 0) t->later = step / 100 % 2;         // (100 with each saved at once, 100 with it left to do)
        const bool later = t->later;
        if (later && rand() % 40 == 0 && tape_save(t) == TAPE_OK) memcpy(card, m[now], sizeof(card));
        if (what < 10)
        {
            if (!random_edit(t, edits)) wrong++;
        }
        else if (what < 60)
        {
            tape_err_t e = tape_take_begin(t, &from, &max);
            if (e == TAPE_POOL_FULL && !t->saved && tape_save(t) == TAPE_OK)        // (saved, what is free can be used again)
            {
                memcpy(card, m[now], sizeof(card));
                e = tape_take_begin(t, &from, &max);
                last = now;
            }
            if (e == TAPE_POOL_FULL || e == TAPE_TOO_MANY)
            {
                e == TAPE_TOO_MANY ? many++ : full++;
                tape_close(t);
                remove_tape("RANDOM");
                if (tape_make(&t, "RANDOM") != TAPE_OK) { wrong = 1; break; }
                memset(m[0], 0xff, sizeof(m[0]));
                memset(card, 0xff, sizeof(card));
                now = last = 0;
                continue;
            }
            const int k = rand() % TAPE_TRACKS;
            // (mostly short ones, now and then up to all of the tape)
            const uint32_t at = rand() % UNITS;
            uint32_t len = 1 + rand() % (rand() % 40 ? 60 : UNITS);
            if (len > UNITS - at) len = UNITS - at;
            if (len > max / UNIT) len = max / UNIT;
            last = now;
            if (len == 0) continue;
            bool behind = true;
            for (int tr = 0; tr < TAPE_TRACKS; tr++)      // never into what the card's list plays
                for (uint32_t u = 0; u < UNITS; u++)
                    if (card[tr][u] != TAPE_SILENCE && card[tr][u] + UNIT > from && card[tr][u] < from + len * UNIT) over++;
            for (int s = 0; s <= now; s++)          // nor what can still be heard
                for (int tr = 0; tr < TAPE_TRACKS; tr++)
                    for (uint32_t u = 0; u < UNITS; u++)
                    {
                        const uint32_t p = m[s][tr][u];
                        if (p == TAPE_SILENCE || p + UNIT <= from) continue;
                        behind = false;
                        if (p < from + len * UNIT) over++;
                    }
            for (int tr = 0; t->held_len && tr < TAPE_TRACKS; tr++)      // nor what is held
                for (uint32_t u = 0; u < UNITS; u++)
                    if (held[tr][u] != TAPE_SILENCE && held[tr][u] + UNIT > from && held[tr][u] < from + len * UNIT) over++;
            again += !behind;                       // (room that no step plays any more, before others' recordings)
            const unsigned from_tracks = rand() % 10 ? 0 : rand() % 16;     // (now and then it is a mix of others)
            e = from_tracks ? tape_bounce(t, k, from_tracks, at * UNIT, from, len * UNIT, NULL) : tape_take_end(t, k, at * UNIT, from, len * UNIT);
            if (e == TAPE_TOO_MANY && from_tracks) { many++; continue; }
            if (from % TAPE_ALIGN || e != TAPE_OK) wrong++;
            model_step();
            for (int tr = 0; tr < TAPE_TRACKS; tr++) if (from_tracks >> tr & 1) memset(&m[now][tr][at], 0xff, len * sizeof(uint32_t));
            for (uint32_t u = 0; u < len; u++) m[now][k][at + u] = from + u * UNIT;
            mixes += from_tracks != 0;
            takes++;
        }
        else if (what < 78)
        {
            if (tape_undo(t) != (now ? TAPE_OK : TAPE_NOTHING)) wrong++;
            if (now) now--, undos++; else refused++;
        }
        else if (what < 97)
        {
            if (tape_redo(t) != (now < last ? TAPE_OK : TAPE_NOTHING)) wrong++;
            if (now < last) now++, redos++; else refused++;
        }
        else
        {
            tape_close(t);
            if (tape_open(&t, "RANDOM") != TAPE_OK || t->dropped) { wrong = 1; break; }
            t->later = later;
            cut += memcmp(card, m[now], sizeof(card)) != 0;
            memcpy(m[0], card, sizeof(m[0]));       // (as after a power cut: what was saved)
            now = last = 0;
            reopened++;
        }
        if (t->saved) memcpy(card, m[now], sizeof(card));
        else late++;
        wrong += differs(t, m[now]);
    }
    printf("      %d times not saved, %d of the times it was opened something was missing\n", late, cut);
    check(late > 500 && cut > 5, "the card's list was older often enough");
    snprintf(msg, sizeof(msg), "edits among them: %d lifted or copied, %d dropped, %d split, %d with nothing there, %d too many clips; %d mixes of tracks",
             edits[0], edits[1], edits[2], edits[3], edits[4], mixes);
    check(edits[0] > 50 && edits[1] > 50 && edits[2] > 5 && edits[3] > 10 && mixes > 50, msg);
    snprintf(msg, sizeof(msg), "%d takes, %d undone, %d redone, %d times nothing to, opened again %d times, used again %d, pool full %d, clips %d: as the model (%d wrong, %d written over)",
             takes, undos, redos, refused, reopened, again, full, many, wrong, over);
    check(!wrong && !over && takes > 2000 && undos > 300 && redos > 100 && reopened > 50 && again > 50, msg);
    tape_close(t);
    remove_tape("RANDOM");
}

// ---- edits one by one, and the mixer of a mix onto a track
static bool clip_is(const tape_t *t, int i, int track, uint32_t at, uint32_t from, uint32_t len)
{
    const tape_clip_t *c = &t->list[t->now].clip[i];
    return i < t->list[t->now].n && c->track == track && c->at == at && c->from == from && c->len == len;
}

static bool goes(int percent) { (void)percent; return true; }
static void test_pairs(void)
{
    static int16_t buf[TAPE_ALIGN];
    tape_t *t;
    uint32_t a, b, from, max;
    if (tape_make(&t, "PAIR") != TAPE_OK) { check(0, "making a tape"); return; }
    check(t->stereo == 0, "a new tape: four mono tracks");
    t->stereo = 2;
    check(record(t, 0, 10000, 50000, 1, &a) == TAPE_OK && tape_take_begin(t, &from, &max) == TAPE_OK, "a take on track 1");
    b = from + 40 * TAPE_ALIGN;
    check(tape_put_pair(t, 2, 0, 20000, from, b, 60000, NULL) == TAPE_OK && t->now == 2 && clip_is(t, 1, 2, 20000, from, 60000) && clip_is(t, 2, 3, 20000, b, 60000),
          "a stereo take: left and right, one step");
    check(tape_put_pair(t, 1, 0, 0, from, b, 1000, NULL) == TAPE_NOTHING && tape_put_pair(t, 2, 0, 0, from, t->pool_len, 1000, NULL) == TAPE_NOTHING, "not on tracks 2+3, not outside the pool");
    check(tape_lift(t, 2 | TAPE_PAIR, 30000, 40000, true) == TAPE_OK && t->list[t->now].n == 5 && t->held_pair && !t->held_all && t->held->n == 2 &&
          !tape_clip_at(t, 2, 35000) && !tape_clip_at(t, 3, 35000), "lifted from both");
    check(tape_drop(t, 0, 200000) == TAPE_NOTHING && tape_drop(t, 0 | TAPE_PAIR, 200000) == TAPE_OK && tape_clip_at(t, 0, 200000)->from == from + 10000 &&
          tape_clip_at(t, 1, 200000)->from == b + 10000 && tape_undo(t) == TAPE_OK && !tape_clip_at(t, 1, 200000), "dropped on the other pair, not on one track; undone in one");
    check(tape_split(t, 2 | TAPE_PAIR, 50000) == TAPE_OK && tape_clip_at(t, 2, 50000)->at == 50000 && tape_clip_at(t, 3, 50000)->at == 50000 && tape_clip_at(t, 3, 49999)->len == 10000 &&
          tape_split(t, 2 | TAPE_PAIR, 50000) == TAPE_NOTHING && tape_split(t, 1 | TAPE_PAIR, 1) == TAPE_NOTHING && tape_split(t, 4 | TAPE_PAIR, 1) == TAPE_NOTHING, "split in both");
    check(tape_lift(t, 0, 20000, 30000, false) == TAPE_OK && !t->held_pair && tape_drop(t, 2 | TAPE_PAIR, 300000) == TAPE_OK && tape_clip_at(t, 2, 300000)->from == a + 10000 &&
          tape_clip_at(t, 3, 300000)->from == a + 10000, "a mono sound dropped on a pair: on both sides");
    const int n = t->list[t->now].n;
    check(tape_save(t) == TAPE_OK && tape_copy(t, "PAIR2", buf, goes) == TAPE_OK, "saved and copied");
    tape_close(t);
    for (int i = 0; i < 2; i++)
    {
        check(tape_open(&t, i ? "PAIR2" : "PAIR") == TAPE_OK && t->stereo == 2 && t->list[0].n == n && t->dropped == 0, "opened again: still a pair");
        tape_close(t);
        tape_delete(i ? "PAIR2" : "PAIR");
    }
}

static void test_edits(void)
{
    tape_t *t;
    uint32_t a, b, from, max;
    if (tape_make(&t, "EDIT") != TAPE_OK) { check(0, "making a tape"); return; }
    check(tape_drop(t, 0, 0) == TAPE_NOTHING && tape_lift(t, 0, 0, 1000, true) == TAPE_NOTHING && tape_lift(t, TAPE_ALL, 0, TAPE_LEN, false) == TAPE_NOTHING &&
          tape_split(t, 0, 0) == TAPE_NOTHING && t->now == 0, "an empty tape: nothing to lift, to drop or to split");
    check(record(t, 0, 10000, 50000, 1, &a) == TAPE_OK && record(t, 2, 30000, 50000, 2, &b) == TAPE_OK, "two takes");
    check(tape_lift(t, 0, 20000, 40000, true) == TAPE_OK && t->list[t->now].n == 3 && clip_is(t, 0, 0, 10000, a, 10000) && clip_is(t, 1, 0, 40000, a + 30000, 20000) &&
          t->held_len == 20000 && !t->held_all, "the middle of a take lifted: its ends stay");
    check(tape_drop(t, 3, 100000) == TAPE_OK && clip_is(t, 3, 3, 100000, a + 10000, 20000) && tape_drop(t, 3, 120000) == TAPE_OK && clip_is(t, 4, 3, 120000, a + 10000, 20000),
          "dropped twice on another track");
    check(tape_undo(t) == TAPE_OK && tape_undo(t) == TAPE_OK && tape_undo(t) == TAPE_OK && t->list[t->now].n == 2 && clip_is(t, 0, 0, 10000, a, 50000) &&
          tape_drop(t, 0, 70000) == TAPE_OK && t->last == t->now, "undone, all of it; what was lifted can still be dropped");
    check(tape_lift(t, TAPE_ALL, 25000, 35000, false) == TAPE_OK && t->held->n == 2 && t->held_all && tape_drop(t, 1, 200000) == TAPE_OK &&
          tape_clip_at(t, 0, 200000)->from == a + 15000 && tape_clip_at(t, 2, 205000)->from == b && !tape_clip_at(t, 1, 200000) && !tape_clip_at(t, 2, 204999),
          "all tracks copied and dropped: each in its place");
    check(tape_drop(t, 0, TAPE_LEN - 3000) == TAPE_OK && tape_clip_at(t, 0, TAPE_LEN - 1)->len == 3000 && !tape_clip_at(t, 2, TAPE_LEN - 1) &&
          tape_drop(t, 0, TAPE_LEN) == TAPE_NOTHING, "at the tape's end: cut off there");
    int n = t->list[t->now].n;
    check(tape_split(t, 0, 30000) == TAPE_OK && t->list[t->now].n == n + 1 && clip_is(t, 0, 0, 10000, a, 20000) && clip_is(t, 1, 0, 30000, a + 20000, 30000) &&
          tape_split(t, 0, 30000) == TAPE_NOTHING && tape_split(t, 0, 5000) == TAPE_NOTHING, "a take split in two");
    // a mix onto track 2, that was muted
    t->track[1] = (tape_track_t){.level = 0.3f, .pan = 0.5f, .mute = true};
    const tape_track_t whole = {.level = 1.0f};
    n = tape_take_begin(t, &from, &max) == TAPE_OK ? tape_bounce(t, 1, 1 | 4, 0, from, 100000, &whole) : -1;
    check(n == TAPE_OK && !tape_clip_at(t, 0, 50000) && !tape_clip_at(t, 2, 50000) && tape_clip_at(t, 1, 50000) && tape_clip_at(t, 0, 200000) &&
          t->track[1].level == 1.0f && !t->track[1].mute, "tracks mixed onto one: empty there, and its mixer is set");
    check(tape_undo(t) == TAPE_OK && t->track[1].level == 0.3f && t->track[1].mute && t->track[1].pan == 0.5f && tape_clip_at(t, 0, 50000), "undo: the mixer too");
    check(tape_redo(t) == TAPE_OK && t->track[1].level == 1.0f && !t->track[1].mute, "and redo");
    t->track[1].level = 0.8f;
    check(tape_undo(t) == TAPE_OK && t->track[1].level == 0.8f && !t->track[1].mute, "a level turned since then stays");
    // what is held lives longer than the steps it came from
    check(tape_lift(t, 0, 10000, 15000, false) == TAPE_OK, "a copy");
    for (int i = 0; i < 40; i++) if (record(t, i % 4, 0, 120 * TAPE_RATE, 10 + i % 3, NULL) != TAPE_OK) { check(0, "takes one over the other"); break; }
    static int16_t x[5000];
    UINT br = 0;
    f_lseek(&t->pool, (FSIZE_t)a * 2);
    f_read(&t->pool, x, sizeof(x), &br);
    bool same = br == sizeof(x) && t->held->clip[0].from == a;
    for (int i = 0; i < 5000; i++) same = same && x[i] == sound(a + i, 1);
    check(same, "40 takes later, more than the pool has room for, its recording is still there");
    tape_close(t);
    remove_tape("EDIT");
    f_unlink("/TAPE");
}

// ---- power cuts. op: 0 a take, 1 undo, 2 the mixer saved, 3 a tape made
static const char *const op_name[] = {"a take", "an undo", "the mixer saved", "a tape made", "two takes and the list saved after them", "a part dropped"};
static tape_err_t run(int op, tape_t *t, tape_t **made)
{
    if (op == 0) return record(t, 1, 30000, 50000, 99, NULL);
    if (op == 1) return tape_undo(t);
    if (op == 2) return t->track[2].pan = 0.5f, tape_save(t);
    if (op == 5) return tape_lift(t, 2, 6000, 40000, false) == TAPE_OK ? tape_drop(t, 1, 30000) : TAPE_NOTHING;
    if (op == 4)
    {
        t->later = true;
        tape_err_t e = record(t, 1, 30000, 50000, 99, NULL);
        if (e == TAPE_OK) e = record(t, 1, 60000, 30000, 98, NULL);
        t->later = false;
        return e == TAPE_OK ? tape_save(t) : e;
    }
    return tape_make(made, "NEW");
}

static void test_cuts(int op)
{
    char msg[200];
    tape_t *t = NULL, *made = NULL;
    if (tape_open(&t, "CUT") != TAPE_OK) { check(0, "opening CUT"); return; }
    // (undo is in memory only: a step to take back)
    if (record(t, 0, 10000, 70000, 50 + op, NULL) != TAPE_OK) check(0, "a take before");
    // what is heard before and after, without a cut
    const uint64_t old = heard(t);
    n_log = 0;
    writes = 0;
    if (run(op, t, &made) != TAPE_OK) check(0, "without a cut");
    const int steps = writes;
    const uint64_t new = heard(t);
    tape_close(made);
    tape_close(t);
    take_back();
    int kept = 0, done = 0, bad = 0;
    for (int at = 0; at < steps; at++)
    {
        n_log = -1;
        t = made = NULL;
        if (tape_open(&t, "CUT") != TAPE_OK) { bad++; break; }
        if (op == 1)        // the step to undo again: the same take
        {
            tape_list_t *l = &t->list[0];
            t->list[1] = *l;
            l->n = 0;
            for (int i = 0; i < t->list[1].n; i++)
                if (t->list[1].clip[i].from != 0) l->clip[l->n++] = t->list[1].clip[i];
            t->now = t->last = 1;
        }
        n_log = 0;
        const uint64_t undone = op == 1 ? (t->now = 0, heard(t)) : new;
        if (op == 1) t->now = 1;
        power = at;
        const tape_err_t e = run(op, t, &made);
        const int was_cut = power == -2;
        restart();
        tape_close(made);
        tape_close(t);
        if (!was_cut || (e == TAPE_OK && op != 3)) bad++;       // (an error must be told)
        t = NULL;
        if (tape_open(&t, "CUT") != TAPE_OK || t->dropped) bad++;
        else
        {
            const uint64_t h = heard(t);
            const int is_new = op == 2 ? t->track[2].pan == 0.5f : h == undone && op != 3;
            if (op == 2 || op == 3 ? h != old : h != old && h != undone) bad++;
            else if (is_new) done++;
            else kept++;
            // and it goes on: the next take is saved
            if (record(t, 3, 0, 5000, 7, NULL) != TAPE_OK) bad++;
        }
        tape_close(t);
        if (op == 3)
        {
            tape_err_t o = tape_open(&made, "NEW");
            if (o == TAPE_OK) done++, kept--;
            else if (o != TAPE_NONE || tape_make(&made, "NEW") != TAPE_OK) bad++;
            tape_close(made);
        }
        take_back();
    }
    n_log = -1;
    snprintf(msg, sizeof(msg), "power cut at each of the %d writes of %s: before %d, after %d, wrong %d", steps, op_name[op], kept, done, bad);
    check(steps > 3 && kept > 0 && (done > 0 || op == 0 || op == 3) && !bad, msg);
}

// ---- cards with little room
static DWORD free_clusters(void)
{
    DWORD n = 0;
    FATFS *f;
    f_getfree("", &n, &f);
    return n;
}
static void fill(const char *path, FSIZE_t bytes)
{
    FIL f;
    fs.last_clst = 0xFFFFFFFF;      // (as tape.c, or f_expand misses the largest piece)
    if (f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK || f_expand(&f, bytes, 1) != FR_OK) check(0, "filling the card");
    f_close(&f);
}

static void test_room(void)
{
    char msg[160], p[32];
    tape_t *t;
    const FSIZE_t cl = (FSIZE_t)fs.csize * 512;
    const uint32_t before = free_clusters();
    const FSIZE_t whole = before * cl, five = (FSIZE_t)300 * TAPE_RATE * 2;
    fill("/BIG", whole - 3 * five);
    tape_err_t e = tape_make(&t, "SMALL");
    const uint32_t s = e == TAPE_OK ? t->pool_len / TAPE_RATE : 0;
    snprintf(msg, sizeof(msg), "room for 15 minutes less what must stay free: a pool of %u s (%d)", (unsigned)s, e);
    check(e == TAPE_OK && s == 600, msg);
    check(e == TAPE_OK && record(t, 0, 0, 30000, 1, NULL) == TAPE_OK, "and it records");
    if (e == TAPE_OK) tape_close(t);
    remove_tape("SMALL");
    f_unlink("/BIG");
    f_unlink("/TAPE");      // (only if it is empty)

    fill("/BIG", whole - five / 2);
    const uint32_t left = free_clusters();
    e = tape_make(&t, "NOROOM");
    check(e == TAPE_NO_ROOM && t == NULL && free_clusters() + 1 >= left && tape_open(&t, "NOROOM") == TAPE_NONE,
          "not enough for 5 minutes: no tape, and nothing left behind");
    f_unlink("/BIG");

    // in pieces: 40 files, every other one gone; 6 minutes in one piece at the most
    const FSIZE_t piece = whole / 41 / cl * cl;
    for (int i = 0; i < 40; i++) snprintf(p, sizeof(p), "/P%d", i), fill(p, piece);
    for (int i = 0; i < 40; i += 2) snprintf(p, sizeof(p), "/P%d", i), f_unlink(p);
    e = tape_make(&t, "PIECES");
    check(piece < five ? e == TAPE_NO_ROOM : e == TAPE_OK, piece < five ? "much room, but in pieces: no tape" : "a pool in one of the pieces");
    if (e == TAPE_OK) tape_close(t);
    remove_tape("PIECES");
    f_unlink("/P1"), f_unlink("/P3");       // now one of five pieces
    e = tape_make(&t, "PIECES");
    check(e == TAPE_OK && t->pool.cltbl && t->pool.cltbl[0] == 4 && t->pool_len >= 300 * TAPE_RATE, "one piece large enough: there, and in one");
    if (e == TAPE_OK) tape_close(t);
    remove_tape("PIECES");
    for (int i = 5; i < 40; i += 2) snprintf(p, sizeof(p), "/P%d", i), f_unlink(p);
    f_unlink("/TAPE");
    snprintf(msg, sizeof(msg), "all room is back (%u of %u clusters)", (unsigned)free_clusters(), (unsigned)before);
    check(free_clusters() + 1 >= before, msg);
}

// ---- damaged files, names, limits
static void put(const char *path, const char *text)
{
    FIL f;
    UINT n;
    f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE);
    f_write(&f, text, strlen(text), &n);
    f_close(&f);
}

static void test_damage(void)
{
    tape_t *t;
    uint32_t from;
    check(tape_open(&t, "../X") == TAPE_NAME && tape_make(&t, "") == TAPE_NAME && tape_make(&t, "A/B") == TAPE_NAME &&
          tape_make(&t, "ABCDEFGHIJKLMNOPQRSTUVWXYZ1234567") == TAPE_NAME && tape_open(&t, "NOTHERE") == TAPE_NONE, "names");
    check(tape_make(&t, "BAD") == TAPE_OK, "a tape");
    t->bpm = 93.5f;
    t->track[1] = (tape_track_t){.level = 0.25f, .pan = -0.75f, .mute = true};
    t->loop_in = 44100, t->loop_out = 88200, t->loop = true;
    check(tape_save(t) == TAPE_OK, "saved");
    tape_close(t);
    tape_t *again;
    check(tape_make(&again, "BAD") == TAPE_EXISTS, "one of that name is not made over");
    check(tape_open(&t, "BAD") == TAPE_OK && t->bpm == 93.5f && t->track[1].level == 0.25f && t->track[1].pan == -0.75f &&
          t->track[1].mute && !t->track[0].mute && t->loop && t->loop_in == 44100 && t->loop_out == 88200, "bpm, mixer and loop come back");
    tape_close(t);
    put("/TAPE/BAD/TAPE.JSN", "{\"bpm\":-5,\"loop\":true,\"loop_in\":9,\"loop_out\":3,\"tracks\":[{\"level\":7,\"clips\":["
        "[0,0,1000],[500,5000,1000],[2000,4294967295,10],[3000,0,0],[15875999,0,2],[4000,-1,5],[5000,1,\"x\"],[6000],7,null,"
        "[1e99,0,5],[1000,9000,500]]},5,{\"clips\":3},{},{\"clips\":[[0,0,5]]}]}");
    check(tape_open(&t, "BAD") == TAPE_OK && t->list[0].n == 2 && t->dropped == 10 && t->bpm == 120.0f && !t->loop && t->track[0].level == 1.0f &&
          tape_find(t, 0, 1200, 99999, &from) == 300 && from == 9200 && tape_find(t, 0, 1500, 7, &from) == 7 && from == TAPE_SILENCE,
          "clips outside the tape or the pool, or over another, are left out");
    if (t) tape_close(t);
    put("/TAPE/BAD/TAPE.JSN", "{\"bpm\":120,\"tra");
    check(tape_open(&t, "BAD") == TAPE_DAMAGED && t == NULL, "half a TAPE.JSN: said, and left alone");
    f_unlink("/TAPE/BAD/TAPE.JSN");
    check(tape_open(&t, "BAD") == TAPE_DAMAGED && tape_make(&t, "BAD") == TAPE_EXISTS, "none: its recordings are not made over either");
    remove_tape("BAD");

    // as many clips as there can be: refused before anything is recorded, and all of them saved
    check(tape_make(&t, "MANY") == TAPE_OK, "a tape");
    uint32_t max;
    int n = 0;
    tape_err_t e;
    while ((e = tape_take_begin(t, &from, &max)) == TAPE_OK && n < 2000) tape_take_end(t, n % 4, 20000 * (uint32_t)n, from, 1000), n++;
    const int clips = t->list[t->now].n;
    tape_close(t);
    check(e == TAPE_TOO_MANY && n == TAPE_CLIPS - 1 && tape_open(&t, "MANY") == TAPE_OK && t->list[0].n == clips && t->dropped == 0,
          "511 clips, then a refusal; all come back");
    if (t) tape_close(t);
    remove_tape("MANY");
}

// the card fails just as a file is closed: it must not stay locked
static void test_close(void)
{
    FIL f;
    UINT n;
    char b[8] = "";
    check(f_open(&f, "/A.TMP", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK && f_write(&f, "hello", 5, &n) == FR_OK, "a file written");
    power = -2;
    back_after = 3;
    check(close_file(&f) == FR_OK && back_after == 0, "closed at the fourth attempt");
    check(f_open(&f, "/A.TMP", FA_READ) == FR_OK && f_read(&f, b, 8, &n) == FR_OK && n == 5 && strcmp(b, "hello") == 0, "all of it is there");
    check(close_file(&f) == FR_OK && f_unlink("/A.TMP") == FR_OK, "and it can go");
}

static int config_is(const char *path, const char *text)
{
    char b[4096] = "";
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fread(b, 1, sizeof(b) - 1, f);
    fclose(f);
    return strcmp(b, text) == 0;
}

// at start-up: a failed read of the settings does not cost them
static void test_config(void)
{
    const char *const mine = "{\"mine\": 1}";
    struct stat st;
    check(writeJSONFile("/sdcard/CONFIG.JSN", mine), "settings on the card");
    bad_reads = 2;
    checkSDStructure();
    check(config_is("/sdcard/CONFIG.JSN", mine) && stat("/sdcard/CONFIG.BAD", &st) != 0, "two failed reads: kept");
    bad_reads = 100;
    checkSDStructure();
    bad_reads = 0;
    check(stat("/sdcard/CONFIG.JSN", &st) == 0 && st.st_size > 50 && config_is("/sdcard/CONFIG.BAD", mine), "settings that make no sense: new ones, the old ones aside");
}

int main(void)
{
    // (in memory: the card's syncs would take most of the time)
    char img[] = "/dev/shm/tape-test-XXXXXX";
    const int fd = mkstemp(img);
    if (fd < 0) { perror(img); return 1; }
    close(fd);
    unlink(img);
    if (sim_sd_open(img, 1024) != 0) return 1;
    unlink(img);
    restart();
    test_random(1);
    test_random(2);
    test_edits();
    test_pairs();
    tape_t *t;
    check(tape_make(&t, "CUT") == TAPE_OK && t->pool_len >= TAPE_POOL_MAX_S * TAPE_RATE, "a tape for the power cuts, 30 minutes");
    check(record(t, 1, 0, 100000, 1, NULL) == TAPE_OK && record(t, 2, 5000, 60000, 2, NULL) == TAPE_OK, "two takes on it");
    tape_close(t);
    for (int op = 0; op < 6; op++) test_cuts(op);
    remove_tape("CUT");
    f_unlink("/TAPE");
    test_room();
    test_damage();
    test_close();
    test_config();
    printf("%d failed\n", failed);
    return failed != 0;
}
