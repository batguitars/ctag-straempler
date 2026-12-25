/*
 * Test harness: can the card carry a tape beside the voices? (the tape's plan, step 0)
 *
 *   tapebench:SECONDS=TRACKS[w][t][cCORE][pPRIO]
 *       (0 without w: no pool, no task's work: what to compare with)
 *       TRACKS mono tracks (0 to 4) played from one pool file and, with w, a take recorded
 *       into it, as the tape will do it: a task reads each track 3 s ahead into PSRAM and
 *       writes the take from there, in 8 KB blocks; the audio task takes a block of each
 *       track, mixes it (heard nowhere) and hands over a block of the take.
 *       t: both voices struck in turn, each every 250 ms and held for 218. The task's core (default 0) and
 *       priority (default 12).
 *
 * Replies: "tapebench made ..." (the pool written, how fast), blocktime's lines over the run, then
 *   TH> tapebench tracks=N take=0|1 core=C prio=P low_ms=A,B.. dry=N wbehind_ms=W lost=N reads=N ravg_ms=A
 *       rmax_ms=M writes=N wavg_ms=A wmax_ms=M mix_us=A mix_max_us=M bad=N stack_left=B
 *   TH> tapevoices over_blocks=N late_blocks=N underruns=N fifo_dry=A,B vreads=N vrmax_ms=M held=N unstaged=A,B
 * low_ms: each track's least read-ahead (3 s is all); dry: blocks a track had no sound for; wbehind_ms: the
 * most of the take that waited for the card (3 s is all); lost: blocks of it dropped; mix_us: the audio
 * task's own part a block; bad: blocks read back other than written (the take too, at the end);
 * vreads, vrmax_ms: the voices' reads; unstaged: pieces of 1 KB they read from PSRAM in the audio task. The pool (/TAPEBNCH.TMP) is deleted afterwards.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "audio.h"
#include "testharness.h"

#define TB_FILE "/TAPEBNCH.TMP"
#define TB_TRACKS 4
#define BLOCK 4096                      /* samples a card read or write: 8 KB */
#define RING (32 * BLOCK)               /* samples: 256 KB, 3 s */
#define REGION (512u * BLOCK)           /* samples of the pool a track plays, round and round: 47 s */
#define RATE 44100

typedef struct {
    int16_t *ring;
    atomic_uint head, tail;             /* samples, going on for ever */
    uint32_t low;                       /* a track: the least there was; the take: the most that waited */
} stream_t;

static stream_t trk[TB_TRACKS], take;
static int n_trk;
static bool with_take, strike;
atomic_bool th_tape_running;            /* read by th_audio_hook */
static atomic_bool stop, prefilled, ended;
static uint32_t dry, lost;              /* the audio task's */
static uint64_t mix_cycles;
static uint32_t mix_max, mix_blocks;
static FIL *pool;
static unsigned reads, writes, bad, held;   /* the tape task's; held: it let a voice read first */
static int64_t rsum, rmax, wsum, wmax;
static int err;
static unsigned stack_left;

/* what sample i of the pool holds: found out if a block comes from the wrong place */
static inline int16_t pattern(uint32_t i) { return (int16_t)((i * 2654435761u) >> 16); }

static bool block_ok(const int16_t *b, uint32_t at)
{
    for (int i = 0; i < 8; i++)
        if (b[i] != pattern(at + i) || b[BLOCK - 1 - i] != pattern(at + BLOCK - 1 - i)) return false;
    return true;
}

static uint32_t take_at(void) { return n_trk * REGION; }

