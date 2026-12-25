/*
 * Test harness: the SD card's speed while the voices play (input sampling, step 1: can the
 * module record to the card while both voices stream from it?).
 *
 *   sdbench:SECONDS[=t]         measure the voices' card reads only (no writing)
 *   sdbench:SECONDS=RATE[x][t]  also write a file at RATE bytes per second in 8 KB blocks
 *                               (0: as fast as possible); x: allocate the file first
 *                               (f_expand, contiguous); t: retrigger both voices every 250 ms
 *
 * Reply:
 *   TH> sdbench bytes=B ms=T rate=B/s wmax_ms=M wavg_ms=A w_over_46=N w_over_100=N
 *               sync_ms=S late_ms=L reads=N rmax_ms=M r_over_40=N
 * wmax/wavg: one block's f_write; late_ms: how far the writing fell behind RATE at its worst
 * (what a recording buffer must hold). reads: the voices' buffer refills (8 KB, 46 ms of
 * sound at normal pitch); one over about 40 ms risks a dropout. The file (/SDBENCH.TMP) is
 * deleted afterwards.
 */
#include "esp_attr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "ff.h"
#include <strings.h>
#include "esp_heap_caps.h"
#include "testharness.h"

#define BLOCK 8192
#define BENCH_FILE "/SDBENCH.TMP"

/* ---- the voices' reads (hook in audio.c's file reader tasks) ---- */
static atomic_uint reads, r_over_40;
static atomic_llong rmax_us;

IRAM_ATTR int64_t th_now_us(void) { return esp_timer_get_time(); }

#ifdef STRAEMPLER_SIM
#include <time.h>
#define TH_CYCLES_PER_US 1000u         /* the simulator counts nanoseconds */
uint32_t th_cycles(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000000000ull + ts.tv_nsec);
}
#else
#include "esp_cpu.h"
#include "sdkconfig.h"
#define TH_CYCLES_PER_US ((unsigned)CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ)
IRAM_ATTR uint32_t th_cycles(void) { return esp_cpu_get_cycle_count(); }
#endif

double th_cycles_us(uint64_t cycles) { return (double)cycles / TH_CYCLES_PER_US; }

void th_sd_reads(unsigned *n, long long *max_us)
{
    const unsigned r = atomic_exchange(&reads, 0);
    const long long m = atomic_exchange(&rmax_us, 0);
    if (n) *n = r;
    if (max_us) *max_us = m;
}

void th_sd_read_hook(int64_t t0)
{
    int64_t d = esp_timer_get_time() - t0;
    atomic_fetch_add(&reads, 1);
    if (d > 40000) atomic_fetch_add(&r_over_40, 1);
    long long m = atomic_load(&rmax_us);
    while (d > m && !atomic_compare_exchange_weak(&rmax_us, &m, d)) { }
}

