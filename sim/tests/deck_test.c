// The tape's playing and recording (components/audio/tape_deck.c): this test is the audio task, faster than
// real time; the card is an image with the firmware's FatFS that can be slow or fail. What was recorded is
// compared with what is played, sample by sample.
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <unistd.h>
#include <sys/prctl.h>
#include "ff.h"
#include "diskio.h"
#include "sdcard_sim.h"
#include "tape_deck.h"

bool initBank(char *fileName) { (void)fileName; return true; }
int validateConfig() { return 0; }
void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...) { (void)level; (void)tag; (void)format; }
int64_t esp_timer_get_time(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
size_t heap_caps_get_free_size(uint32_t caps) { (void)caps; return 0; }
static atomic_int voices_need;          // the sample voices want the card before 1: a write, 2: a read too
bool audioReadersShort(bool write) { return atomic_load(&voices_need) >= (write ? 1 : 2); }
static atomic_bool voices_sound;         // a voice plays a sample
bool audioVoicesRead(void) { return atomic_load(&voices_sound); }
static bool more_ahead;
void audioReadAhead(bool tape) { more_ahead = tape; }

static int failed;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok   " : "FAIL ", what);
    if (!ok) failed++;
}

static atomic_int slow_us, no_write;
static atomic_int bad_reads, bad_writes;        // as many of the next ones fail
static bool fails(atomic_int *n)
{
    int x = atomic_load(n);
    while (x > 0 && !atomic_compare_exchange_weak(n, &x, x - 1)) ;
    return x > 0;
}
DRESULT __real_ff_disk_write(BYTE d, const BYTE *b, LBA_t at, UINT n);
DRESULT __wrap_ff_disk_write(BYTE d, const BYTE *b, LBA_t at, UINT n)
{
    if (atomic_load(&slow_us)) usleep(atomic_load(&slow_us));
    return atomic_load(&no_write) || fails(&bad_writes) ? RES_ERROR : __real_ff_disk_write(d, b, at, n);
}
DRESULT __real_ff_disk_read(BYTE d, BYTE *b, LBA_t at, UINT n);
DRESULT __wrap_ff_disk_read(BYTE d, BYTE *b, LBA_t at, UINT n)
{
    if (atomic_load(&slow_us)) usleep(atomic_load(&slow_us));
    return fails(&bad_reads) ? RES_ERROR : __real_ff_disk_read(d, b, at, n);
}

// ---- the audio task
#define N 32
static float out[2 * N], mix_in[2 * N];
static int32_t codec[2 * N];
static uint32_t now;                    // blocks so far
static bool beat;
static int trig;                        // DECK_AT_TRIG*: in the next block
static int trouble;                     // in every so many blocks the card fails once or twice
static bool as_module;                  // at the module's speed throughout: how much is in hand is what is looked at
static int in_late;                     // the input comes this many samples late
static deck_status_t st;

// a signal without jumps, another for each id
static float sig(uint32_t i, int id) { return 0.4f * sinf(i * (0.02f + 0.003f * (id % 17))) + 0.2f * sinf(i * 0.0011f * (1 + id % 5)); }
static int id_now;
static bool quiet;                      // voice 2 plays nothing
static int wide;                        // the right side is another signal: its id is so much higher
static uint32_t heard_at;               // the tape's place the last block was played from
static float jump, last_l;              // the largest step between two samples heard

static void block(void)
{
    float v0[2 * N], v1[2 * N];
    deck_status(&st);
    heard_at = st.pos;
    for (int i = 0; i < N; i++)
    {
        const uint32_t p = now * N + i;
        mix_in[2 * i] = sig(p, id_now);
        mix_in[2 * i + 1] = sig(p, id_now + wide);
        codec[2 * i] = (int32_t)(sig(p - in_late, id_now) * 32768.0f) << 16;
        codec[2 * i + 1] = (int32_t)(sig(p - in_late, id_now + wide) * 32768.0f) << 16;
        v0[2 * i] = sig(p, id_now + 1);
        v0[2 * i + 1] = sig(p, id_now + 1 + wide);
        v1[2 * i] = v1[2 * i + 1] = quiet ? 0.0f : sig(p, id_now + 2);
    }
    const int wants = deck_wants();
    float *const voice[2] = {wants >> DECK_SRC_VOICE1 & 1 ? v0 : NULL, wants >> DECK_SRC_VOICE2 & 1 ? v1 : NULL};
    memcpy(out, mix_in, sizeof(out));
    if (trouble && now % trouble == 0) atomic_store(now / trouble & 4 ? &bad_writes : &bad_reads, 1 + (now / trouble & 1));
    deck_block(out, wants >> DECK_SRC_INPUT & 1 ? codec : NULL, voice, 2 * N, beat | trig);
    trig = 0;
    for (int i = 0; i < 2 * N; i++) out[i] -= mix_in[i];        // (the tape alone)
    for (int i = 0; i < N; i++)
    {
        const float d = fabsf(out[2 * i] - last_l);
        if (d > jump) jump = d;
        last_l = out[2 * i];
    }
    now++;
    deck_status(&st);
    // 18 times as fast as the module, but at its speed just after a start (0.37 s is in hand then, and the reader may need
    // some ms to go on) and while little is in hand: how fast this computer is, is not what is tested
    static int since;                   // blocks since it started
    since = st.playing ? since + 1 : 0;
    const bool pace = (st.playing && (since < 60 || as_module)) || deck_runs_low();
    usleep(pace && !atomic_load(&slow_us) && !atomic_load(&no_write) ? 725 : 40);
}
static void show(const char *at)
{
    printf("      %s: playing %d recording %d pos %u err %s clips %d undo %d dry %u cut %u open %d\n", at, st.playing, st.recording,
           (unsigned)st.pos, deck_err_name(st.err), st.clips, st.undo, (unsigned)st.dry, (unsigned)st.cut_short, st.open);
}
static void blocks(int n) { while (n-- > 0) block(); }
static bool settle(void)                // requests and the end of a take done
{
    for (int i = 0; i < 60000; i++)
    {
        block();
        if (!st.busy) return true;
    }
    return false;
}

// ---- what should be on the tape
#define ROOM (12 * TAPE_RATE)
typedef struct { int16_t s[DECK_TRACKS][ROOM]; uint8_t edge[DECK_TRACKS][ROOM], on[DECK_TRACKS][ROOM]; } model_t;     // on: something is recorded there
static model_t m, before;
static void edge(int k, uint32_t at)     // (the old level dies away)
{
    for (int i = 0; i < 128; i++) if ((int)at + i >= 0 && at + i < ROOM) m.edge[k][at + i] = 1;
}

// records n blocks from the tape's place `at` on, into the tape and the model
static void take(int k, deck_src_t src, uint32_t at, int n, int id, bool punch)
{
    before = m;
    id_now = id;
    deck_target(k, src);
    deck_seek(at);
    settle();
    if (!punch) deck_record(true);
    deck_play(true);
    if (punch) { blocks(300); deck_record(true); }
    int got = 0;
    while (got < n)
    {
        const uint32_t p0 = now * N;
        block();
        if (!st.recording) { if (now % 100000 == 0) break; continue; }
        if (got == 0) edge(k, heard_at);
        if (got == 0 && wide) edge(k + 1, heard_at);
        for (int i = 0; i < N; i++)
            if (heard_at + i < ROOM)
            {
                m.s[k][heard_at + i] = lrintf(sig(p0 + i, src == DECK_SRC_VOICE1 ? id + 1 : src == DECK_SRC_VOICE2 ? id + 2 : id) * 32768.0f);
                m.on[k][heard_at + i] = 1;
                if (got) m.edge[k][heard_at + i] = got * N + i < 128;
                if (!wide) continue;
                m.s[k + 1][heard_at + i] = lrintf(sig(p0 + i, (src == DECK_SRC_VOICE1 ? id + 1 : id) + wide) * 32768.0f);
                m.on[k + 1][heard_at + i] = 1;
                if (got) m.edge[k + 1][heard_at + i] = got * N + i < 128;
            }
        got++;
    }
    deck_record(false);
    block();
    edge(k, heard_at);
    if (wide) edge(k + 1, heard_at);
    if (punch) blocks(300);
    deck_play(false);
    settle();
}

// plays from the start: the largest difference from the model away from the cuts, over both tracks
static uint32_t now_ms(void) { return esp_timer_get_time() / 1000; }
// the take has its place on the tape
static void until_put_away(void)
{
    for (int i = 0; i < 60000 && (st.recording || st.busy); i++) block();
}
// the card's TAPE.JSN, as one number
static uint32_t card_list(void)
{
    static FIL f;
    static char b[8192];
    UINT n = 0;
    uint32_t h = 2166136261u;
    if (f_open(&f, "/TAPE/ONE/TAPE.JSN", FA_READ) != FR_OK) return 0;
    f_read(&f, b, sizeof(b), &n);
    f_close(&f);
    for (UINT i = 0; i < n; i++) h = (h ^ (uint8_t)b[i]) * 16777619u;
    return h;
}

// Lift, copy and drop in the model
static struct { model_t m; uint32_t len; bool all; } held;
static void model_lift(int track, uint32_t in, uint32_t out, bool cut)      // track -1: all
{
    memset(&held, 0, sizeof(held));
    held.len = out - in;
    held.all = track < 0;
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        if (track >= 0 && k != track) continue;
        const int to = held.all ? k : 0;
        memcpy(held.m.s[to], &m.s[k][in], held.len * 2);
        memcpy(held.m.edge[to], &m.edge[k][in], held.len);
        memcpy(held.m.on[to], &m.on[k][in], held.len);
        if (!cut) continue;
        memset(&m.s[k][in], 0, held.len * 2);
        memset(&m.on[k][in], 0, held.len);
        edge(k, in);
        edge(k, out);
    }
}
static void model_drop(int track, uint32_t at)
{
    const uint32_t n = held.len < ROOM - at ? held.len : ROOM - at;
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        const int to = held.all ? k : track;
        if (!memchr(held.m.on[k], 1, held.len)) continue;
        memcpy(&m.s[to][at], held.m.s[k], n * 2);
        memcpy(&m.edge[to][at], held.m.edge[k], n);
        memcpy(&m.on[to][at], held.m.on[k], n);
        edge(to, at);
        edge(to, at + n);
    }
}