/* the audio task's part, once a block (th_audio_hook) */
/* (in flash: only the benchmark runs it, and IRAM is nearly full) */
void th_tape_block(int n_samples)
{
    const uint32_t t0 = th_cycles();
    const int n = n_samples / 2;
    static float mix[2 * 64];
    static uint32_t blocks;
    if (n > 64) return;
    memset(mix, 0, sizeof(float) * 2 * n);
    for (int k = 0; k < n_trk; k++) {
        stream_t *s = &trk[k];
        const uint32_t t = atomic_load_explicit(&s->tail, memory_order_relaxed);
        const uint32_t have = atomic_load_explicit(&s->head, memory_order_acquire) - t;
        if (have < s->low) s->low = have;
        if (have < (uint32_t)n) { dry++; continue; }
        const int16_t *r = &s->ring[t % RING];          /* (n divides RING) */
        const float l = 0.00002f * (k + 1), rr = 0.0001f - l;
        for (int i = 0; i < n; i++) {
            mix[2 * i] += r[i] * l;
            mix[2 * i + 1] += r[i] * rr;
        }
        atomic_store_explicit(&s->tail, t + n, memory_order_release);
    }
    if (with_take) {
        const uint32_t h = atomic_load_explicit(&take.head, memory_order_relaxed);
        const uint32_t wait = h - atomic_load_explicit(&take.tail, memory_order_acquire);
        if (wait > take.low) take.low = wait;
        if (wait + n > RING) lost++;
        else {
            int16_t *r = &take.ring[h % RING];
            const uint32_t at = take_at() + h;
            for (int i = 0; i < n; i++) r[i] = pattern(at + i);
            atomic_store_explicit(&take.head, h + n, memory_order_release);
        }
    }
    __asm__ volatile("" : : "r"(mix) : "memory");       /* (the mix is to be worked out) */
    const uint32_t c = th_cycles() - t0;
    mix_cycles += c;
    if (c > mix_max) mix_max = c;
    mix_blocks++;
    if (strike) {                       /* 344 blocks are 250 ms: each voice held for 300, voice 2 half a turn later */
        const uint32_t p = blocks++ % 344;
        if (p == 0) th_trig_set(0, 1);
        if (p == 300) th_trig_set(0, 0);
        if (p == 172) th_trig_set(1, 1);
        if (p == 128) th_trig_set(1, 0);
    }
}

static bool io(bool write, uint32_t at, int16_t *b)
{
    UINT n = 0;
    const int64_t t0 = esp_timer_get_time();
    FRESULT fr = f_lseek(pool, (FSIZE_t)at * 2);
    if (fr == FR_OK) fr = write ? f_write(pool, b, BLOCK * 2, &n) : f_read(pool, b, BLOCK * 2, &n);
    const int64_t d = esp_timer_get_time() - t0;
    if (fr != FR_OK || n != BLOCK * 2) { err = fr ? fr : -1; return false; }
    if (write) { writes++; wsum += d; if (d > wmax) wmax = d; }
    else { reads++; rsum += d; if (d > rmax) rmax = d; }
    return true;
}

static void tape_task(void *arg)
{
    (void)arg;
    while (!err) {
        /* the stream nearest to its end first; the take counts by the room it has left */
        const bool last = atomic_load(&stop);
        int which = -1;
        uint32_t least = RING - BLOCK + 1;          /* (only with room for a block) */
        for (int k = 0; k < n_trk && !last; k++) {
            const uint32_t have = atomic_load(&trk[k].head) - atomic_load(&trk[k].tail);
            if (have < least) least = have, which = k;
        }
        const uint32_t wait = atomic_load(&take.head) - atomic_load(&take.tail);
        if (with_take && wait >= BLOCK && RING - wait < (last ? RING : least + BLOCK)) which = TB_TRACKS;
        /* a voice needs the card: it goes first while every stream has a second in hand */
        if (which >= 0 && !last && atomic_load(&prefilled) && least > RATE &&
            (!with_take || RING - wait > RATE) && audioReadersShort(which == TB_TRACKS)) {
            held++;
            vTaskDelay(1);
            continue;
        }
        if (which < 0) {
            if (last) break;
            atomic_store(&prefilled, true);
            vTaskDelay(1);
            continue;
        }
        if (which == TB_TRACKS) {
            const uint32_t t = atomic_load(&take.tail);
            if (io(true, take_at() + t, &take.ring[t % RING])) atomic_store(&take.tail, t + BLOCK);
        } else {
            stream_t *s = &trk[which];
            const uint32_t h = atomic_load(&s->head), at = which * REGION + h % REGION;
            if (!io(false, at, &s->ring[h % RING])) break;
            if (!block_ok(&s->ring[h % RING], at)) bad++;
            atomic_store(&s->head, h + BLOCK);
        }
    }
    stack_left = uxTaskGetStackHighWaterMark(NULL);
    atomic_store(&ended, true);
    vTaskDelete(NULL);
}