void th_sdbench(const char *val)
{
    int seconds = atoi(val);
    const char *eq = strchr(val, '=');
    /* -1: no writing ("sdbench:5" or "sdbench:5=t") */
    long rate = eq && eq[1] >= '0' && eq[1] <= '9' ? atol(eq + 1) : -1;
    int expand = eq && strchr(eq, 'x') != NULL;
    int retrig = eq ? strchr(eq, 't') != NULL : 0;
    if (seconds <= 0 || seconds > 600) { th_reply("err sdbench: SECONDS 1-600"); return; }

    uint8_t *buf = NULL;
    FIL *f = NULL;
    if (rate >= 0) {
        buf = malloc(BLOCK);
        f = calloc(1, sizeof(FIL));
        if (!buf || !f) { th_reply("err sdbench: no memory"); free(buf); free(f); return; }
        for (int i = 0; i < BLOCK; i++) buf[i] = (uint8_t)(i * 7);
        FRESULT fr = f_open(f, BENCH_FILE, FA_WRITE | FA_CREATE_ALWAYS);
        if (fr != FR_OK) {
            th_reply("err sdbench: cannot create %s (FatFS error %d)", BENCH_FILE, fr);
            free(buf); free(f);
            return;
        }
        if (expand) {   /* the whole file, contiguous: no cluster allocation while writing */
            FSIZE_t want = rate > 0 ? (FSIZE_t)rate * seconds : (FSIZE_t)4 * 1024 * 1024 * seconds;
            fr = f_expand(f, (want + BLOCK - 1) / BLOCK * BLOCK, 1);
            if (fr != FR_OK) {
                th_reply("err sdbench: cannot allocate %lu bytes (FatFS error %d)", (unsigned long)want, fr);
                f_close(f);
                f_unlink(BENCH_FILE);
                free(buf); free(f);
                return;
            }
        }
    }

    atomic_store(&reads, 0); atomic_store(&r_over_40, 0); atomic_store(&rmax_us, 0);
    int64_t t0 = esp_timer_get_time(), end = t0 + (int64_t)seconds * 1000000;
    int64_t wmax = 0, wsum = 0, late_max = 0, next_trig = t0;
    unsigned blocks = 0, w_over_46 = 0, w_over_100 = 0, sync_ms = 0;
    int trig_v = 0, err = 0;
    while (esp_timer_get_time() < end) {
        int64_t now = esp_timer_get_time();
        if (retrig && now >= next_trig) {       /* both voices, alternating, every 250 ms each */
            th_trig_set(trig_v, 1); vTaskDelay(pdMS_TO_TICKS(10)); th_trig_set(trig_v, -1);
            trig_v ^= 1;
            next_trig += 125000;
        }
        if (rate < 0) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        if (rate > 0) {                          /* paced: block n is due at n * BLOCK / rate */
            int64_t due = t0 + (int64_t)blocks * BLOCK * 1000000 / rate;
            if (now < due) {                     /* at least one tick: never spin */
                TickType_t t = pdMS_TO_TICKS((due - now) / 1000 + 1);
                vTaskDelay(t ? t : 1);
                continue;
            }
            if (now - due > late_max) late_max = now - due;
        }
        UINT n = 0;
        int64_t w0 = esp_timer_get_time();
        FRESULT fr = f_write(f, buf, BLOCK, &n);
        int64_t d = esp_timer_get_time() - w0;
        if (fr != FR_OK || n != BLOCK) { err = fr ? fr : -1; break; }
        blocks++;
        wsum += d;
        if (d > wmax) wmax = d;
        if (d > 46000) w_over_46++;
        if (d > 100000) w_over_100++;
        if (rate == 0) taskYIELD();              /* let other tasks of this priority run */
    }
    int64_t elapsed = esp_timer_get_time() - t0;
    if (f) {
        int64_t s0 = esp_timer_get_time();
        f_sync(f);
        sync_ms = (unsigned)((esp_timer_get_time() - s0) / 1000);
        f_close(f);
        f_unlink(BENCH_FILE);
    }
    free(buf); free(f);
    if (err) { th_reply("err sdbench: write failed after %u blocks (FatFS error %d)", blocks, err); return; }
    unsigned long long bytes = (unsigned long long)blocks * BLOCK;
    th_reply("sdbench bytes=%llu ms=%lld rate=%llu wmax_ms=%lld wavg_ms=%.1f w_over_46=%u w_over_100=%u "
             "sync_ms=%u late_ms=%lld reads=%u rmax_ms=%lld r_over_40=%u",
             bytes, elapsed / 1000, elapsed ? bytes * 1000000 / (unsigned long long)elapsed : 0,
             wmax / 1000, blocks ? wsum / 1000.0 / blocks : 0.0, w_over_46, w_over_100, sync_ms,
             late_max / 1000, atomic_load(&reads), (long long)atomic_load(&rmax_us) / 1000,
             atomic_load(&r_over_40));
}