// whether track k is heard on this side
static bool on_side(int k, int side) { return !(st.stereo >> (k >> 1) & 1) || (k & 1) == side; }
static int wrong, wrong_side;           // samples; the last one's sides
static uint32_t wrong_from, wrong_to;
static bool by_mixer;                   // compare: the tracks at their levels (else all are at 100 %)
static float compare(void)
{
    float worst = 0.0f;
    wrong = 0;
    deck_seek(0);
    settle();
    deck_play(true);
    while (st.pos < ROOM - N)
    {
        block();
        if (!st.playing || heard_at < 256) continue;
        for (int i = 0; i < N; i++)
        {
            const uint32_t p = heard_at + i;
            if (p >= ROOM) break;
            bool skip = false;
            float want[2] = {0.0f, 0.0f};
            for (int k = 0; k < DECK_TRACKS; k++)
            {
                const float x = m.s[k][p] / 32768.0f * (!by_mixer ? 1.0f : st.mix[k].mute ? 0.0f : st.mix[k].level);
                skip |= m.edge[k][p];
                for (int side = 0; side < 2; side++) if (on_side(k, side)) want[side] += x;
            }
            if (skip) continue;
            const float d = fmaxf(fabsf(out[2 * i] - want[0]), fabsf(out[2 * i + 1] - want[1]));
            if (d > worst) worst = d;
            if (d > 0.0002f && !wrong++) wrong_from = p;
            if (d > 0.0002f) wrong_to = p, wrong_side = fabsf(out[2 * i] - want[0]) > 0.0002f | (fabsf(out[2 * i + 1] - want[1]) > 0.0002f) << 1;
        }
    }
    deck_play(false);
    settle();
    return worst;
}
// n blocks as it plays, jumps too: whether they are what the model has where the tape is. The last jump: jumped_from, jumped_to
static uint32_t jumped_from, jumped_to;
static float follow_level = 1.0f;       // as loud as this
static int jumps;
static bool follows(int n)
{
    static uint32_t next;
    uint32_t since = 0;                 // samples since a jump
    bool good = true;
    for (int b = 0; b < n; b++)
    {
        block();
        if (!st.playing) { since = 0; continue; }
        if (heard_at != next && b) jumped_from = next, jumped_to = heard_at, jumps++, since = 0;
        next = heard_at + N;
        for (int i = 0; i < N; i++, since++)
        {
            const uint32_t p = heard_at + i;
            bool skip = since < 256 || p >= ROOM;
            float want = 0.0f;
            for (int k = 0; k < DECK_TRACKS && !skip; k++) skip |= m.edge[k][p], want += m.s[k][p] / 32768.0f;
            if (!skip && fabsf(out[2 * i] - want * follow_level) > 0.0002f) good = false;
        }
    }
    return good;
}
// as long as the tape is before `place` (or behind it: until it comes round)
static bool run_to(uint32_t place)
{
    bool good = true;
    for (int i = 0; i < 40000 && st.pos != place; i++) good = follows(1) && good;
    return good && st.pos == place;
}
static bool same(const char *what)
{
    const float d = compare();
    char t[200];
    snprintf(t, sizeof(t), "%s (off by %.6f at most, %d samples; dry %u)", what, d, wrong, (unsigned)st.dry);
    check(d < 0.0002f && st.dry == 0, t);
    if (wrong) printf("      from %u to %u, sides %d\n", (unsigned)wrong_from, (unsigned)wrong_to, wrong_side);
    return d < 0.0002f;
}

// The sends (a test of its own: deck-test sends): what deck_send has is what is heard of the track, times its send
static float send_off, send_most;
static int send_blocks;
static void send_check(int which, uint32_t from, float a0, float a1, float a2)     // of tracks 1, 2 and the pair 3+4
{
    char t[120];
    send_off = send_most = 0.0f;
    send_blocks = 0;
    deck_seek(from);
    settle();
    deck_play(true);
    blocks(60);                                 // (it starts, the gains are there)
    for (int b = 0; b < 300; b++)
    {
        block();
        const float *const s = deck_send(which);
        const bool mono = which == TAPE_SEND_CHORUS;
        if (s) send_blocks++;
        for (int i = 0; i < N; i++)
        {
            const uint32_t p = heard_at + i;
            if (m.edge[0][p] || m.edge[1][p] || m.edge[2][p] || m.edge[3][p]) continue;
            const float l = (m.s[0][p] * a0 + m.s[1][p] * a1 + m.s[2][p] * a2) / 32768.0f, r = (m.s[0][p] * a0 + m.s[1][p] * a1 + m.s[3][p] * a2) / 32768.0f;
            if (mono) send_off = fmaxf(send_off, fabsf((s ? s[i] : 0.0f) - 0.5f * (l + r)));
            else send_off = fmaxf(send_off, fmaxf(fabsf((s ? s[2 * i] : 0.0f) - l), fabsf((s ? s[2 * i + 1] : 0.0f) - r)));
            send_most = fmaxf(send_most, fabsf(l));
        }
    }
    deck_play(false);
    settle();
    snprintf(t, sizeof(t), "%s: %.2f, %.2f and %.2f of the tracks (off by %.6f, up to %.2f, %d blocks)", which == TAPE_SEND_DELAY ? "delay" : which == TAPE_SEND_CHORUS ? "chorus" : "reverb", a0, a1, a2, send_off, send_most, send_blocks);
    check(send_off < 0.0002f && (a0 + a1 + a2 == 0.0f ? send_blocks == 0 : send_blocks == 300 && send_most > 0.02f), t);
}
static void sends(void)
{
    deck_open("SENDS", true);
    settle();
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    deck_stereo(2);
    settle();
    take(0, DECK_SRC_VOICE1, 3200, 4000, 3, false);
    take(1, DECK_SRC_MIX, 3200, 4000, 7, true);
    wide = 40;
    take(2, DECK_SRC_MIX, 3200, 4000, 11, true);
    wide = 0;
    same("three takes, one in stereo");
    send_check(TAPE_SEND_DELAY, 8000, 0.0f, 0.0f, 0.0f);
    deck_sends(0, (const float[TAPE_SENDS]){0.5f, 0.0f});
    deck_sends(1, (const float[TAPE_SENDS]){0.0f, 0.25f});
    deck_sends(3, (const float[TAPE_SENDS]){1.0f, 0.1f, 0.6f});       // (the pair, by its second track)
    settle();
    check(st.mix[2].send[0] == 1.0f && st.mix[3].send[0] == 1.0f && st.mix[0].level == 1.0f, "the pair has one send for both sides");
    send_check(TAPE_SEND_DELAY, 8000, 0.5f, 0.0f, 1.0f);
    send_check(TAPE_SEND_REVERB, 8000, 0.0f, 0.25f, 0.1f);
    send_check(TAPE_SEND_CHORUS, 8000, 0.0f, 0.0f, 0.6f);
    same("what is heard is as it was");
    deck_mixer(0, 0.5f, 0.0f, false);
    deck_mixer(2, 1.0f, 0.0f, true);
    settle();
    check(st.mix[0].send[0] == 0.5f && st.mix[2].send[1] == 0.1f, "the mixer leaves the sends");
    send_check(TAPE_SEND_DELAY, 8000, 0.25f, 0.0f, 0.0f);       // after the level, nothing of a muted one
    deck_mixer(0, 1.0f, 0.0f, false);
    deck_mixer(2, 1.0f, 0.0f, false);
    settle();
    block();
    check(deck_send(TAPE_SEND_DELAY) == NULL, "nothing when it stands");
    deck_close();
    settle();
    deck_open("SENDS", false);
    settle();
    check(st.open && st.mix[0].send[0] == 0.5f && st.mix[1].send[1] == 0.25f && st.mix[2].send[0] == 1.0f && st.mix[3].send[1] == 0.1f, "saved with the tape");
    send_check(TAPE_SEND_DELAY, 8000, 0.5f, 0.0f, 1.0f);
    // the loop's crossfade is in the sends too
    deck_sends(0, (const float[TAPE_SENDS]){1.0f, 0.0f, 0.5f});
    deck_sends(2, (const float[TAPE_SENDS]){1.0f, 0.0f, 0.5f});
    deck_sends(1, (const float[TAPE_SENDS]){1.0f, 0.0f, 0.5f});
    deck_loop_fade(50);
    deck_loop(true, 20000, 20000 + 48000);
    settle();
    deck_seek(60000);
    settle();
    deck_play(true);
    blocks(60);
    float worst = 0.0f;
    for (int b = 0; b < 600; b++)
    {
        block();
        const float *const s = deck_send(TAPE_SEND_DELAY), *const c = deck_send(TAPE_SEND_CHORUS);
        for (int i = 0; i < N; i++) worst = fmaxf(worst, c ? fabsf(c[i] - 0.25f * (out[2 * i] + out[2 * i + 1])) : 9.0f);
        for (int i = 0; s && i < 2 * N; i++) worst = fmaxf(worst, fabsf(s[i] - out[i]));
        if (!s) worst = 9.0f;
    }
    deck_play(false);
    settle();
    char t[100];
    snprintf(t, sizeof(t), "all sent, over a loop's crossfade: the send is what is heard (off by %.6f)", worst);
    check(worst < 0.0002f, t);
    // a mix onto a track is dry, the track's own sends stay
    deck_loop(false, 0, 48000);
    deck_sends(1, (const float[TAPE_SENDS]){0.3f, 0.7f});
    settle();
    deck_mixdown(1);
    settle();
    check(st.err == TAPE_OK && fabsf(st.mix[1].send[1] - 0.7f) < 1e-6f && st.mix[1].level == 1.0f, "a mix onto track 2: its sends as they were");
    deck_undo();
    settle();
    check(fabsf(st.mix[1].send[1] - 0.7f) < 1e-6f && st.mix[1].send[0] == 0.3f, "undone: as well");
}