/* the pool: len samples in one piece, the tracks' part written */
static bool make_pool(uint32_t len, int16_t *b)
{
    FRESULT fr = f_open(pool, TB_FILE, FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) { th_reply("err tapebench: cannot create %s (FatFS error %d)", TB_FILE, fr); return false; }
    static DWORD map[4];                /* fast seek: one piece, as f_expand makes it */
    const int64_t e0 = esp_timer_get_time();
    fr = f_expand(pool, (FSIZE_t)len * 2, 1);
    const int64_t expand = esp_timer_get_time() - e0;
    if (fr == FR_OK) {
        map[0] = 4;
        pool->cltbl = map;
        fr = f_lseek(pool, CREATE_LINKMAP);
    }
    if (fr == FR_OK) fr = f_sync(pool);
    if (fr != FR_OK) { th_reply("err tapebench: no %u MB in one piece (FatFS error %d)", (unsigned)(len >> 19), fr); return false; }
    /* the tracks written first: a card may answer sooner for what was never written */
    const int64_t w0 = esp_timer_get_time();
    for (uint32_t at = 0; at < take_at() && !err; at += BLOCK) {
        for (int i = 0; i < BLOCK; i++) b[i] = pattern(at + i);
        io(true, at, b);
    }
    const int64_t w = esp_timer_get_time() - w0;
    if (err) { th_reply("err tapebench: the pool cannot be written (FatFS error %d)", err); return false; }
    th_reply("tapebench made mb=%.1f expand_ms=%lld write_ms=%lld", len * 2 / 1e6, (long long)expand / 1000, (long long)w / 1000);
    return true;
}

static void run(int secs, int core, int prio)
{
    int16_t *b = trk[0].ring ? trk[0].ring : take.ring;
    const uint32_t len = take_at() + (with_take ? ((uint32_t)secs * RATE / BLOCK + 16) * BLOCK : 0);
    if (len && !make_pool(len, b)) return;

    reads = writes = 0;
    rsum = rmax = wsum = wmax = 0;
    if (xTaskCreatePinnedToCore(tape_task, "th_tape", 4096, NULL, prio, NULL, core) != pdPASS) {
        th_reply("err tapebench: no task");
        return;
    }
    while (!atomic_load(&prefilled) && !atomic_load(&ended)) vTaskDelay(1);
    const uint32_t over = audioOverBlocks(), late = audioLateBlocks(), und = audioI2sUnderruns(),
                   dry0 = audioFifoDry(0), dry1 = audioFifoDry(1),
                   un0 = audioUnstaged(0), un1 = audioUnstaged(1);
    unsigned vreads;
    long long vmax;
    th_sd_reads(NULL, NULL);            /* from here on */
    atomic_store(&th_tape_running, true);
    char ms[12];
    snprintf(ms, sizeof(ms), "%d", secs * 1000);
    th_blocktime(ms);
    atomic_store(&th_tape_running, false);
    vTaskDelay(pdMS_TO_TICKS(20));      /* the audio task may still be in its part */
    if (strike) { th_trig_set(0, -1); th_trig_set(1, -1); }
    th_sd_reads(&vreads, &vmax);
    const uint32_t over1 = audioOverBlocks(), late1 = audioLateBlocks(), und1 = audioI2sUnderruns(),
                   dryb0 = audioFifoDry(0), dryb1 = audioFifoDry(1),
                   unb0 = audioUnstaged(0), unb1 = audioUnstaged(1);
    atomic_store(&stop, true);
    while (!atomic_load(&ended)) vTaskDelay(1);
    const unsigned nr = reads, nw = writes;
    const int64_t rs = rsum, rm = rmax, ws = wsum, wm = wmax;
    for (uint32_t t = 0; t < atomic_load(&take.tail) && !err; t += BLOCK)       /* the take, read back */
        if (io(false, take_at() + t, b) && !block_ok(b, take_at() + t)) bad++;
    if (err) { th_reply("err tapebench: the card failed (FatFS error %d)", err); return; }

    char low[48] = "-";
    for (int k = 0, at = 0; k < n_trk; k++)
        at += snprintf(low + at, sizeof(low) - at, "%s%u", k ? "," : "", (unsigned)(trk[k].low * 1000ull / RATE));
    th_reply("tapebench tracks=%d take=%d core=%d prio=%d low_ms=%s dry=%u wbehind_ms=%u lost=%u reads=%u ravg_ms=%.1f "
             "rmax_ms=%.1f writes=%u wavg_ms=%.1f wmax_ms=%.1f mix_us=%.1f mix_max_us=%.1f bad=%u stack_left=%u",
             n_trk, with_take, core, prio, low, (unsigned)dry, (unsigned)(take.low * 1000ull / RATE), (unsigned)lost,
             nr, nr ? rs / 1000.0 / nr : 0.0, rm / 1000.0, nw, nw ? ws / 1000.0 / nw : 0.0, wm / 1000.0,
             mix_blocks ? th_cycles_us(mix_cycles) / mix_blocks : 0.0, th_cycles_us(mix_max), bad, stack_left);
    th_reply("tapevoices over_blocks=%u late_blocks=%u underruns=%u fifo_dry=%u,%u vreads=%u vrmax_ms=%lld held=%u unstaged=%u,%u",
             (unsigned)(over1 - over), (unsigned)(late1 - late), (unsigned)(und1 - und), (unsigned)(dryb0 - dry0),
             (unsigned)(dryb1 - dry1), vreads, vmax / 1000, held,
             (unsigned)(unb0 - un0), (unsigned)(unb1 - un1));
}