/*
 * sdread:SECONDS=KB[/N][p]   the card's sustained reads (plan for a wider Pitch CV range,
 *                            step 0): N reader tasks (1 or 2, default 2; the voices' file
 *                            readers' priority) read as fast as they can, in KB blocks
 *                            (4-64), into internal RAM (or PSRAM with p), each its own file:
 *                            the largest RAW files in /RAW and /USR (one file: the second
 *                            reader starts half-way), from the start again at the end.
 * Reply:
 *   TH> sdread kb=KB n=N mem=int|psram ms=T rate=B/s rmax_ms=M ravg_ms=A over_4x=N over_8x=N
 *               rate0=B/s rate1=B/s files=A,B reads=N vreads=N vrmax_ms=M
 * rate: both readers together; over_4x/over_8x: reads slower than a block of KB lasts at
 * speed 4/8 (11.6/5.8 ms for 8 KB: a voice at that speed would run dry with two buffers);
 * vreads/vrmax_ms: the voices' own reads meanwhile (play something to load the card more).
 */
#define SDREAD_MAX 2

typedef struct {
    FIL f;
    uint8_t *buf;
    unsigned kb;
    int64_t limit4_us, limit8_us;
    unsigned long long bytes;
    unsigned reads, over4, over8;
    int64_t rmax_us, rsum_us;
    int err;
} sdread_t;

static atomic_int sdread_stop, sdread_running;

static void sdread_task(void *arg)
{
    sdread_t *r = arg;
    UINT n;
    while (!atomic_load(&sdread_stop)) {
        int64_t t0 = esp_timer_get_time();
        FRESULT fr = f_read(&r->f, r->buf, r->kb * 1024, &n);
        int64_t d = esp_timer_get_time() - t0;
        if (fr != FR_OK) { r->err = fr; break; }
        r->bytes += n;
        r->reads++;
        r->rsum_us += d;
        if (d > r->rmax_us) r->rmax_us = d;
        if (n == r->kb * 1024) {        /* a short read at the end does not count as slow */
            if (d > r->limit4_us) r->over4++;
            if (d > r->limit8_us) r->over8++;
        } else if (f_lseek(&r->f, 0) != FR_OK) { r->err = -2; break; }
    }
    atomic_fetch_sub(&sdread_running, 1);
    vTaskDelete(NULL);
}

/* the largest .RAW files in /RAW and /USR: paths[0] the largest */
static int sdread_files(char paths[SDREAD_MAX][96])
{
    static const char *dirs[] = { "/RAW", "/USR" };
    FSIZE_t best[SDREAD_MAX] = { 0 };
    int found = 0;
    static FILINFO fno;
    for (int d = 0; d < 2; d++) {
        FF_DIR dir;
        if (f_opendir(&dir, dirs[d]) != FR_OK) continue;
        while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
            size_t l = strlen(fno.fname);
            if ((fno.fattrib & AM_DIR) || l < 4 || strcasecmp(fno.fname + l - 4, ".RAW") != 0) continue;
            for (int k = 0; k < SDREAD_MAX; k++) {
                if (fno.fsize > best[k]) {
                    for (int j = SDREAD_MAX - 1; j > k; j--) {
                        best[j] = best[j - 1];
                        strcpy(paths[j], paths[j - 1]);
                    }
                    best[k] = fno.fsize;
                    snprintf(paths[k], 96, "%s/%s", dirs[d], fno.fname);
                    if (found < SDREAD_MAX) found++;
                    break;
                }
            }
        }
        f_closedir(&dir);
    }
    return found;
}

