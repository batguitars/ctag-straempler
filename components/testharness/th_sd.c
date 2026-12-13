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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "ff.h"
#include "testharness.h"

#define BLOCK 8192
#define BENCH_FILE "/SDBENCH.TMP"

/* ---- the voices' reads (hook in audio.c's file reader tasks) ---- */
static atomic_uint reads, r_over_40;
static atomic_llong rmax_us;

int64_t th_now_us(void) { return esp_timer_get_time(); }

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