// Stereo pairs (a test of its own: deck-test pairs)
static void pairs(void)
{
    char t[160];
    deck_open("PAIR", true);
    settle();
    check(st.open && st.stereo == 0, "a new tape has four mono tracks");
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    const uint32_t all = st.pool_left;
    deck_stereo(1);
    settle();
    check(st.stereo == 1 && st.err == TAPE_OK && st.pool_left <= all / 2 && st.pool_left > 0, "tracks 1+2 a pair");
    wide = 40;
    take(0, DECK_SRC_VOICE1, 3200, 5000, 3, false);
    check(st.clips == 2 && st.undo == 1 && st.err == TAPE_OK, "a stereo take: two clips, one step");
    same("each side as it was recorded");
    take(0, DECK_SRC_MIX, 60000, 2000, 9, true);
    same("punched in while it plays, from the mix");
    in_late = 437;
    deck_input_delay(437);
    deck_target(1, DECK_SRC_INPUT);
    settle();
    check(st.track == 0, "track 2 chosen is the pair");
    take(0, DECK_SRC_INPUT, 200000, 3000, 6, true);
    in_late = 0;
    deck_input_delay(0);
    same("from the input");
    before = m;
    trouble = 700;
    take(0, DECK_SRC_MIX, 330000, 3000, 12, true);
    trouble = 0;
    atomic_store(&bad_reads, 0);
    atomic_store(&bad_writes, 0);
    settle();
    snprintf(t, sizeof(t), "with a card that fails now and then (%u faults, %u cut)", (unsigned)st.faults, (unsigned)st.cut_short);
    check(st.faults > 0 && st.cut_short == 0, t);
    same("whole all the same");
    wide = 0;
    take(2, DECK_SRC_VOICE2, 10000, 4000, 5, true);
    same("a mono track beside it");
    // on the tape again: added to, both sides
    {
        deck_add(true);
        wide = 40;
        static model_t old;
        old = m;
        for (int k = 0; k < 2; k++) memset(m.on[k], 0, ROOM);       // (now: what this take has)
        take(0, DECK_SRC_VOICE1, 20000, 1500, 20, true);
        deck_add(false);
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < ROOM; i++)
                if (m.on[k][i])
                {
                    const int x = m.s[k][i] + old.s[k][i];
                    m.s[k][i] = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
                    m.edge[k][i] |= old.edge[k][i];
                }
        same("a stereo take added to what is there");
        before = old;
    }
    // the edits
    deck_stereo(3);
    settle();
    check(st.stereo == 3 && st.err == TAPE_OK, "both pairs");
    deck_undo();
    settle();
    check(st.err == TAPE_OK, "undone");
    m = before;
    same("the added one is gone from both sides, track 3 now on the left only");
    enum { A = 48000, L = 48000, TO = 264000 };
    deck_loop_fade(0);
    deck_loop(true, A, A + L);
    settle();
    deck_edit(DECK_LIFT, DECK_LOOP, 1, 0);
    settle();
    check(st.err == TAPE_OK && st.held == L, "the loop lifted from the pair, by its second track");
    deck_loop(false, A, A + L);
    settle();
    deck_edit(DECK_DROP, DECK_LOOP, 2, TO);
    settle();
    check(st.err == TAPE_OK, "and dropped on the other");
    for (int k = 0; k < 2; k++)
    {
        memcpy(&m.s[k + 2][TO], &m.s[k][A], L * 2);
        memcpy(&m.on[k + 2][TO], &m.on[k][A], L);
        memcpy(&m.edge[k + 2][TO], &m.edge[k][A], L);
        memset(&m.s[k][A], 0, L * 2);
        memset(&m.on[k][A], 0, L);
        edge(k, A), edge(k, A + L), edge(k + 2, TO), edge(k + 2, TO + L);
    }
    same("each side in its place");
    // the mixer: the first one's is both's
    deck_mixer(1, 0.5f, 0.0f, false);
    settle();
    by_mixer = true;
    check(st.mix[0].level == 0.5f && st.mix[1].level == 0.5f && st.mix[2].level == 1.0f, "one level for the two");
    same("both sides at half");
    by_mixer = false;
    deck_mixer(0, 1.0f, 1.0f, false);
    deck_mixer(2, 1.0f, 0.0f, true);
    settle();
    deck_seek(4800);
    settle();
    deck_play(true);
    blocks(400);
    float l = 0.0f, r = 0.0f;
    for (int b = 0; b < 200; b++)
    {
        block();
        if (heard_at < 40000) for (int i = 0; i < N; i++) l = fmaxf(l, fabsf(out[2 * i])), r = fmaxf(r, fabsf(out[2 * i + 1]));
    }
    deck_play(false);
    settle();
    snprintf(t, sizeof(t), "the pan is the pair's balance: only the right side (%.2f, %.2f)", l, r);
    check(l == 0.0f && r > 0.2f, t);
    deck_mixer(0, 0.4f, 0.0f, false);
    deck_mixer(2, 0.4f, 0.0f, false);
    settle();
    // mixed onto a pair: in stereo, and the same to hear
    deck_mixdown(2);
    settle();
    check(st.err == TAPE_OK && st.mixed_track == 3 && st.clips == 2, "both pairs mixed onto 3+4: a clip for each side");
    for (int i = 0; i < ROOM; i++)
        for (int k = 0; k < 2; k++)
        {
            m.s[k + 2][i] = lrintf(0.4f * (m.s[k][i] + m.s[k + 2][i]));
            m.edge[k + 2][i] |= m.edge[k][i];
            m.on[k + 2][i] |= m.on[k][i];
            m.s[k][i] = m.edge[k][i] = m.on[k][i] = 0;
        }
    check(!st.mixed_cut, "nothing over full scale");
    same("it sounds the same, left and right");
    deck_close();
    settle();
    deck_open("PAIR", false);
    settle();
    check(st.open && st.stereo == 3 && st.clips == 2, "opened again: still two pairs");
    same("and the same sound");
    deck_stereo(0);
    settle();
    check(st.stereo == 0 && st.pool_left > 0, "four mono tracks again: nothing is lost");
    same("each side is a track of its own");
    wide = 0;
    take(1, DECK_SRC_MIX, 5000, 1000, 2, false);
    same("a mono take after that");
}