void th_sdread(const char *val)
{
    int seconds = atoi(val);
    const char *eq = strchr(val, '=');
    unsigned kb = eq ? (unsigned)atoi(eq + 1) : 0;
    const char *slash = eq ? strchr(eq, '/') : NULL;
    int nr = slash ? atoi(slash + 1) : 2;
    int psram = eq && strchr(eq, 'p') != NULL;
    if (seconds <= 0 || seconds > 600) { th_reply("err sdread: SECONDS 1-600"); return; }
    if (kb < 4 || kb > 64) { th_reply("err sdread: KB 4-64, e.g. sdread:10=16"); return; }
    if (nr < 1 || nr > SDREAD_MAX) { th_reply("err sdread: N 1 or 2"); return; }

    char paths[SDREAD_MAX][96] = { "", "" };
    int nf = sdread_files(paths);
    if (nf == 0) { th_reply("err sdread: no RAW file in /RAW or /USR"); return; }

    sdread_t *r[SDREAD_MAX] = { NULL };
    int ok = 1;
    for (int i = 0; i < nr && ok; i++) {
        r[i] = calloc(1, sizeof(sdread_t));
        if (!r[i]) { ok = 0; break; }
        r[i]->kb = kb;
        r[i]->buf = heap_caps_malloc(kb * 1024, psram ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL);   /* as the voices' buffers */
        /* a block of kb KB (stereo 16 bit, 4 bytes a frame) lasts kb*1024/4/44100 s at speed 1 */
        r[i]->limit4_us = (int64_t)kb * 1024 * 1000000 / (4 * 44100) / 4;
        r[i]->limit8_us = r[i]->limit4_us / 2;
        if (!r[i]->buf) { th_reply("err sdread: no %u KB of %s for reader %d", kb, psram ? "PSRAM" : "internal RAM", i); ok = 0; break; }
        const char *p = paths[i < nf ? i : 0];
        if (f_open(&r[i]->f, p, FA_READ) != FR_OK) { th_reply("err sdread: cannot open %s", p); free(r[i]->buf); r[i]->buf = NULL; ok = 0; break; }
        if (i >= nf) f_lseek(&r[i]->f, f_size(&r[i]->f) / 2 / 4 * 4);
    }

    atomic_store(&reads, 0); atomic_store(&r_over_40, 0); atomic_store(&rmax_us, 0);
    int64_t t0 = esp_timer_get_time(), elapsed = 0;
    if (ok) {
        atomic_store(&sdread_stop, 0);
        atomic_store(&sdread_running, nr);
        for (int i = 0; i < nr; i++)
            if (xTaskCreate(sdread_task, "th_sdread", 4096, r[i], 22, NULL) != pdPASS)
                atomic_fetch_sub(&sdread_running, 1);
        vTaskDelay(pdMS_TO_TICKS(seconds * 1000));
        atomic_store(&sdread_stop, 1);
        while (atomic_load(&sdread_running) > 0) vTaskDelay(pdMS_TO_TICKS(10));
        elapsed = esp_timer_get_time() - t0;
    }

    unsigned long long bytes = 0, rate_i[SDREAD_MAX] = { 0 };
    unsigned nreads = 0, over4 = 0, over8 = 0;
    int64_t rmax = 0, rsum = 0;
    int err = 0;
    for (int i = 0; i < nr; i++) {
        if (!r[i]) continue;
        if (ok) {
            bytes += r[i]->bytes;
            nreads += r[i]->reads;
            over4 += r[i]->over4;
            over8 += r[i]->over8;
            rsum += r[i]->rsum_us;
            if (r[i]->rmax_us > rmax) rmax = r[i]->rmax_us;
            if (r[i]->err) err = r[i]->err;
            rate_i[i] = elapsed ? r[i]->bytes * 1000000 / (unsigned long long)elapsed : 0;
        }
        if (r[i]->buf) { f_close(&r[i]->f); free(r[i]->buf); }
        free(r[i]);
    }
    if (!ok) return;
    if (err) { th_reply("err sdread: a read failed (FatFS error %d)", err); return; }
    /* the file names without their directories, so the reply stays one short line */
    const char *a = strrchr(paths[0], '/'), *b = nf > 1 ? strrchr(paths[1], '/') : a;
    th_reply("sdread kb=%u n=%d mem=%s ms=%lld rate=%llu rmax_ms=%.1f ravg_ms=%.2f over_4x=%u over_8x=%u "
             "rate0=%llu rate1=%llu files=%s%s%s reads=%u vreads=%u vrmax_ms=%lld",
             kb, nr, psram ? "psram" : "int", elapsed / 1000,
             elapsed ? bytes * 1000000 / (unsigned long long)elapsed : 0,
             rmax / 1000.0, nreads ? rsum / 1000.0 / nreads : 0.0, over4, over8, rate_i[0], rate_i[1],
             a + 1, nr > 1 ? "," : "", nr > 1 ? b + 1 : "", nreads, atomic_load(&reads), (long long)atomic_load(&rmax_us) / 1000);
}