void th_tapebench(const char *val)
{
    const int secs = atoi(val);
    const char *o = strchr(val, '=');
    int core = 0, prio = 12;
    bool good = o && o[1] >= '0' && o[1] <= '0' + TB_TRACKS;
    n_trk = good ? o[1] - '0' : 0;
    with_take = strike = false;
    for (o = good ? o + 2 : ""; *o && good; o++) {
        if (*o == 'w') with_take = true;
        else if (*o == 't') strike = true;
        else if (*o == 'c' && (o[1] == '0' || o[1] == '1')) core = *++o - '0';
        else if (*o == 'p') {
            char *end;
            prio = strtol(o + 1, &end, 10);
            o = end - 1;
        } else good = false;
    }
    if (!good || secs < 1 || secs > 600 || prio < 1 || prio > 22) {
        th_reply("err tapebench: SECONDS=TRACKS[w][t][cCORE][pPRIO], e.g. tapebench:60=2wt");
        return;
    }
    memset(trk, 0, sizeof(trk));
    memset(&take, 0, sizeof(take));
    dry = lost = mix_max = mix_blocks = 0;
    mix_cycles = 0;
    reads = writes = bad = held = 0;
    err = 0;
    atomic_store(&stop, false); atomic_store(&prefilled, false); atomic_store(&ended, false);
    pool = calloc(1, sizeof(FIL));
    bool ok = pool != NULL;
    for (int k = 0; k < n_trk; k++) {
        trk[k].low = RING;
        ok = (trk[k].ring = heap_caps_malloc(RING * 2, MALLOC_CAP_SPIRAM)) != NULL && ok;
    }
    if (with_take) ok = (take.ring = heap_caps_malloc(RING * 2, MALLOC_CAP_SPIRAM)) != NULL && ok;
    if (ok) {
        audioReadAhead(n_trk || with_take);
        run(secs, core, prio);
        audioReadAhead(false);
        if (pool->obj.fs) f_close(pool);
        f_unlink(TB_FILE);
    } else th_reply("err tapebench: no memory (%d KB of PSRAM)", (n_trk + with_take) * RING / 512);
    for (int k = 0; k < n_trk; k++) heap_caps_free(trk[k].ring);
    heap_caps_free(take.ring);
    free(pool);
}