// (a test of its own: deck-test parts)
static void parts(void)
{
    deck_open("TWO", true);
    settle();
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    for (int k = 0; k < DECK_TRACKS; k++) take(k, k % 2 ? DECK_SRC_MIX : DECK_SRC_VOICE1, 3200 + 20000 * k / N * N, 5000 + 500 * k, 10 + 7 * k, false);
    srand(5);
    for (int i = 0; i < 14; i++) take(rand() % DECK_TRACKS, i % 2 ? DECK_SRC_MIX : DECK_SRC_VOICE1, rand() % (7 * TAPE_RATE), 300 + rand() % 1500, rand() % 100, false);
    same("18 takes");

    // ---- the loop to the next part, and the one before
    {
        enum { L = 64000, A = 64000 };
        for (int fade = 0; fade < 2; fade++)
        {
            char t[120];
            deck_loop_fade(0);
            deck_loop(true, A, A + L);
            deck_seek(A);
            settle();
            const uint32_t dry = st.dry;
            deck_play(true);
            bool ok = run_to(A + 20000 / N * N);
            jumps = 0;
            ok = ok && deck_part(1) && settle() && st.err == TAPE_OK && st.part_waits && st.loop_in == A + L && st.loop_out == A + 2 * L;
            ok = ok && run_to(A + L) && !jumps && run_to(A + 2 * L - N) && !jumps && !st.part_waits && follows(100) && jumps == 1 && jumped_to == A + L;
            check(ok && st.dry == dry, "the next part: the tape plays on into it, and it is the loop then");
            // two back at once: at the end of this pass
            ok = deck_part(-1) && settle() && deck_part(-1) && settle() && st.part_waits && st.loop_in == 0 && st.loop_out == L;
            jumps = 0;
            ok = ok && run_to(A + 2 * L - N) && !jumps && follows(100) && jumps == 1 && jumped_from == A + 2 * L && jumped_to == 0 && run_to(L - N) && follows(100) && jumps == 2 && jumped_to == 0;
            check(ok && st.dry == dry, "two parts back, asked for in one pass");
            ok = deck_part(-1) && settle() && st.err == TAPE_NOTHING && !st.part_waits && st.loop_in == 0;
            check(ok, "none before the tape's first");
            // there and back again: it stays
            jumps = 0;
            ok = deck_part(1) && settle() && deck_part(-1) && settle() && !st.part_waits && run_to(L - N) && follows(100) && jumps == 1 && jumped_to == 0;
            check(ok && st.dry == dry, "on and back again in one pass: the same loop");
            // too late for this pass
            ok = run_to(L - 1600) && deck_part(1) && settle() && st.err == TAPE_OK && st.part_waits && st.pos < 9600;
            jumps = 0;
            ok = ok && run_to(L) && !jumps && follows(100) && !jumps && !st.part_waits;
            check(ok && st.dry == dry, "asked for just before the end: one pass later");
            // another loop while a part waits
            ok = run_to(L + 9600) && deck_part(1) && settle() && st.part_waits;
            deck_loop(true, 32000, 96000);
            jumps = 0;
            ok = settle() && !st.part_waits && run_to(96000 - N) && !jumps && follows(100) && jumps == 1 && jumped_to == 32000;
            check(ok && st.dry == dry, "a loop set while a part waits is there at once");
            // stopped while it waits, and on
            deck_part(1);
            settle();
            deck_play(false);
            settle();
            blocks(200);
            const uint32_t at0 = st.pos;
            deck_play(true);
            block();
            jumps = 0;
            ok = st.part_waits && at0 < 96000 && run_to(96000) && !jumps && run_to(160000 - N) && !jumps && follows(100) && jumps == 1 && jumped_to == 96000;
            check(ok && st.dry == dry, "stopped while it waits and started again: it still waits");
            deck_part(-1);
            settle();
            deck_play(false);
            settle();
            blocks(200);
            deck_seek(40000);
            settle();
            ok = !st.part_waits && st.pos == 40000 && st.loop_in == 32000;
            deck_play(true);
            jumps = 0;
            ok = ok && run_to(96000 - N) && !jumps && follows(100) && jumps == 1 && jumped_to == 32000;
            check(ok && st.dry == dry, "a seek meanwhile: it is there");
            deck_play(false);
            settle();
            blocks(200);
            ok = deck_part(1) && settle() && st.pos == 96000 && st.loop_in == 96000 && !st.part_waits;
            check(ok, "the tape stands: it goes to the part's start");
            deck_loop(false, 0, L);
            settle();
            ok = deck_part(1) && settle() && st.err == TAPE_NOTHING;
            check(ok, "without a loop: nothing");
            if (fade) break;
            // with a fade, quick changes for a while: no click, no gap
            deck_loop_fade(50);
            deck_loop(true, A, A + L);
            deck_seek(A);
            settle();
            deck_play(true);
            blocks(100);
            jump = 0.0f;
            bool inside = true;
            uint32_t gaps = 0;
            float step = 0.0f;
            for (int i = 0; i < 100; i++)
            {
                // (from 60 on a slow card now and then, for this fast test too slow: gaps, but the moment is not missed)
                if (i == 60) gaps = st.dry - dry, step = jump;
                atomic_store(&slow_us, i > 60 && i % 10 == 5 ? 9000 : 0);
                deck_part(i % 6 < 3 ? 1 : -1);
                blocks(rand() % 900);
                if (st.pos >= 4 * L + A) inside = false;
            }
            atomic_store(&slow_us, 0);
            settle();
            snprintf(t, sizeof(t), "100 changes at any time, with a fade: the largest step %.3f, dry %u", step, (unsigned)gaps);
            blocks(2 * L / N);
            check(inside && step < 0.25f && gaps == 0 && st.playing && (st.pos >= st.loop_in && st.pos < st.loop_out) && st.loop_out - st.loop_in == L, t);
            deck_play(false);
            settle();
        }
        deck_loop_fade(0);
        deck_open("TWO", false);          // (the slow card's gaps are counted from here on)
        settle();
        // a take that goes on into the next part
        deck_loop(true, A, A + L);
        deck_seek(A);
        settle();
        id_now = 33;
        deck_target(1, DECK_SRC_MIX);
        deck_record(true);
        deck_play(true);
        int got = 0;
        bool asked = false;
        for (int i = 0; i < 40000 && !(asked && st.pos >= A + 2 * L - 3200); i++)
        {
            const uint32_t p0 = now * N;
            block();
            if (!st.recording) continue;
            if (!got++) edge(1, heard_at);
            for (int j = 0; j < N; j++) m.s[1][heard_at + j] = lrintf(sig(p0 + j, 33) * 32768.0f), m.edge[1][heard_at + j] = (got - 1) * N + j < 128, m.on[1][heard_at + j] = 1;
            if (!asked && st.pos > A + 20000) asked = deck_part(1);
        }
        deck_record(false);
        block();
        edge(1, heard_at);
        until_put_away();
        deck_play(false);
        settle();
        const int clips = st.clips;
        check(asked && got == (2 * L - 3200) / N && clips > 0 && st.cut_short == 0, "a take across the loop's end, into the next part");
        deck_loop(false, A, A + L);
        settle();
        same("it is on the tape in one piece");

        // ---- another name, while it plays
        deck_seek(0);
        settle();
        deck_play(true);
        bool ok = follows(400) && deck_rename("Verse-1") && settle() && st.err == TAPE_OK && !strcmp(st.name, "Verse-1") && follows(400);
        check(ok, "renamed while it plays");
        const int undos = st.undo;
        ok = deck_rename("VERSE-1") && settle() && st.err == TAPE_OK && !strcmp(st.name, "VERSE-1");
        ok = deck_rename("not/this") && settle() && st.err == TAPE_NAME && ok;
        ok = deck_rename("") && settle() && st.err == TAPE_NAME && ok;
        f_mkdir("/TAPE/THERE");
        ok = deck_rename("there") && settle() && st.err == TAPE_EXISTS && !strcmp(st.name, "VERSE-1") && ok;
        f_unlink("/TAPE/THERE");
        check(ok && undos > 0 && st.undo == undos, "other capitals; no name, one there is: refused; the undo steps stay");
        deck_play(false);
        deck_undo();
        settle();
        deck_redo();
        settle();
        same("undo and redo after it");
        deck_open("TWO", false);
        settle();
        check(st.err == TAPE_NONE && st.open && !strcmp(st.name, "VERSE-1"), "the old name is gone");
        deck_rename("TWO");
        settle();
        deck_close();
        settle();
        deck_open("TWO", false);
        settle();
        check(st.open && !strcmp(st.name, "TWO"), "opened again by its new name");
        same("with all that was on it");

        // ---- a copy: the same sound in another tape, the open one as it was
        {
            const int clips = st.clips, undos = st.undo;
            deck_play(true);
            blocks(100);
            ok = deck_copy("COPY") && settle() && st.err == TAPE_OK && !strcmp(st.name, "TWO") && st.clips == clips && st.undo == undos && !st.playing && st.copying == -1;
            check(ok, "copied; the open tape stops and stays open");
            same("which sounds as before");
            ok = deck_copy("copy") && settle() && st.err == TAPE_EXISTS && deck_copy("a b") && settle() && st.err == TAPE_NAME;
            check(ok, "a name there is, and none: refused");
            deck_copy("STOPPED");
            for (int i = 0; i < 200000 && st.copying < 1; i++) block();
            deck_copy("");
            settle();
            FILINFO info;
            check(st.err == TAPE_NOTHING && st.open && f_stat("/TAPE/STOPPED", &info) == FR_NO_FILE, "given up on the way: nothing is left of it");
            atomic_store(&no_write, 1);
            deck_copy("FAILED");
            settle();
            atomic_store(&no_write, 0);
            check(st.err == TAPE_CARD && st.open && !strcmp(st.name, "TWO"), "the card fails: said, the open tape stays");
            deck_delete();                  // (only the copy is left)
            settle();
            deck_open("COPY", false);
            settle();
            check(st.open && st.err == TAPE_OK && st.clips == clips && st.undo == 0 && st.loop_in == A, "the copy opened, the other one deleted");
            same("it has the same sound");
        }

        // ---- the CV Matrix's: levels and parts
        {
            deck_seek(0);
            settle();
            deck_play(true);
            for (int k = 0; k < DECK_TRACKS; k++) deck_track_moved(k, true, -0.5f, 0.5f);
            blocks(20);
            follow_level = 0.25f;
            ok = follows(1000);
            for (int k = 0; k < DECK_TRACKS; k++) deck_track_moved(k, true, 5.0f, 1.0f);
            blocks(20);
            follow_level = 2.0f;
            ok = follows(1000) && ok;
            for (int k = 0; k < DECK_TRACKS; k++) deck_track_moved(k, false, 0.0f, 1.0f);
            blocks(20);
            follow_level = 1.0f;
            ok = follows(1000) && ok;
            check(ok, "levels moved: added to the setting, up to 200 %, and multiplied; then as set again");
            deck_play(false);
            settle();
            blocks(200);
            deck_loop(true, A, A + L);
            settle();
            deck_part_trigger(1);
            deck_part_trigger(1);
            for (int i = 0; i < 20000 && st.loop_in != A + 2 * L; i++) block();
            ok = st.loop_in == A + 2 * L;
            deck_part_trigger(-1);
            for (int i = 0; i < 20000 && st.loop_in != A + L; i++) block();
            settle();
            check(ok && st.loop_in == A + L && st.pos == A + L, "parts by triggers: two at once, one back");
            // triggers while the tape is copied, or mixed down: not done afterwards
            enum { SHORT = (TAPE_RATE + N - 1) / N * N };
            for (int mix = 0; mix < 2; mix++)
            {
                deck_loop(true, 0, SHORT);
                deck_seek(0);
                settle();
                deck_play(true);                // (it stops for it)
                blocks(100);
                if (mix) deck_mixdown(-1);
                else deck_copy("TRIGGERS");
                int during = 0;
                for (int i = 0; i < 400000 && (st.busy || during < 40); i++)
                {
                    block();
                    if ((mix ? st.mixdown : st.copying) < 0 || during == 40) continue;
                    deck_part_trigger(1);
                    if (during == 5) deck_button(0, true);
                    if (during == 7) deck_button(1, true);      // Rec's gate goes high, and stays so
                    during++;
                }
                settle();
                blocks(2000);
                settle();
                check(during == 40 && st.err == TAPE_OK && st.loop_in == 0 && st.loop_out == SHORT && !st.playing && !st.waiting && !st.armed && !st.recording,
                      mix ? "triggers during a mixdown are forgotten" : "triggers during a copy are forgotten");
                deck_button(1, false);
            }
            deck_part_trigger(1);
            for (int i = 0; i < 20000 && st.loop_in != SHORT; i++) block();
            settle();
            check(st.loop_in == SHORT, "one after it counts again, once");
            deck_loop(false, A, A + L);
            settle();
        }

        // ---- the count-in: a click a beat, then it records
        deck_count_in(4);
        deck_seek(32000);
        deck_target(2, DECK_SRC_MIX);
        settle();
        blocks(200);
        deck_record(true);
        deck_play(true);
        int clicks = 0, seen = 0, first = -1;
        bool sounding = false;
        ok = true;
        for (int i = 1; i <= 6 * 200; i++)
        {
            beat = i % 200 == 0;
            block();
            float most = 0.0f;
            for (int j = 0; j < 2 * N; j++) most = fmaxf(most, fabsf(out[j]));
            if (st.recording && first < 0) first = i, ok = ok && heard_at == 32000;
            if (first < 0)
            {
                if (most > 0.05f && !sounding) clicks++;
                sounding = most > 0.0f;
                if (st.counting && st.count > seen) seen = st.count;
            }
        }
        beat = false;
        check(ok && clicks == 4 && seen == 4 && first == 5 * 200, "the count-in: four clicks, and Rec with the fifth beat, from where the tape stood");
        deck_play(false);
        settle();
        deck_undo();
        settle();
        blocks(200);
        deck_record(true);
        deck_play(true);
        for (int i = 1; i <= 500; i++) beat = i % 200 == 0, block();
        beat = false;
        ok = st.counting && st.waiting && !st.playing;
        deck_record(false);
        blocks(300);
        ok = ok && !st.waiting && !st.armed;
        deck_play(true);
        blocks(50);
        check(ok && st.playing, "Rec again: no more counting; Play alone starts at once");
        deck_record(true);
        blocks(50);
        check(st.recording, "and Rec on the running tape too");
        deck_play(false);
        settle();
        deck_undo();
        settle();
        deck_count_in(0);
    }
}

// ---- the list not saved, then saved when tried again: the message goes too
static void saving(void)
{
    deck_open("LIST", true);
    settle();
    atomic_store(&bad_writes, 1);       // (one alone: close_stream's tries, for a card that fails longer, are not in the simulator)
    deck_mixer(3, 0.5f, 0.0f, false);
    int w = 0;
    while (st.err != TAPE_NOT_SAVED && w++ < 400000) block();
    const bool told = st.err == TAPE_NOT_SAVED && st.unsaved;
    for (w = 0; st.unsaved && w < 400000; w++) block();
    printf("      told %d, then saved after %d blocks, unsaved %d, %s\n", told, w, st.unsaved, deck_err_name(st.err));
    check(told && !st.unsaved && st.err == TAPE_OK, "a list that is saved at the second try is not called unsaved any more");
    deck_close();
    settle();
    deck_open("LIST", false);
    settle();
    check(st.mix[3].level == 0.5f, "and it is on the card");
    deck_close();
    settle();
}