/*
 * blocktime:MS   the audio task's work per block of 32 frames (725 us of sound) over MS
 *                milliseconds: everything between reading the input and writing the output
 *                (the voices, effects, recorder; not the waits for the codec).
 * Reply:
 *   TH> blocktime n=N avg_us=A max_us=M over_363=N over_544=N budget_us=725
 *   TH> blockparts pre=.. v0_block=.. v0_render=.. v0_chain=.. v1_..=.. delay=.. reverb=.. post=..
 *   TH> chainparts setup=.. env=.. dist=.. out=..   (both voices' chains, part by part)
 *   TH> otherparts trig=.. parse=.. mod=.. misc=..   (triggers, settings queues, modulation, the rest)
 *       (microseconds per block on average: External In and clearing; per voice the
 *       engine's block (the sampler's FIFO), its render and the shared chain; the delay;
 *       the output: preview, conversion, recorder)
 * over_363/over_544: blocks over half and three quarters of the budget.
 */
static atomic_uint bt_n, bt_over_half, bt_over_3q;
static atomic_llong bt_sum_us, bt_max_us;
static atomic_ullong bt_part[TH_P_N];     /* cycles per part, over the run */

/* the slowest block since "slowblock:reset", part by part (audio task only) */
static uint32_t sb_cur[TH_P_N], sb_worst[TH_P_N];
static int64_t sb_worst_us, sb_worst_at;
static volatile bool sb_reset;

IRAM_ATTR void th_part_hook(int part, uint32_t t0)
{
    const uint32_t c = (uint32_t)(th_cycles() - t0);
    atomic_fetch_add(&bt_part[part], (unsigned long long)c);
    sb_cur[part] += c;
}

/* (in flash: IRAM is nearly full) */
static __attribute__((noinline)) void worst(int64_t d, int64_t t0)
{
    sb_worst_us = d;
    sb_worst_at = t0;
    memcpy(sb_worst, sb_cur, sizeof(sb_worst));
}

__attribute__((optimize("Os"))) IRAM_ATTR void th_block_hook(int64_t t0)
{
    int64_t d = esp_timer_get_time() - t0;
    if (sb_reset) { sb_reset = false; sb_worst_us = 0; }
    if (d > sb_worst_us) worst(d, t0);
    memset(sb_cur, 0, sizeof(sb_cur));
    atomic_fetch_add(&bt_n, 1);
    atomic_fetch_add(&bt_sum_us, d);
    if (d > 363) atomic_fetch_add(&bt_over_half, 1);
    if (d > 544) atomic_fetch_add(&bt_over_3q, 1);
    long long m = atomic_load(&bt_max_us);
    while (d > m && !atomic_compare_exchange_weak(&bt_max_us, &m, d)) { }
}

/* slowblock: the slowest block's work and its parts (us) since the last slowblock:reset;
 * "rest": queues, matrix, triggers (the block less its parts) */
void th_slowblock(const char *val)
{
    if (val && strcmp(val, "reset") == 0) { sb_reset = true; th_reply("slowblock reset"); return; }
    uint32_t w[TH_P_N];
    memcpy(w, sb_worst, sizeof(w));
    double us[TH_P_N], sum = 0;
    for (int p = 0; p < TH_P_N; p++) us[p] = (double)w[p] / TH_CYCLES_PER_US;
    us[TH_P_V0_CHAIN] -= us[TH_P_V0_RENDER];
    us[TH_P_V1_CHAIN] -= us[TH_P_V1_RENDER];
    for (int p = 0; p < TH_P_SUB_FIRST; p++) sum += us[p];
    th_reply("slowblock us=%lld age_ms=%lld pre=%.0f v0_block=%.0f v0_render=%.0f v0_chain=%.0f "
             "v1_block=%.0f v1_render=%.0f v1_chain=%.0f delay=%.0f reverb=%.0f post=%.0f rest=%.0f "
             "chain_setup=%.0f chain_env=%.0f chain_dist=%.0f chain_out=%.0f trig=%.0f parse=%.0f mod=%.0f "
             "(play modes %.0f, pitch %.0f) misc=%.0f controls=%.0f",
             (long long)sb_worst_us, (long long)((esp_timer_get_time() - sb_worst_at) / 1000),
             us[TH_P_PRE], us[TH_P_V0_BLOCK], us[TH_P_V0_RENDER], us[TH_P_V0_CHAIN],
             us[TH_P_V1_BLOCK], us[TH_P_V1_RENDER], us[TH_P_V1_CHAIN], us[TH_P_DELAY],
             us[TH_P_REVERB], us[TH_P_POST], (double)sb_worst_us - sum,
             us[TH_P_CH_SETUP], us[TH_P_CH_ENV], us[TH_P_CH_DIST], us[TH_P_CH_OUT],
             us[TH_P_TRIG], us[TH_P_PARSE], us[TH_P_MOD], us[TH_P_MOD_PM], us[TH_P_MOD_PITCH],
             us[TH_P_MISC], us[TH_P_CONTROLS]);
}

void th_blocktime(const char *val)
{
    int ms = atoi(val);
    if (ms <= 0 || ms > 600000) { th_reply("err blocktime: MS 1-600000"); return; }
    atomic_store(&bt_n, 0); atomic_store(&bt_sum_us, 0); atomic_store(&bt_max_us, 0);
    atomic_store(&bt_over_half, 0); atomic_store(&bt_over_3q, 0);
    for (int p = 0; p < TH_P_N; p++) atomic_store(&bt_part[p], 0);
    vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1);
    unsigned n = atomic_load(&bt_n);
    th_reply("blocktime n=%u avg_us=%.1f max_us=%lld over_363=%u over_544=%u budget_us=725", n,
             n ? (double)atomic_load(&bt_sum_us) / n : 0.0, (long long)atomic_load(&bt_max_us),
             atomic_load(&bt_over_half), atomic_load(&bt_over_3q));
    /* the parts' averages per block (a voice's parts count only while it plays, its block
     * still divides by all blocks); the rest of the block: queues, matrix, triggers */
    double us[TH_P_N];
    for (int p = 0; p < TH_P_N; p++)
        us[p] = n ? (double)atomic_load(&bt_part[p]) / TH_CYCLES_PER_US / n : 0.0;
    us[TH_P_V0_CHAIN] -= us[TH_P_V0_RENDER];   /* timed with the render in it */
    us[TH_P_V1_CHAIN] -= us[TH_P_V1_RENDER];
    th_reply("blockparts pre=%.1f v0_block=%.1f v0_render=%.1f v0_chain=%.1f v1_block=%.1f "
             "v1_render=%.1f v1_chain=%.1f delay=%.1f reverb=%.1f post=%.1f", us[TH_P_PRE], us[TH_P_V0_BLOCK],
             us[TH_P_V0_RENDER], us[TH_P_V0_CHAIN], us[TH_P_V1_BLOCK], us[TH_P_V1_RENDER],
             us[TH_P_V1_CHAIN], us[TH_P_DELAY], us[TH_P_REVERB], us[TH_P_POST]);
    th_reply("chainparts setup=%.1f env=%.1f dist=%.1f out=%.1f", us[TH_P_CH_SETUP], us[TH_P_CH_ENV],
             us[TH_P_CH_DIST], us[TH_P_CH_OUT]);
    th_reply("otherparts trig=%.1f parse=%.1f mod=%.1f (play modes %.1f, pitch %.1f) misc=%.1f controls=%.1f",
             us[TH_P_TRIG], us[TH_P_PARSE], us[TH_P_MOD], us[TH_P_MOD_PM], us[TH_P_MOD_PITCH],
             us[TH_P_MISC], us[TH_P_CONTROLS]);
}