int main(int argc, char **argv)
{
    static FATFS fs;
    setvbuf(stdout, NULL, _IOLBF, 0);
    prctl(PR_SET_TIMERSLACK, 1000);         // (short sleeps are short)
    char img[] = "/dev/shm/deck-test-XXXXXX";
    const int fd = mkstemp(img);
    if (fd < 0) { perror(img); return 1; }
    close(fd);
    unlink(img);
    if (sim_sd_open(img, 512) != 0) return 1;
    unlink(img);
    if (f_mount(&fs, "", 1) != FR_OK) { printf("FAIL  mounting\n"); return 1; }

    if (argc > 1 && (!strcmp(argv[1], "parts") || !strcmp(argv[1], "pairs") || !strcmp(argv[1], "sends") || !strcmp(argv[1], "saving")))
    {
        !strcmp(argv[1], "parts") ? parts() : !strcmp(argv[1], "pairs") ? pairs() : !strcmp(argv[1], "saving") ? saving() : sends();
        deck_close();
        settle();
        printf("%d failed\n", failed);
        return failed != 0;
    }

    block();
    check(!st.open && memcmp(out, (float[2 * N]){0}, sizeof(out)) == 0, "no tape: nothing added");
    check(!deck_open("no/name", false) || (settle() && !st.open && st.err == TAPE_NAME), "a bad name is refused");
    deck_open("NONE", false);
    settle();
    check(!st.open && st.err == TAPE_NONE, "a tape that is not there");
    deck_open("ONE", true);
    settle();
    check(st.open && st.err == TAPE_OK && st.pool_left > 0 && st.pos == 0 && more_ahead, "a new tape opened");
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    settle();

    deck_open("ONE", true);
    settle();
    check(st.open && st.err == TAPE_EXISTS && !strcmp(st.name, "ONE"), "not a second one of its name; the one open stays");
    deck_open("NONE", false);
    settle();
    check(st.open && st.err == TAPE_NONE && !strcmp(st.name, "ONE"), "nor when another cannot be opened");

    // ---- takes
    take(0, DECK_SRC_MIX, 0, 5000, 1, false);
    check(st.err == TAPE_OK && st.clips == 1 && st.undo == 1 && !st.playing, "a take of the mix, 3.6 s");
    same("it is heard as recorded, in its place");
    take(1, DECK_SRC_VOICE2, 40000, 6000, 4, false);
    same("a second track from voice 2, the first heard meanwhile (not recorded)");
    take(0, DECK_SRC_VOICE1, 20000, 1500, 7, true);
    check(st.clips == 4, "a punch into track 1 while it plays cuts its clip");
    same("what was there is replaced, the rest is whole");
    in_late = 437;
    deck_input_delay(437);
    take(1, DECK_SRC_INPUT, 100000, 3000, 9, true);
    same("the input, 437 samples late, is put in its place");
    in_late = 0;
    deck_input_delay(0);

    // ---- sample voices that never have enough in hand: the tape waits for them only as long as it can
    for (int need = 1; need <= 2; need++)
    {
        atomic_store(&voices_need, need);
        as_module = true;                   // (18 times as fast, 25 ms in which this computer does something else took 0.45 s)
        take(1, DECK_SRC_VOICE1, 130000 + 1000 * need, 5000, 11 + need, true);
        check(st.err == TAPE_OK && st.cut_short == 0 && st.dry == 0 && st.least > TAPE_RATE / 2, "a take while the voices want the card all the time");
        printf("      least %u, read %u us, write %u us\n", (unsigned)st.least, (unsigned)st.slow_read, (unsigned)st.slow_write);
        atomic_store(&voices_need, 0);
        as_module = false;
        same("it is whole");
    }
    check(st.slow_read > 0 && st.slow_write > 0, "the longest read and write are known");

    // ---- TAPE.JSN is written later while the voices play: when they are quiet, the tape stops or closes, or some time has gone by
    {
        uint32_t card = card_list();
        before = m;
        id_now = 14;
        atomic_store(&voices_sound, true);
        deck_target(3, DECK_SRC_MIX);
        for (int pass = 0; pass < 3; pass++)
        {
            deck_seek(350000);
            settle();
            card = pass ? card : card_list();
            deck_play(true);
            blocks(100);
            deck_record(true);
            blocks(300);
            deck_record(false);
            until_put_away();
            check(st.playing && st.unsaved && st.err == TAPE_OK && card_list() == card, "a take while a voice plays: on the tape, not yet in TAPE.JSN");
            if (pass == 0)
            {
                atomic_store(&voices_sound, false);
                const uint32_t t = now_ms();
                while (st.unsaved && now_ms() - t < 3500) block();
                check(!st.unsaved && card_list() != card, "the voices quiet: it is saved while the tape plays on");
                atomic_store(&voices_sound, true);
                usleep(100000);
            }
            else if (pass == 1)
            {
                const uint32_t t = now_ms();
                while (st.unsaved && st.playing && now_ms() - t < 12000) block();
                const uint32_t took = now_ms() - t;
                check(st.playing && !st.unsaved && took > 2000, "the voices go on: it is saved after a time");
                printf("      after %u ms\n", (unsigned)took);
            }
            else
            {
                deck_play(false);
                const uint32_t t = now_ms();
                while (st.unsaved && now_ms() - t < 3000) block();
                check(!st.unsaved && now_ms() - t < 1000 && card_list() != card, "the tape stops: saved at once, whatever the voices do");
            }
            deck_play(false);
            settle();
            card = card_list();
        }
        // closed with one that is not saved
        deck_seek(350000);
        settle();
        deck_play(true);
        blocks(100);
        deck_record(true);
        blocks(300);
        deck_record(false);
        until_put_away();
        const int have = st.clips;
        check(st.unsaved && card_list() == card, "one more");
        deck_undo();
        settle();
        deck_redo();
        settle();
        check(st.unsaved && card_list() == card && st.clips == have, "undo and redo wait as well");
        deck_open("ONE", false);
        settle();
        check(st.open && st.clips == have && !st.unsaved && card_list() != card, "opened again: it was saved before");
        atomic_store(&voices_sound, false);
        // (track 4 empty again, as the rest of this test wants it)
        for (int i = 350000 - 400; i < ROOM; i++) m.edge[3][i] = 1;
        take(2, DECK_SRC_VOICE1, 200000, 300, 20, false);       // (the step that is undone below)
    }

    // ---- undo and redo, stopped and while it plays
    static model_t last;
    last = m;
    m = before;
    deck_undo();
    settle();
    same("undo, stopped");
    m = last;
    deck_redo();
    settle();
    same("redo");
    deck_seek(60000);
    settle();
    deck_play(true);
    blocks(200);
    jump = 0.0f;
    for (int i = 0; i < 6; i++)
    {
        i & 1 ? deck_redo() : deck_undo();
        blocks(400);
    }
    printf("      largest step %.4f\n", jump);
    check(jump < 0.12f && st.dry == 0 && st.err == TAPE_OK, "undo and redo while it plays: no gap, no click");
    deck_play(false);
    settle();
    same("and the tape is as before");

    // ---- seek and stop while it plays: no click
    deck_seek(30000);
    settle();
    deck_play(true);
    blocks(100);
    jump = 0.0f;
    for (int i = 0; i < 8; i++) { deck_seek(10000 + 17777 * i); settle(); blocks(77); }
    deck_play(false);
    blocks(20);
    check(jump < 0.12f && st.dry == 0, "seeks and a stop while it plays: no gap, no click");
    printf("      largest step %.4f\n", jump);

    // ---- requests while it records
    before = m;
    id_now = 11;
    deck_target(0, DECK_SRC_MIX);
    deck_seek(4000);
    settle();
    deck_record(true);
    deck_play(true);
    blocks(500);
    const int clips = st.clips;
    deck_undo();
    blocks(100);
    check(st.recording && st.err == TAPE_NOTHING && st.clips == clips, "no undo while it records");
    deck_seek(0);
    settle();
    check(!st.recording && st.playing && st.err == TAPE_OK && st.clips != clips, "a seek ends the take, and it plays on from there");
    deck_play(false);
    deck_undo();
    settle();
    same("undone");

    // ---- mixer
    deck_mixer(0, 0.5f, 1.0f, false);
    deck_mixer(1, 1.0f, 0.0f, true);
    deck_seek(10000);
    settle();
    deck_play(true);
    blocks(100);
    {
        float l = 0.0f, d = 0.0f;
        for (int b = 0; b < 200; b++)
        {
            block();
            for (int i = 0; i < N; i++)
            {
                if (m.edge[0][heard_at + i]) continue;
                l = fmaxf(l, fabsf(out[2 * i]));
                d = fmaxf(d, fabsf(out[2 * i + 1] - m.s[0][heard_at + i] / 65536.0f));
            }
        }
        check(l < 1e-6f && d < 0.0002f, "level, pan and mute");
    }
    deck_play(false);
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    settle();

    // ---- closed and opened again; a take under way when it is closed
    deck_target(1, DECK_SRC_MIX);
    before = m;
    id_now = 5;
    deck_seek(11 * TAPE_RATE);
    settle();
    deck_record(true);
    deck_play(true);
    blocks(400);
    const int c0 = st.clips;
    deck_close();
    settle();
    check(!st.open && !more_ahead, "closed while it records");
    deck_open("ONE", false);
    settle();
    check(st.open && st.clips == c0 + 1, "the take is there when it is opened again");
    deck_undo();
    settle();
    m = before;
    if (st.err != TAPE_OK) for (int i = 11 * TAPE_RATE - 200; i < ROOM; i++) m.edge[1][i] = 1;   // (undo steps are not kept)
    same("and the rest as before");

    // ---- the tape's end
    deck_seek(TAPE_LEN - 100 * N);
    settle();
    deck_record(true);
    deck_play(true);
    blocks(150);
    settle();
    check(!st.playing && !st.recording && st.pos == TAPE_LEN && st.err == TAPE_OK && st.dry == 0, "it stops at the tape's end, the take too");
    deck_undo();
    settle();

    // ---- a slow card
    show("end");
    deck_seek(0);
    settle();
    deck_target(0, DECK_SRC_MIX);
    deck_record(true);
    deck_play(true);
    blocks(50);
    atomic_store(&slow_us, 400000);
    int n = 0;
    while (st.recording && n++ < 30000) block();
    check(st.cut_short == 1 && n < 30000 && st.dry > 0, "a card that stands still: the take ends early, blocks without sound are counted");
    atomic_store(&slow_us, 0);
    settle();
    show("slow");
    check(st.err == TAPE_OK && st.undo == 1, "what there was of it is on the tape");
    blocks(200);
    const uint32_t d0 = st.dry;
    blocks(2000);
    check(st.dry == d0 && st.playing, "and it plays on when the card does");
    deck_play(false);
    deck_undo();
    settle();
    deck_close();
    settle();
    deck_open("ONE", false);
    settle();

    // ---- a card that fails
    deck_record(true);
    deck_play(true);
    blocks(1000);
    atomic_store(&no_write, 1);
    blocks(8000);
    check(!st.recording && !st.playing && st.err == TAPE_CARD, "a card that fails stops it");
    atomic_store(&no_write, 0);
    blocks(8000);
    deck_seek(0);
    settle();
    show("after");
    check(st.open && st.err == TAPE_OK && st.undo == 1, "what was written of the take is kept");
    // (while the card failed the blocks went by 18 times as fast as the module's: a slow computer has some without sound there)
    const uint32_t d1 = st.dry;
    deck_play(true);
    blocks(2000);
    check(st.playing && st.err == TAPE_OK && st.dry == d1 && st.pos > 1000 * N, "and it goes on, without a gap");
    deck_play(false);
    settle();
    deck_close();
    settle();

    // ---- a card that fails once or twice now and then: nobody hears of it, playing or recording
    memset(&m, 0, sizeof(m));
    deck_open("FAULTS", true);
    settle();
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    settle();
    trouble = 700;
    take(0, DECK_SRC_MIX, 0, 9000, 3, false);
    take(1, DECK_SRC_VOICE1, 3200, 9000, 6, true);
    const uint32_t f1 = st.faults;
    for (int i = 0; i < 60000 && st.unsaved; i++) block();      // (a fault may have hit the list: it is saved again, a little later)
    show("faults");
    same("a card that fails now and then: the takes are whole, and play without a gap");
    printf("      %u faults, %u of them while recording, %u cut\n", (unsigned)st.faults, (unsigned)f1, (unsigned)st.cut_short);
    check(f1 > 5 && st.faults > f1 + 1 && st.cut_short == 0 && st.err == TAPE_OK && st.clips == 2, "each was tried again");
    trouble = 0;
    atomic_store(&bad_reads, 0);
    atomic_store(&bad_writes, 0);
    deck_seek(0);
    settle();
    deck_play(true);
    blocks(200);
    atomic_store(&bad_reads, 1000000);
    int until = 0;
    while (st.playing && until++ < 20000) block();
    check(until > 1000 && until < 20000 && st.dry == 0 && st.err == TAPE_CARD, "one that goes on failing: it plays what is in hand, and stops before a gap");
    atomic_store(&bad_reads, 0);
    blocks(8000);
    same("and plays again when the card does");
    deck_delete();              // (the card has room for four)
    settle();

    // ---- loops: what a pass records the next one hears; Add; many passes
    memset(&m, 0, sizeof(m));
    deck_open("LOOP", true);
    settle();
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    deck_loop(true, 10000, 10000);
    settle();
    check(st.loop && st.loop_in == 9984 && st.loop_out - st.loop_in >= TAPE_RATE && st.loop_out - st.loop_in < TAPE_RATE + N, "a loop is at least a second long");
    for (int add = 0; add < 2; add++)
    {
        static float want[2 * TAPE_RATE];       // by the place in the loop
        const uint32_t in = st.loop_in, len = st.loop_out - st.loop_in;
        memset(want, 0, sizeof(want));
        deck_target(add, add ? DECK_SRC_INPUT : DECK_SRC_MIX);
        in_late = 1000;
        deck_input_delay(1000);
        deck_add(add);
        deck_seek(in);
        settle();
        deck_mixer(!add, 1.0f, 0.0f, true);
        settle();
        id_now = 3;
        deck_record(true);
        deck_play(true);
        float worst = 0.0f;
        int passes = 0;
        while (passes < 6)
        {
            const uint32_t p0 = now * N;
            block();
            for (int i = 0; i < N; i++)
            {
                const uint32_t x = heard_at - in + i;
                const float new = sig(p0 + i, id_now) * (add ? 0.2f : 1.0f);
                // (Add: the pass before is heard; Replace: nothing is)
                // (a pass's first samples hold the end of the one before dying away, and Add records what is heard)
                if (add ? x >= 128 : passes > 0) worst = fmaxf(worst, fabsf(out[2 * i] - (add ? want[x] : 0.0f)));
                want[x] = add ? want[x] + sig(p0 + i, id_now) : new;
                if (add) want[x] = fmaxf(-1.0f, fminf(want[x], 32767.0f / 32768.0f));
            }
            if (heard_at + N == in + len) passes++;
        }
        char t[160];
        snprintf(t, sizeof(t), add ? "Add over 6 passes: each hears the ones before (off by %.5f)" : "Replace over 6 passes: silent (%.5f)", worst);
        check(worst < 0.0004f && st.dry == 0 && st.cut_short == 0, t);
        // punched out in the middle; the next pass and 40 more
        blocks(500);
        deck_record(false);
        const uint32_t p1 = now;
        float w2 = 0.0f;
        static float seen[2 * TAPE_RATE];
        int n = 0;
        while (n < 40)
        {
            block();
            if (heard_at == in) n++;
            if (n < 2) { if (n == 1) for (int i = 0; i < N; i++) seen[heard_at - in + i] = out[2 * i]; continue; }
            for (int i = 0; i < N; i++) w2 = fmaxf(w2, fabsf(out[2 * i] - seen[heard_at - in + i]));
        }
        float w3 = 0.0f;
        for (uint32_t x = 128 + 501 * N; x < len; x++) w3 = fmaxf(w3, fabsf(seen[x] - want[x]));
        snprintf(t, sizeof(t), "40 passes the same (%.6f), as recorded (%.5f); dry %u, least %u, clips %d", w2, w3, (unsigned)st.dry, (unsigned)st.least, st.clips);
        check(w2 < 0.00005f && w3 < 0.0004f && st.dry == 0 && st.err == TAPE_OK && st.least > 8192, t);
        (void)p1;
        deck_mixer(!add, 1.0f, 0.0f, false);
        deck_play(false);
        settle();
    }
    in_late = 0;
    deck_input_delay(0);
    deck_add(false);

    // the loop changed while it plays, off, and one the place is not in
    deck_loop(true, 60000, 200000);
    deck_seek(150000);
    settle();
    id_now = 2;
    deck_target(0, DECK_SRC_MIX);
    deck_play(true);
    deck_record(true);
    blocks(6000);
    deck_record(false);
    settle();
    jump = 0.0f;
    static const uint32_t points[][2] = {{60000, 120000}, {80000, 190000}, {100000, 150000}, {60000, 200000}};
    bool in_loop = true;
    for (int i = 0; i < 12; i++)
    {
        deck_loop(true, points[i % 4][0], points[i % 4][1]);
        settle();
        blocks(1000 + 397 * i);
        in_loop &= st.pos >= 60000 && st.pos <= 200000;
    }
    printf("      largest step %.4f, dry %u, least %u\n", jump, (unsigned)st.dry, (unsigned)st.least);
    check(jump < 0.12f && st.dry == 0 && in_loop, "new loops while it plays: no gap, no click, never outside");
    deck_loop(false, 60000, 200000);
    settle();
    while (st.pos <= 210000 && now % 1000000) block();
    check(st.pos > 210000 && !st.loop && st.dry == 0, "the loop off: it plays on past its end");
    deck_loop(true, 60000, 120000);
    settle();
    blocks(400);
    check(st.pos > 210000 && st.dry == 0, "a loop behind it does not pull it back");
    deck_play(false);
    settle();

    // ---- the loop's crossfade: the end into what lies before the start; the tape itself stays as it is
    memset(&m, 0, sizeof(m));
    deck_close();
    settle();
    deck_open("FADE", true);
    settle();
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    take(0, DECK_SRC_MIX, 0, 5000, 3, false);
    take(3, DECK_SRC_VOICE1, 40000, 3000, 5, false);
    deck_loop_fade(50);
    deck_loop(true, 60000, 120000);
    deck_seek(60000);
    settle();
    for (int part = 0; part < 6; part++)
    {
        if (part >= 4)      // 4: a loop from the tape's start; 5: from where track 4 begins, and track 1 goes on
        {
            deck_play(false);
            deck_loop_fade(50);
            deck_loop(true, part == 4 ? 0 : 40000, part == 4 ? 60000 : 100000);
            deck_seek(part == 4 ? 0 : 40000);
            settle();
        }
        // 0: it plays; 1: Add of nothing onto it meanwhile; 2: mixed down; 3: the fade off while it plays
        const uint32_t in = st.loop_in, out_ = st.loop_out, fade = part == 3 ? 0 : 50 * 441 / 10 / N * N;
        static int16_t b[2 * 70000];
        static const char *const what[] = {"the loop's end fades into what lies before its start, and no seam", "Add onto it does not record the fade",
                                           "mixed down with it", "the fade off while it plays", "a loop from the tape's start does not fade into silence", "nor does a track that begins with the loop; another does"};
        float worst = 0.0f;
        uint32_t worst_at = 0;
        char t[160];
        if (part == 1)
        {
            deck_target(0, DECK_SRC_VOICE2);
            deck_add(true);
            quiet = true;
            deck_record(true);
            blocks(8000);
            deck_record(false);
            settle();
            deck_add(false);
            quiet = false;
        }
        if (part == 3) { deck_loop_fade(0); blocks(5000); }
        if (part == 2)
        {
            deck_play(false);
            settle();
            deck_mixdown(-1);
            settle();
            char path[40];
            FIL f;
            UINT br = 0;
            snprintf(path, sizeof(path), "/USR/%s.RAW", st.mixed);
            if (f_open(&f, path, FA_READ) == FR_OK) f_read(&f, b, (out_ - in) * 4, &br), f_close(&f);
            check(br == (out_ - in) * 4, "the mix is there");
            f_unlink(path);
            static const char *const ext[] = {"JSN", "PKS"};
            for (int i = 0; i < 2; i++) snprintf(path, sizeof(path), "/USR/%s.%s", st.mixed, ext[i]), f_unlink(path);
            deck_seek(in);
            settle();
        }
        else deck_play(true);
        for (uint32_t n = 0, x = 0; n < (part == 2 ? out_ - in : 4 * (out_ - in));)
        {
            if (part != 2)
            {
                block();
                if (n == 0 && (!st.playing || heard_at != in || ++x < 2)) continue;
            }
            for (int i = 0; i < N; i++, n++)
            {
                const uint32_t p = part == 2 ? in + n : heard_at + i, j = p + fade - out_;
                float g = 0.0f, h = 1.0f, want = 0.0f;
                if (fade && j < fade) g = sinf(1.5707963f * j / fade), h = cosf(1.5707963f * j / fade);
                for (int k = 0; k < DECK_TRACKS; k++)
                {
                    const bool on = part < 4 || (part == 5 && k == 0);
                    want += (m.s[k][p] * (on ? h : 1.0f) + (on && g > 0.0f ? m.s[k][p - (out_ - in)] * g : 0.0f)) / 32768.0f;
                }
                if (part == 2) want = fmaxf(-1.0f, fminf(want, 32767.0f / 32768.0f));      // (a file clips)
                const float got = part == 2 ? b[2 * n] / 32768.0f : out[2 * i];
                if (part >= 4 && m.edge[3][p]) continue;        // (track 4's clip begins there)
                if (part >= 3 && p < in + 128) continue;        // (the end dies away there)
                // (the gains are close to a sine's, not the same; and where one of the added takes begins, what goes on
                // from the other clip differs by the step from one sample to the next, dying away)
                const float d = fabsf(got - want), may = j < fade || part > 0 ? 0.02f : 0.0002f;
                if (d > may && d > worst) worst = d, worst_at = p;
            }
        }
        snprintf(t, sizeof(t), "%s (off by %.5f at %u of %u, dry %u)", what[part], worst, (unsigned)worst_at, (unsigned)out_, (unsigned)st.dry);
        check(worst == 0.0f && st.dry == 0 && st.err == TAPE_OK, t);
        if (part == 2) deck_play(true);
    }
    deck_loop_fade(0);
    deck_play(false);
    settle();
    deck_target(0, DECK_SRC_MIX);
    deck_close();
    settle();
    deck_open("LOOP", false);
    settle();

    // ---- on the beat
    deck_on_beat(true);
    deck_seek(60000);
    settle();
    deck_play(true);
    blocks(50);
    const bool waited = st.waiting && !st.playing && st.pos == 60000;
    beat = true;
    block();
    beat = false;
    blocks(2);
    check(waited && st.playing && st.pos == 60000 + 3 * N, "it starts with the beat");
    deck_on_beat(false);
    deck_play(false);
    settle();

    // ---- Rec from a trigger on
    {
        const int c1 = st.clips;
        deck_on_trigger(true);
        deck_add(false);
        deck_target(2, DECK_SRC_VOICE1);
        deck_seek(60000);
        settle();
        deck_record(true);
        deck_play(true);
        blocks(50);
        bool ok = st.waiting && st.for_trigger && !st.playing && st.pos == 60000;
        beat = true;
        block();
        beat = false;
        trig = DECK_AT_TRIG2;
        blocks(3);
        check(ok && st.waiting && !st.recording && st.pos == 60000, "Rec waits for a trigger of its voice, the tape too: no beat, no other voice's");
        id_now = 8;
        const uint32_t p0 = now * N;
        trig = DECK_AT_TRIG1;
        block();
        check(st.playing && st.recording && st.pos == 60000 + N, "both start in the block it comes in");
        blocks(600);
        deck_record(false);
        settle();
        deck_play(false);
        deck_seek(60000);
        settle();
        for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, k != 2);
        settle();
        deck_play(true);
        float worst = 0.0f;
        for (int b = 0; b < 500;)
        {
            block();
            if (!st.playing) continue;
            for (int i = 0; i < N && b >= 4; i++) worst = fmaxf(worst, fabsf(out[2 * i] - sig(p0 + b * N + i, id_now + 1)));
            b++;
        }
        check(st.clips != c1 && worst < 0.0002f, "from its first sample on");
        // while it plays; given up; the button
        deck_record(true);
        blocks(20);
        ok = st.playing && st.armed && !st.recording;
        deck_record(false);
        trig = DECK_AT_TRIG1;
        blocks(3);
        ok = ok && !st.recording && st.playing;
        deck_record(true);
        trig = DECK_AT_TRIG1;
        blocks(3);
        ok = ok && st.recording;
        deck_record(false);
        settle();
        deck_button(1, true);
        blocks(3);
        ok = ok && st.recording;
        deck_button(1, false);
        settle();
        check(ok && !st.recording && st.err == TAPE_OK, "a punch waits too, or is given up; the tape's button does not wait");
        deck_play(false);
        settle();
        deck_record(true);
        deck_play(true);
        blocks(5);
        ok = st.waiting;
        deck_record(false);
        trig = DECK_AT_TRIG1;
        blocks(5);
        check(ok && !st.waiting && !st.playing && !st.armed, "Rec again gives the start up");
        deck_on_trigger(false);
        deck_target(0, DECK_SRC_MIX);
        for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, k == 2);
        settle();
    }

    // ---- the loop to where its sound starts: silence, then a sound, on two tracks
    deck_close();
    settle();
    deck_open("LOOP", false);
    settle();
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, k == 0 || k == 1);
    settle();
    {
        deck_target(3, DECK_SRC_VOICE2);
        quiet = true;                           // (from 200000: 5000 blocks, silent but for the last 3900)
        deck_seek(200000);
        settle();
        id_now = 4;
        deck_record(true);
        deck_play(true);
        while (!st.recording) block();
        blocks(1100);
        quiet = false;
        blocks(3900);
        deck_record(false);
        settle();
        const bool on = st.playing;
        for (int playing = 1; playing >= 0; playing--)
        {
            deck_play(false);
            settle();
            deck_mixer(2, 1.0f, 0.0f, true);
            deck_loop(true, 200000, 300000);
            deck_seek(200000);
            settle();
            const uint32_t want = 200000 / N * N + 1100 * N, dry = st.dry;
            if (playing) deck_play(true), blocks(300);
            deck_loop_onset(st.loop_in, st.loop_out);
            settle();
            const uint32_t in1 = st.loop_in, len = st.loop_out - st.loop_in;
            char t[160];
            snprintf(t, sizeof(t), "the loop starts at its sound%s: %u, the sound from %u on; as long as before (%u)", playing ? ", while it plays" : "", (unsigned)in1, (unsigned)want, (unsigned)len);
            check(on && st.err == TAPE_OK && in1 + 128 >= want - 32 && in1 + 64 <= want + 200 && len == 100000 / N * N && st.dry == dry, t);
            blocks(400);
            deck_loop_onset(st.loop_in, st.loop_out);
            settle();
            check(st.loop_in == in1 && st.err == TAPE_OK, "and again: it stays");
        }
        deck_loop(true, 200000, 200000 + 44100);
        settle();
        deck_mixer(3, 1.0f, 0.0f, true);
        deck_loop_onset(st.loop_in, st.loop_out);
        settle();
        check(st.err == TAPE_NOTHING && st.loop_in == 200000 / N * N, "no sound that is heard: nothing changes");
        deck_undo();
        deck_loop(true, 60000, 120000);
        deck_seek(60000);
        for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, k == 2);
        settle();
        deck_target(0, DECK_SRC_MIX);
    }

    // ---- mix down: the loop as it is heard
    {
        deck_mixer(0, 0.5f, -1.0f, false);
        deck_mixer(1, 0.25f, 0.0f, false);
        deck_seek(60000);
        settle();
        const uint32_t in = st.loop_in, len = st.loop_out - st.loop_in;
        int16_t (*b)[2] = calloc(len + 1, 4);
        static float got[200000][2];
        deck_mixdown(-1);
        settle();
        const bool ok = st.err == TAPE_OK && !strcmp(st.mixed, "TAPE_0001") && st.mixdown == -1 && st.pos == in;
        FIL f;
        UINT br = 0;
        char t[160];
        const bool there = f_open(&f, "/USR/TAPE_0001.RAW", FA_READ) == FR_OK && f_size(&f) == len * 4;
        if (there) f_read(&f, b, len * 4, &br);
        f_close(&f);
        deck_play(true);
        float worst = 0.0f;
        do {
            block();
            for (int i = 0; i < 2 * N; i++) got[heard_at - in + i / 2][i & 1] = out[i];
        } while (heard_at + N < in + len);
        for (uint32_t i = 128; i < len; i++) for (int c = 0; c < 2; c++) worst = fmaxf(worst, fabsf(got[i][c] - b[i][c] / 32768.0f));
        snprintf(t, sizeof(t), "mixed down as it is heard, %s, %u of %u bytes (off by %.6f)", st.mixed, br, (unsigned)len * 4, worst);
        check(ok && br == len * 4 && worst < 0.0001f, t);
        FILINFO fi;
        check(f_stat("/USR/TAPE_0001.PKS", &fi) == FR_OK && fi.fsize == 16 + (len + 511) / 512 * 4 && f_stat("/USR/TAPE_0001.JSN", &fi) == FR_OK &&
              f_stat("/USR/TAPEMIX.TMP", &fi) == FR_NO_FILE, "with its peaks and its information");
        deck_play(false);
        settle();
        free(b);
        deck_mixdown(-1);
        for (int i = 0; i < 20000 && st.mixdown < 0; i++) block();
        deck_mixdown(-1);
        settle();
        check(st.err == TAPE_NOTHING && f_stat("/USR/TAPE_0002.RAW", &fi) == FR_NO_FILE && f_stat("/USR/TAPEMIX.TMP", &fi) == FR_NO_FILE, "given up: nothing is left");
        uint8_t col[40], level[40];
        deck_columns(0, 0, 400000, col, level, 40);
        check(col[39] == 0 && (col[16] || col[17]), "the clips by columns");
    }
    deck_close();
    settle();

    // ---- edits, and a mix onto a track
    deck_open("EDIT", true);
    settle();
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    memset(&m, 0, sizeof(m));
    deck_edit(DECK_DROP, DECK_TAKE, 0, 0);
    settle();
    check(st.err == TAPE_NOTHING && st.held == 0, "nothing lifted yet: nothing to drop");
    take(0, DECK_SRC_MIX, 32000, 4000, 31, false);          // to 160000
    take(1, DECK_SRC_VOICE1, 64000, 2000, 33, false);       // to 128000
    take(2, DECK_SRC_VOICE2, 96000, 3000, 35, false);       // to 192000
    {
        enum { L_IN = 80000, L_OUT = 140000 / N * N };
        static model_t start;
        start = m;
        deck_edit(DECK_LIFT, DECK_LOOP, 0, 0);
        settle();
        check(st.err == TAPE_NOTHING && st.undo == 3, "no loop: nothing is lifted");
        deck_loop(true, L_IN, L_OUT);
        deck_edit(DECK_LIFT, DECK_LOOP, 0, 0);
        settle();
        model_lift(0, L_IN, L_OUT, true);
        check(st.err == TAPE_OK && st.held == L_OUT - L_IN && !st.held_all && st.undo == 4 && st.clips == 4, "the loop lifted from track 1");
        deck_loop(false, L_IN, L_OUT);
        same("it is gone there, the rest as it was");
        deck_seek(300000);
        settle();
        const uint32_t to = 300000 / N * N;
        deck_edit(DECK_DROP, DECK_TAKE, 3, st.pos);
        settle();
        const bool on = st.pos == to + st.held;
        deck_edit(DECK_DROP, DECK_TAKE, 3, st.pos);
        settle();
        model_drop(3, to);
        model_drop(3, to + held.len);
        check(on && st.err == TAPE_OK && st.pos == to + 2 * st.held && st.undo == 6, "dropped on track 4, twice: the tape goes on to its end each time");
        same("each time as it was recorded");
        for (int i = 0; i < 3; i++) deck_undo();
        settle();
        m = start;
        check(st.redo == 3 && st.held, "all undone");
        same("the tape is as before");

        // all tracks, while it plays and a voice sounds
        deck_loop(true, L_IN, L_OUT);
        deck_seek(L_IN);
        settle();
        deck_play(true);
        blocks(200);
        jump = 0.0f;
        deck_edit(DECK_LIFT, DECK_LOOP_ALL, 1, st.pos);
        settle();
        blocks(3000);
        deck_edit(DECK_DROP, DECK_TAKE, 1, L_IN);
        settle();
        blocks(3000);
        check(jump < 0.12f && st.dry == 0 && st.playing && st.held_all, "all tracks lifted and dropped again while it plays: no gap, no click");
        printf("      largest step %.4f\n", jump);
        deck_play(false);
        deck_loop(false, L_IN, L_OUT);
        settle();
        model_lift(-1, L_IN, L_OUT, true);
        model_drop(0, L_IN);
        same("all is where it was");

        // a take, copied from its middle; split
        deck_edit(DECK_COPY, DECK_TAKE, 0, 150000);
        settle();
        const int undo = st.undo, clips = st.clips;
        check(st.err == TAPE_OK && st.held == 160000 - L_OUT && !st.held_all, "the take at the place copied");
        deck_edit(DECK_SPLIT, DECK_TAKE, 2, 170000);
        settle();
        check(st.err == TAPE_OK && st.clips == clips + 1 && st.undo == undo + 1, "a take split");
        same("which is not heard");
        deck_edit(DECK_LIFT, DECK_TAKE, 2, 180000);
        settle();
        check(st.err == TAPE_OK && st.held == 192000 - 170000, "one of its parts lifted");
        for (int i = 170000; i < 192000; i++) m.s[2][i] = 0, m.on[2][i] = 0;
        edge(2, 170000);
        edge(2, 192000);
        same("the other stays");

        // not while it records
        deck_target(3, DECK_SRC_MIX);
        deck_seek(400000);
        settle();
        deck_record(true);
        deck_play(true);
        blocks(300);
        const int c = st.clips;
        deck_edit(DECK_DROP, DECK_TAKE, 0, 400000);
        blocks(200);
        check(st.recording && st.err == TAPE_NOTHING && st.clips == c, "no edits while it records");
        deck_play(false);
        settle();
        deck_undo();
        settle();

        // three tracks onto the fourth
        before = m;
        deck_mixer(0, 0.8f, 0.0f, false);
        deck_mixer(1, 0.5f, 0.0f, false);
        deck_mixer(2, 0.7f, 0.0f, true);        // (not heard: it stays)
        deck_mixer(3, 0.2f, -0.5f, true);
        settle();
        by_mixer = true;
        same("the levels");
        bool cut = false;
        const int steps0 = st.undo;
        deck_mixdown(3);
        settle();
        for (int i = 0; i < ROOM; i++)
        {
            const long x = lrintf(m.s[0][i] * 0.8f + m.s[1][i] * 0.5f);
            cut |= x > 32768 || x < -32769;
            m.s[3][i] = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
            m.on[3][i] = i >= 32000 && i < 160000;
            m.s[0][i] = m.s[1][i] = m.on[0][i] = m.on[1][i] = 0;
        }
        check(st.err == TAPE_OK && st.mixed_track == 4 && !st.mixed[0] && st.mixed_cut == cut && st.undo == steps0 + 1 && st.mix[3].level == 1.0f &&
              st.mix[3].pan == 0.0f && !st.mix[3].mute && st.mixdown == -1, "mixed onto track 4: one step");
        same("it sounds as before");
        uint8_t col[40], level[40];
        deck_columns(0, 0, ROOM, col, level, 40);
        const bool empty = !memchr(col, 1, 40) && !memchr(col, 2, 40);
        deck_columns(2, 0, ROOM, col, level, 40);
        check(empty && memchr(col, 1, 40), "what was mixed is gone from its tracks, what was not heard stays");
        static model_t mixed;
        mixed = m;
        deck_undo();
        settle();
        m = before;
        check(st.mix[3].mute && st.mix[3].level > 0.19f && st.mix[3].level < 0.21f, "undo: the mixer too");
        same("and the tracks");
        deck_redo();
        settle();
        m = mixed;
        same("redo");
        // the loop onto a track that has more: its level stays
        deck_mixer(3, 0.5f, 0.0f, false);
        deck_mixer(2, 1.0f, 0.0f, false);
        deck_loop(true, 100000 / N * N, 150000 / N * N);
        settle();
        deck_mixdown(3);
        settle();
        for (int i = 100000 / N * N; i < 150000 / N * N; i++)
        {
            const long x = lrintf(m.s[3][i] * 0.5f + m.s[2][i]);
            m.s[3][i] = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
            m.s[2][i] = 0;
        }
        for (int k = 2; k < 4; k++) edge(k, 100000 / N * N), edge(k, 150000 / N * N);
        check(st.err == TAPE_OK && st.mix[3].level == 0.5f, "the loop onto a track that has more: its level stays");
        deck_loop(false, L_IN, L_OUT);
        settle();
        same("the rest of it is as loud as before");
        deck_mixdown(1);
        for (int i = 0; i < 20000 && st.mixdown < 0; i++) block();
        deck_mixdown(1);
        settle();
        check(st.err == TAPE_NOTHING && !st.mixed_track, "given up");
        same("nothing has changed");
        by_mixer = false;
        for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, true);
        settle();
        deck_mixdown(1);
        settle();
        check(st.err == TAPE_NOTHING && !st.mixed_track, "no track is heard: nothing is mixed");
    }

    // ---- the level of what would be recorded
    {
        static const deck_src_t src[] = {DECK_SRC_MIX, DECK_SRC_VOICE2, DECK_SRC_INPUT};
        id_now = 40;
        for (int k = 0; k < 3; k++)
        {
            deck_target(0, src[k]);
            deck_level();
            block();
            deck_level();
            const uint32_t from = now * N;
            blocks(300);
            float want = 0.0f;
            for (uint32_t p = from; p < now * N; p++) want = fmaxf(want, fabsf(sig(p, src[k] == DECK_SRC_VOICE2 ? id_now + 2 : id_now)));
            const float x = deck_level();
            char t[80];
            snprintf(t, sizeof(t), "the level of %s: %.4f, is %.4f", deck_src_name(src[k]), x, want);
            check(fabsf(x - want) < 0.0002f, t);
        }
        check(deck_wants() == 1 << DECK_SRC_INPUT, "the source is asked for while it is measured");
        blocks(1500);
        check(deck_wants() == 0, "and no longer when nobody looks");
    }
    deck_delete();                      // (the card has no room for three)
    settle();
    check(!st.open && !st.held && st.err == TAPE_OK, "deleted: nothing is held");

    // ---- random takes, edits, undos and redos
    deck_open("TWO", true);
    settle();
    for (int k = 0; k < DECK_TRACKS; k++) deck_mixer(k, 1.0f, 0.0f, false);
    memset(&m, 0, sizeof(m));
    static model_t steps[TAPE_UNDO + 1];
    int at = 0, top = 0;
    steps[0] = m;
    srand(3);
    bool good = true;
    int edits = 0;
    for (int i = 0; i < 80 && good; i++)
    {
        const int r = rand() % 13;
        if (r >= 10)
        {
            // the loop of a track or of all lifted or copied, and dropped somewhere
            const uint32_t in = rand() % (4 * TAPE_RATE) / N * N, out = in + (TAPE_RATE + rand() % (3 * TAPE_RATE)) / N * N + N, to = rand() % (8 * TAPE_RATE) / N * N;
            const int k = rand() % DECK_TRACKS, where = rand() % DECK_TRACKS, all = rand() % 2, lift = rand() % 2;
            bool any = false;
            for (int j = 0; j < DECK_TRACKS; j++) any |= (all || j == k) && memchr(&m.on[j][in], 1, out - in);
            deck_loop(true, in, out);
            deck_edit(lift ? DECK_LIFT : DECK_COPY, all ? DECK_LOOP_ALL : DECK_LOOP, k, 0);
            settle();
            if ((st.err == TAPE_OK) != any) good = false, printf("      step %d: %s\n", i, deck_err_name(st.err));
            deck_loop(false, in, out);
            settle();
            if (!any) continue;
            edits++;
            for (int j = 0; j < 1 + lift; j++)
            {
                if (lift && j == 0) model_lift(all ? -1 : k, in, out, true);
                else
                {
                    if (!lift) model_lift(all ? -1 : k, in, out, false);
                    deck_edit(DECK_DROP, DECK_TAKE, where, to);
                    settle();
                    model_drop(where, to);
                    if (st.err != TAPE_OK) good = false, printf("      drop: %s\n", deck_err_name(st.err));
                }
                if (at == TAPE_UNDO) memmove(steps, steps + 1, sizeof(steps[0]) * TAPE_UNDO), at--;
                steps[top = ++at] = m;
            }
        }
        else if (r < 6)
        {
            take(rand() % DECK_TRACKS, (deck_src_t)(rand() % 2 ? DECK_SRC_MIX : DECK_SRC_VOICE1), rand() % (8 * TAPE_RATE), 1 + rand() % 2500, rand() % 100, rand() % 2);
            if (st.err != TAPE_OK) good = false, printf("      take: %s\n", deck_err_name(st.err));
            if (at == TAPE_UNDO) memmove(steps, steps + 1, sizeof(steps[0]) * TAPE_UNDO), at--;
            steps[top = ++at] = m;
        }
        else if (r < 8) { deck_undo(); settle(); if (at > 0) m = steps[--at]; }
        else { deck_redo(); settle(); if (at < top) m = steps[++at]; }
        if (i % 6 == 5 && (compare() >= 0.0002f || st.dry)) good = false, printf("      step %d: %d wrong, dry %u\n", i, wrong, (unsigned)st.dry);
        if (st.undo != at || st.redo != top - at) good = false, printf("      step %d: undo %d redo %d, not %d %d\n", i, st.undo, st.redo, at, top - at);
    }
    printf("      %d edits\n", edits);
    check(good && edits > 5, "80 random takes, edits, undos and redos on all tracks: always the sound expected");

    // ---- the waveform: the levels of what is on the tape, from the takes and, the tape opened again, from the card
    for (int again = 0; again < 2; again++)
    {
        if (again)
        {
            deck_close();
            settle();
            deck_open("TWO", false);
            settle();
            for (uint32_t was = 0, same_for = 0; same_for < 2000; was = st.levels) { block(); same_for = st.levels == was ? same_for + 1 : 0; }
        }
        int off = 0, seen = 0, unknown = 0, empty = 0;
        for (int k = 0; k < DECK_TRACKS; k++)
        {
            enum { COLS = 100 };
            uint8_t col[COLS], level[COLS];
            deck_columns(k, 0, ROOM, col, level, COLS);
            for (int x = 0; x < COLS; x++)
            {
                // (a PEAK can lie on both sides of the column: so between the level inside it and that with one more on each side)
                int in = 0, around = 0;
                for (int i = ROOM / COLS * x - 1024; i < ROOM / COLS * (x + 1) + 1024; i++)
                {
                    const int a = i >= 0 && i < ROOM ? abs(m.s[k][i]) : 0;
                    if (a > around) around = a;
                    if (i >= ROOM / COLS * x && i < ROOM / COLS * (x + 1) && a > in) in = a;
                }
                if (!col[x]) { empty++; if (level[x] || in > 3) off++; continue; }
                seen++;
                if (!level[x]) unknown++;
                else if (level[x] + 1 < in >> 7) off++;
               
            }
        }
        printf("      %d columns with a clip, %d without, %d not known, %d wrong\n", seen, empty, unknown, off);
        check(seen > 40 && unknown == 0 && off == 0, again ? "the waveform, read from the card" : "the waveform, from the takes");
    }
    deck_close();
    settle();
    printf("%d failed\n", failed);
    return failed != 0;
}
