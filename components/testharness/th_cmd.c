/*
 * Test harness commands, shared by the firmware (serial console) and the desktop simulator
 * (--script), so a test script means the same on both.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "freertos/queue.h"
#include "menu_config.h"
#include "ui_events.h"
#include "esp_timer.h"
#include "testharness.h"
#include "card_retry.h"
#include "cv_cal.h"
#include "display.h"
#include "wifi.h"

// from spi_per.h (drivers component): a codec register write through the ULP
int spiPerCodecWrite(uint16_t word);
int spiPerCodecSetup(void);
// from i2s_per.h: the format bits ESP-IDF v4.1 and v5.5 set differently
void i2sPerSetFormatBits(const int bits[6]);
void i2sPerGetFormatBits(int bits[6]);
// from audio.h (the audio component requires this one, so not included from there)
void releaseAudioFile(const char *file);
void audioInjectReadError(int vid);
uint32_t audioCodecRepairs(void);
uint32_t audioI2sStalls(void);
uint32_t audioLateBlocks(void);
void audioI2sPrefill(void);
#include "esp_log.h"
#include "macro_osc.h"
#include "worm.h"
#include "link_sync.h"
#include "audio.h"
#include "textentry.h"
#include "menu_playview.h"
#ifndef STRAEMPLER_SIM
#include "esp_rom_sys.h"
#endif

// "wifistress": restarts the radio once a second (a calibration and a connect attempt each
// time), counting what the audio side saw meanwhile
static volatile bool stress_running;
static void wifistress_task(void *arg)
{
    const int n = *(int *)arg;
    const uint32_t rep0 = audioCodecRepairs(), st0 = audioI2sStalls(), late0 = audioLateBlocks();
    for (int i = 0; i < n; i++) {
        wifiTestRestart();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGW("TH", "wifistress done restarts=%d codec_repairs=%lu i2s_stalls=%lu late_blocks=%lu", n,
             (unsigned long)(audioCodecRepairs() - rep0), (unsigned long)(audioI2sStalls() - st0),
             (unsigned long)(audioLateBlocks() - late0));
    stress_running = false;
    vTaskDelete(NULL);
}
#ifndef STRAEMPLER_SIM
#include "esp_debug_helpers.h"
#include "sdkconfig.h"
#endif

static QueueHandle_t ui_queue;

void th_init(QueueHandle_t q) { ui_queue = q; }

void th_reply(const char *fmt, ...)
{
    /* one line per printf call, so it does not mix with log lines from other tasks */
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    printf("TH> %s\n", buf);
    fflush(stdout);
}

static void sleep_ms(int ms)
{
    if (ms > 0) vTaskDelay(pdMS_TO_TICKS(ms) > 0 ? pdMS_TO_TICKS(ms) : 1);
}

static void post(ui_ev_t event)
{
    ui_ev_ts_t ev = { .event = event, .event_data = (void *)(uintptr_t)(uint32_t)esp_timer_get_time() };
    if (ui_queue) xQueueSend(ui_queue, &ev, pdMS_TO_TICKS(1000));
}

/* the UI loop (ui.c) ignores button edges less than 120 ms apart and reports a long press
 * when the button is held for longPressMs() (Settings > Long Press) */
static int64_t last_press_us;

/* Encoder commands first end the screensaver: woken by the encoder, it would take the
 * command's first action for itself (as it should for people) and send scripts down the
 * wrong menu. The UI loop handles the events in order, so this comes first. */
static void wake_screen(void)
{
    post(EV_SCREENSAVER_STOP);
}

static void press(int hold_ms)
{
    wake_screen();
    last_press_us = esp_timer_get_time();
    post(EV_ENC1_BT_DWN);
    sleep_ms(hold_ms);
    post(EV_ENC1_BT_UP);
    sleep_ms(200);
}

const char *volatile th_stage = "";      // TH_STAGE

/* the text entry (textentry.h): turns to an item the shorter way round and presses it, as
 * a person would; a character of another group goes through that group's button first */
static int te_go(int item)
{
    for (int tries = 0; tries < 3; tries++) {
        int clicks, via;
        if (!te_active() || te_route(item, &clicks, &via) != 0) return -1;
        for (int i = 0; i < (clicks < 0 ? -clicks : clicks); i++) {
            post(clicks > 0 ? EV_ENC1_FWD : EV_ENC1_BWD);
            sleep_ms(60);
        }
        sleep_ms(100);
        press(100);
        if (!via) return 0;
    }
    return -1;
}

#ifndef STRAEMPLER_SIM
typedef struct {
    int ms;
    int64_t own, took;
    TaskHandle_t asked;
} core0_t;

// which task has core 0, sampled from core 1 a hundred times a second, a line a second. Printed past the
// console's driver and its lock: what holds up the rest of core 0 does not hold up this
static void watch_task(void *arg)
{
    const int secs = (int)(intptr_t)arg;
    for (int s = 0; s < secs; s++) {
        struct { TaskHandle_t h; char name[12]; int n; } who[12] = {0};
        int others = 0;
        for (int k = 0; k < 100; k++) {
            vTaskDelay(1);
            TaskHandle_t h = xTaskGetCurrentTaskHandleForCore(0);
            int i = 0;
            while (i < 12 && who[i].h && who[i].h != h) i++;
            if (i == 12) { others++; continue; }
            if (!who[i].h) { who[i].h = h; snprintf(who[i].name, sizeof(who[i].name), "%s", pcTaskGetName(h)); }
            who[i].n++;
        }
        worm_stats_t w[2];
        worm_stats(0, &w[0], false);
        worm_stats(1, &w[1], false);
        esp_rom_printf("\nW> %d", s + 1);
        for (int i = 0; i < 12 && who[i].h; i++) esp_rom_printf(" %s=%d", who[i].name, who[i].n);
        esp_rom_printf(" others=%d | uiq=%d frames=%u/%u renders=%u/%u late=%u/%u busy=%u/%u speed=%d/%d stage=%s\n", others,
                       ui_queue ? (int)uxQueueMessagesWaiting(ui_queue) : -1, playViewScopeFrames(0), playViewScopeFrames(1), (unsigned)w[0].renders, (unsigned)w[1].renders,
                       (unsigned)w[0].lates, (unsigned)w[1].lates, w[0].busy_us, w[1].busy_us, (int)(w[0].speed * 100), (int)(w[1].speed * 100), th_stage);
    }
    esp_rom_printf("\nW> end\n");
    vTaskDelete(NULL);
}

static void core0_task(void *arg)
{
    core0_t *c = arg;
    const int64_t from = esp_timer_get_time(), until = from + c->ms * 1000;
    c->own = 0;
    for (int64_t t = from, now; t < until; t = now) {
        now = esp_timer_get_time();
        if (now - t < 8) c->own += now - t;     // (longer: another task or an interrupt in between)
    }
    c->took = esp_timer_get_time() - from;
    xTaskNotifyGive(c->asked);
    vTaskDelete(NULL);
}
#endif

int th_exec(const char *cmd, const char *val)
{
    int n = val ? atoi(val) : 1;
    if (strcmp(cmd, "fwd") == 0 || strcmp(cmd, "bwd") == 0 || strcmp(cmd, "ffwd") == 0 || strcmp(cmd, "fbwd") == 0) {
        /* fwd:N, bwd:N: clicks 60 ms apart (one step each); ffwd:N, fbwd:N: turned fast,
         * 20 ms apart (the menus take bigger steps: encoderSteps) */
        const int fast = cmd[0] == 'f' && cmd[1] != 'w';
        const int forward = cmd[fast ? 1 : 0] == 'f';
        wake_screen();
        for (int i = 0; i < n; i++) {
            post(forward ? EV_ENC1_FWD : EV_ENC1_BWD);
            sleep_ms(fast ? 20 : 60);
        }
        sleep_ms(150);
    } else if (strcmp(cmd, "lfwd") == 0 || strcmp(cmd, "lbwd") == 0) {
        /* late clicks: turned slowly, 60 ms apart, but handed over all at once, as when the
         * screen's task was busy meanwhile: still one step each */
        wake_screen();
        const uint32_t now = (uint32_t)esp_timer_get_time();
        for (int i = 0; i < n; i++) {
            ui_ev_ts_t ev = { .event = cmd[1] == 'f' ? EV_ENC1_FWD : EV_ENC1_BWD,
                              .event_data = (void *)(uintptr_t)(now - (uint32_t)(n - 1 - i) * 60000u) };
            if (ui_queue) xQueueSend(ui_queue, &ev, pdMS_TO_TICKS(1000));
        }
        sleep_ms(150);
    } else if (strcmp(cmd, "lpress") == 0 || strcmp(cmd, "llong") == 0) {
        /* late presses: 100 ms each (llong: 0.1 s longer than a long press takes), 200 ms apart, handed over all at once */
        const uint32_t hold = cmd[1] == 'l' ? (longPressMs() + 100) * 1000 : 100000, each = hold + 200000;
        wake_screen();
        const uint32_t start = (uint32_t)esp_timer_get_time() - (uint32_t)n * each;
        for (int i = 0; i < 2 * n; i++) {
            const uint32_t at = start + (uint32_t)(i / 2) * each + (i & 1 ? hold : 0);
            ui_ev_ts_t ev = { .event = i & 1 ? EV_ENC1_BT_UP : EV_ENC1_BT_DWN, .event_data = (void *)(uintptr_t)at };
            if (ui_queue) xQueueSend(ui_queue, &ev, pdMS_TO_TICKS(1000));
        }
        last_press_us = esp_timer_get_time();
        sleep_ms(200);
    } else if (strcmp(cmd, "type") == 0 && val) {
        /* type:TEXT: types TEXT in the text entry on the screen (%XX: the character of hex
         * code XX, e.g. %20 a space, %25 a percent sign) */
        wake_screen();
        for (const char *p = val; *p; p++) {
            int c = (unsigned char)*p;
            if (c == '%' && p[1] && p[2]) {
                char hex[3] = {p[1], p[2], 0};
                c = (int)strtol(hex, NULL, 16);
                p += 2;
            }
            if (te_go(c) != 0) {
                th_reply("err type: '%c' cannot be typed here", c);
                return 1;
            }
        }
    } else if (strcmp(cmd, "key") == 0 && val) {
        /* key:save|delete|cancel|abc|ABC|123|sym: presses that button of the text entry */
        static const char *const keys[] = {"save", "cancel", "delete", "abc", "ABC", "123", "sym"};
        static const int items[] = {TE_SAVE, TE_CANCEL, TE_DELETE, TE_GROUP, TE_GROUP + 1, TE_GROUP + 2,
                                    TE_GROUP + 3};
        int k = -1;
        for (int i = 0; i < 7; i++)
            if (strcmp(val, keys[i]) == 0) k = i;
        wake_screen();
        if (k < 0 || te_go(items[k]) != 0) {
            th_reply("err key: %s is not a button of a text entry on the screen", val);
            return 1;
        }
    } else if (strcmp(cmd, "press") == 0) {
        press(val ? n : 100);       // press:MS: held for MS
    } else if (strcmp(cmd, "long") == 0) {
        press(longPressMs() + 400);
    } else if (strcmp(cmd, "press2") == 0) {
        /* two short presses, the first one's long-press timer running out just as the second
         * comes (400 ms apart, or the second waiting while a page is drawn) */
        press(50);
        sleep_ms(50);
        last_press_us = esp_timer_get_time();
        post(EV_ENC1_BT_DWN);
        post(EV_TIMER_ONE_SHOT);
        sleep_ms(50);
        post(EV_ENC1_BT_UP);
        sleep_ms(200);
    } else if (strcmp(cmd, "tab") == 0 && val) {
        /* tab:NAME: back to the main menu (long presses), then to the tab and a press, as a
         * person would; the main menu keeps its tab between visits, so a plain fwd:N depends
         * on where it was left. tab:main only goes back. */
        static const char *const tabs[] = {"play", "sample", "rec", "tape", "preset", "more", "main"};
        int t = -1;
        for (int i = 0; i < 7; i++)
            if (strcmp(val, tabs[i]) == 0) t = i;
        if (t < 0) {
            th_reply("err tab: play, sample, rec, tape, preset, more or main");
            return 1;
        }
        for (int i = 0; i < 10 && !th_at_main(); i++) {
            press(longPressMs() + 400);
            sleep_ms(300);
        }
        if (!th_at_main()) {
            th_reply("err tab: the main menu was not reached");
            return 1;
        }
        if (t < 6) {
            int d = t - th_main_tab();
            if (d) wake_screen();
            for (int i = 0; i < (d < 0 ? -d : d); i++) {
                post(d > 0 ? EV_ENC1_FWD : EV_ENC1_BWD);
                sleep_ms(60);
            }
            sleep_ms(150);
            press(100);
        }
    } else if (strcmp(cmd, "wait") == 0) {
        sleep_ms(n);
    } else if (strcmp(cmd, "state") == 0) {
        char *json = th_state_json();
        printf("TH> state %s\n", json ? json : "null");
        fflush(stdout);
        free(json);
    } else if (strcmp(cmd, "shot") == 0) {
        th_fb_shot();
    } else if (strcmp(cmd, "idle") == 0) {
        /* the clock redraws every second, so quiet times are short */
        int quiet_ms = val ? n : 300;
        /* a button press starts the UI's long-press timer, and some menus draw only
         * when it fires (the preset list, for one): wait for it first */
        int64_t timer_done = last_press_us + (longPressMs() + 50) * 1000LL;
        while (esp_timer_get_time() < timer_done) sleep_ms(20);
        int64_t end = esp_timer_get_time() + 10 * 1000000LL;
        while (esp_timer_get_time() - display_fb_last_write_us() < quiet_ms * 1000LL) {
            if (esp_timer_get_time() > end) {
                th_reply("err idle: the display did not stay unchanged for %d ms", quiet_ms);
                return 1;
            }
            sleep_ms(20);
        }
    } else if (strcmp(cmd, "reboot") == 0 && (!val || strcmp(val, "nowifi") == 0)) {
        if (val) wifiTestUnreachableOnce();   // reboot:nowifi: start once without a network
        th_reply("rebooting");
        th_platform_reboot();
        th_reply("err reboot is not available here");
    } else if (strcmp(cmd, "trig") == 0 && n >= 1 && n <= 2) {
        th_trig_set(n - 1, 1);
        sleep_ms(10);
        th_trig_set(n - 1, -1);
        sleep_ms(10);
    } else if (strcmp(cmd, "gate") == 0 && val && strchr(val, '=') && n >= 1 && n <= 2
               && (strcmp(strchr(val, '=') + 1, "on") == 0 || strcmp(strchr(val, '=') + 1, "off") == 0)) {
        // gate:N=on / gate:N=off: high (low) until changed, without waiting, so long sounds
        // can be held while rec: records them in pieces
        th_trig_set(n - 1, strcmp(strchr(val, '=') + 1, "on") == 0 ? 1 : -1);
        sleep_ms(10);
    } else if (strcmp(cmd, "gate") == 0 && val && strchr(val, '=') && n >= 1 && n <= 2) {
        th_trig_set(n - 1, 1);
        sleep_ms(atoi(strchr(val, '=') + 1));
        th_trig_set(n - 1, -1);
        sleep_ms(10);
    } else if (strcmp(cmd, "cv") == 0 && val && strchr(val, '=') && n >= 1 && n <= TH_CV_CHANNELS) {
        const char *v = strchr(val, '=') + 1;
        // cv:N=off: the input again; cv:N=sweep: up and down, a new value each block
        th_cv_set(n - 1, strcmp(v, "off") == 0 ? -1 : strcmp(v, "sweep") == 0 ? TH_CV_SWEEP : atoi(v));
        sleep_ms(5);
    } else if (strcmp(cmd, "rec") == 0 && val) {
        th_rec_start(n);
    } else if (strcmp(cmd, "cvstat") == 0 && val && n >= 10 && n <= 10000) {
        // CV 1-4 over n ms, measured as More > Calibrate CV measures: mean, SD, min, max
        cv_measure_t m;
        audioCVMeasureStart();
        sleep_ms(n);
        audioCVMeasureEnd(&m);
        for (int ch = 0; ch < CV_CAL_JACKS; ch++)
            th_reply("cvstat %d n=%d mean=%.2f sd=%.2f min=%u max=%u volts=%.4f", ch + 1, m.n, (double)m.mean[ch],
                     (double)m.sd[ch], m.min[ch], m.max[ch],
                     (double)((m.mean[ch] - cv_cal.zero[ch]) / cv_cal.counts_per_volt[ch]));
    } else if (strcmp(cmd, "inlevel") == 0 && val) {
        th_inlevel(n);
    } else if (strcmp(cmd, "i2s") == 0) {
        // i2s:ABCD[EF] sets rx_msb_right, rx_msb_shift, tx_msb_right, tx_msb_shift[,
        // rx_right_first, tx_right_first] (0, 1, or x: keep); i2s alone reports them
        int bits[6] = {-1, -1, -1, -1, -1, -1};
        if (val) {
            size_t len = strlen(val);
            if ((len != 4 && len != 6) || strspn(val, "01x") != len) {
                th_reply("err i2s: four or six of 0, 1 or x (rx_msb_right rx_msb_shift tx_msb_right"
                         " tx_msb_shift rx_right_first tx_right_first)");
                return 1;
            }
            for (size_t i = 0; i < len; i++) bits[i] = val[i] == 'x' ? -1 : val[i] - '0';
            i2sPerSetFormatBits(bits);
            sleep_ms(20);
        }
        i2sPerGetFormatBits(bits);
        th_reply("i2s rx_msb_right=%d rx_msb_shift=%d tx_msb_right=%d tx_msb_shift=%d"
                 " rx_right_first=%d tx_right_first=%d", bits[0], bits[1], bits[2], bits[3], bits[4], bits[5]);
    } else if (strcmp(cmd, "tone") == 0 && val) {
        th_tone(val);
        sleep_ms(30);
    } else if (strcmp(cmd, "codec") == 0 && val) {
        // a WM8731 register write, e.g. codec:0217 (right line in, 0 dB, unmuted)
        // codec:setup sends the codec's whole start-up setup again (as the audio task's repair)
        unsigned long w = strtoul(val, NULL, 16);
        if (strcmp(val, "setup") == 0) {
            if (spiPerCodecSetup() != 0) th_reply("err codec: the ULP did not send the setup");
            else th_reply("codec setup sent");
        } else if (w == 0 || w > 0x1fff)
            th_reply("err codec: a word in hex, (register << 9) | data, register 0 to 15, or setup");
        else if (spiPerCodecWrite((uint16_t)w) != 0) th_reply("err codec: the ULP did not send it");
        else th_reply("codec %04lx sent", w);
    } else if (strcmp(cmd, "cardstop") == 0 && val) {      // (card_retry.h) the card gives no data until it was started N times
        cardStop(atoi(val));
        th_reply("cardstop %d", atoi(val));
#ifndef STRAEMPLER_SIM
    } else if (strcmp(cmd, "cardcut") == 0 && val) {       // the next N reads with the card's data line cut
        cardCut(atoi(val));
        th_reply("cardcut %d", atoi(val));
#endif
    } else if (strcmp(cmd, "sdbench") == 0 && val) {
        th_sdbench(val);
    } else if (strcmp(cmd, "sdread") == 0 && val) {
        th_sdread(val);
    } else if (strcmp(cmd, "tapebench") == 0 && val) {
        th_tapebench(val);
    } else if (strcmp(cmd, "tape") == 0 && val) {
        th_tape(val);
    } else if (strcmp(cmd, "slowblock") == 0) {
        th_slowblock(val);
    } else if (strcmp(cmd, "blocktime") == 0 && val) {
        th_blocktime(val);
    } else if (strcmp(cmd, "link") == 0 && val) {
        // Ableton Link: link:on, link:off, link:126.5 (the session's tempo); the state has "link"
        // Link Audio: link:channels lists what is offered, link:from=I/V[/MS] takes channel I for voice V
        // (1, 2) with MS in hand (-1, -2, -4: so many beats late), link:from=off gives the voice its own source back
        bool ok = true;
        int i, v, ms = 0;
        char name[64];
        if (strcmp(val, "channels") == 0) {
            for (i = 0; link_audio_channel(i, name, sizeof(name)); i++) th_reply("channel %d %s", i, name);
        }
        else if (strcmp(val, "from=off") == 0) ok = link_audio_take(-1, -1, 0);
        else if (sscanf(val, "from=%d/%d/%d", &i, &v, &ms) >= 2) ok = i >= 0 && link_audio_take(i, v - 1, ms);
        else if (atof(val) > 0) link_tempo(atof(val));
        else ok = link_set(strcmp(val, "on") == 0, audioTempo(NULL));
        if (ok) th_reply("link %s", val);
        else th_reply("err link: not started");
    } else if (strcmp(cmd, "i2sprefill") == 0) {
        // the spare output buffers filled with silence (the audio task logs how many)
        audioI2sPrefill();
        th_reply("i2sprefill requested");
    } else if (strcmp(cmd, "wifi") == 0 && val && (strcmp(val, "off") == 0 || strcmp(val, "on") == 0)) {
        // wifi:off stops the radio with no retries; wifi:on starts it again (a control run)
        wifiTestOff(strcmp(val, "off") == 0);
        th_reply("wifi %s", val);
    } else if (strcmp(cmd, "wifistress") == 0 && n >= 1 && n <= 3600) {
        // wifistress:N restarts the radio N times, once a second, in a task of its own (the
        // harness stays free: gates can be pulsed meanwhile); at the end it logs what the
        // audio side saw meanwhile: "TH: wifistress done ..."
        static int stress_n;
        if (stress_running) {
            th_reply("err wifistress: already running");
        } else {
            stress_n = n;
            stress_running = true;
            if (xTaskCreatePinnedToCore(wifistress_task, "th_wifistress", 3072, &stress_n, 4, NULL, 0) != pdPASS) {
                stress_running = false;
                th_reply("err wifistress: no task");
            } else {
                th_reply("wifistress started restarts=%d", n);
            }
        }
    } else if (strcmp(cmd, "heap") == 0) {
        // free memory: internal RAM (malloc's) and PSRAM, the largest block, the lowest ever
        th_reply("heap internal_free=%u internal_largest=%u internal_min=%u psram_free=%u psram_largest=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
#if !defined(STRAEMPLER_SIM)
        if (val && strcmp(val, "regions") == 0) heap_caps_print_heap_info(MALLOC_CAP_INTERNAL);
#endif
    } else if (strcmp(cmd, "tasks") == 0) {
        // every task's state, priority, core and stack left, then every task's backtrace
        // (a frozen screen: where its task waits or spins)
#if !defined(STRAEMPLER_SIM) && CONFIG_FREERTOS_USE_TRACE_FACILITY
        EXT_RAM_BSS_ATTR static TaskStatus_t st[40];
        UBaseType_t n = uxTaskGetSystemState(st, 40, NULL);
        static const char *const states[] = {"running", "ready", "blocked", "suspended", "deleted", "invalid"};
        for (UBaseType_t i = 0; i < n; i++) {
            BaseType_t core = xTaskGetCoreID(st[i].xHandle);
            th_reply("task %-16s %-9s prio=%u core=%d stack_left=%u", st[i].pcTaskName,
                     states[st[i].eCurrentState < 5 ? st[i].eCurrentState : 5],
                     (unsigned)st[i].uxCurrentPriority, core == tskNO_AFFINITY ? -1 : (int)core,
                     (unsigned)st[i].usStackHighWaterMark);
        }
        fflush(stdout);
        esp_backtrace_print_all_tasks(24);
#else
        th_reply("err tasks: on the module's test build only");
#endif
    } else if (strcmp(cmd, "drawstats") == 0) {
        // where drawing's time went since the last reset (val "reset": from now)
        display_stats_t d;
        display_stats(&d, val && strcmp(val, "reset") == 0);
        th_reply("drawstats panel_ms=%.1f copy_ms=%.1f pixels=%llu pixel_calls=%lu data_calls=%lu rep_calls=%lu",
                 d.panel_us / 1000.0, d.copy_us / 1000.0, (unsigned long long)d.pixels,
                 (unsigned long)d.pixel_calls, (unsigned long)d.data_calls, (unsigned long)d.rep_calls);
    } else if (strcmp(cmd, "mostats") == 0) {
        // the Macro Osc render task: blocks rendered, late, its time per block (val "reset":
        // counts from now)
        macro_osc_stats_t s0, s1;
        const bool reset = val && strcmp(val, "reset") == 0;
        macro_osc_stats(0, &s0, reset);
        macro_osc_stats(1, &s1, reset);
        th_reply("mostats async=%d v0_renders=%u v0_late=%u v0_waits=%u v0_avg_us=%.1f v0_max_us=%u "
                 "v0_late_run_max=%u v0_start_max_us=%u "
                 "v1_renders=%u v1_late=%u v1_waits=%u v1_avg_us=%.1f v1_max_us=%u "
                 "v1_late_run_max=%u v1_start_max_us=%u", s0.async,
                 s0.renders, s0.lates, s0.waits, s0.avg_us, s0.max_us, s0.late_run_max, s0.start_max_us,
                 s1.renders, s1.lates, s1.waits, s1.avg_us, s1.max_us, s1.late_run_max, s1.start_max_us);
    } else if (strcmp(cmd, "moslow") == 0) {
        // the last renders that started late (> 1.5 ms after the request) and blocks that
        // went silent: when, what core 0 ran, the background job's stage (val "reset": then
        // forget them)
#if CONFIG_STRAEMPLER_TEST_HARNESS
        macro_osc_slow_report(val && strcmp(val, "reset") == 0);
#else
        th_reply("err moslow: on the module's test build only");
#endif
    } else if (strcmp(cmd, "macroosc") == 0) {
        // the Macro Osc models' time on this CPU (val: blocks per model, 'p': PSRAM)
#ifdef STRAEMPLER_SIM
        th_reply("err macroosc: on the module only");
#else
        macro_osc_bench(val ? atoi(val) : 1000, val && strchr(val, 'p') != NULL);
#endif
    } else if (strcmp(cmd, "wormbench") == 0) {
        // the WORM modes' time on this CPU (val: blocks per mode[,speed in percent[,mode (0: all)
        // [,the other voice's mode (0: the same)[,blocks a turn]]]]: with a fourth, two voices)
#ifdef STRAEMPLER_SIM
        th_reply("err wormbench: on the module only");
#else
        int blocks = 1000, speed = 100, only = 0, other = -1, turn = 4;
        if (val) sscanf(val, "%d,%d,%d,%d,%d", &blocks, &speed, &only, &other, &turn);
        worm_stats_t used[2];
        worm_stats(0, &used[0], false);
        worm_stats(1, &used[1], false);
        if (used[0].renders + used[1].renders) th_reply("err wormbench: a voice has played the WORM (start the module again)");
        else if (other >= 0) worm_bench_pair(blocks, speed * 0.01f, only - 1, other - 1, turn);
        else worm_bench(blocks, speed * 0.01f, only - 1);
#endif
    } else if (strcmp(cmd, "wormstats") == 0) {
        // as mostats, of the WORM's render task: a line for each voice
        const bool reset = val && strcmp(val, "reset") == 0;
        for (int v = 0; v < 2; v++) {
        worm_stats_t w;
        worm_stats(v, &w, reset);
        th_reply("wormstats voice=%d started=%d renders=%u late=%u late_run_max=%u avg_us=%.1f max_us=%u speed=%.3f stack_free=%u busy_us=%u",
                 v, worm_started(), w.renders, w.lates, w.late_run_max, w.avg_us, w.max_us, w.speed, w.stack_free, w.busy_us);
        }
    } else if (strcmp(cmd, "wormbusy") == 0 && val) {
        worm_busy_max(atoi(val));
        th_reply("wormbusy %d", atoi(val));
    } else if (strcmp(cmd, "core0") == 0) {
        // the part of core 0 that nothing above priority 1 takes, over val ms (this task there meanwhile)
#ifdef STRAEMPLER_SIM
        th_reply("err core0: on the module only");
#else
        // (in a task of its own: this one is on either core)
        core0_t c = {.ms = val ? atoi(val) : 1000, .asked = xTaskGetCurrentTaskHandle()};
        c.ms = c.ms < 10 ? 10 : c.ms > 10000 ? 10000 : c.ms;
        if (xTaskCreatePinnedToCore(core0_task, "th_core0", 2048, &c, 1, NULL, 0) != pdPASS) th_reply("err core0: no task");
        else {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            th_reply("core0 free_pct=%.1f ms=%d", 100.0 * c.own / c.took, (int)(c.took / 1000));
        }
#endif
    } else if (strcmp(cmd, "core0watch") == 0) {
#ifdef STRAEMPLER_SIM
        th_reply("err core0watch: on the module only");
#else
        const int secs = val ? atoi(val) : 60;
        if (secs < 1 || secs > 3600 || xTaskCreatePinnedToCore(watch_task, "th_watch", 3072, (void *)(intptr_t)secs, 22, NULL, 1) != pdPASS)
            th_reply("err core0watch: no task");
#endif
    } else if (strcmp(cmd, "readfail") == 0 && val && (val[0] == '1' || val[0] == '2') && !val[1]) {
        // the voice's next card read fails as a card error does
        audioInjectReadError(val[0] - '1');
        th_reply("readfail %c set", val[0]);
    } else if (strcmp(cmd, "freq") == 0) {
        th_freq_report();
    } else if (strcmp(cmd, "recsave") == 0 && val) {
        th_rec_save(val);
    } else if (strcmp(cmd, "audio") == 0) {
        th_audio_report();
    } else if (strcmp(cmd, "saver") == 0) {
        post(EV_SCREENSAVER_START);
        sleep_ms(300);
    } else if (strcmp(cmd, "mv") == 0 && val && strchr(val, '=')) {
        // renames a file on the card (paths from the card's root), e.g. to take a slot's
        // sound away and give it back; a voice playing it lets go of it first (FatFS does not
        // rename an open file)
        char from[96], to[96];
        const char *eq = strchr(val, '=');
        snprintf(from, sizeof(from), "%.*s", (int)(eq - val), val);
        releaseAudioFile(from);
        snprintf(from, sizeof(from), "/sdcard%.*s", (int)(eq - val), val);
        snprintf(to, sizeof(to), "/sdcard%s", eq + 1);
        if (rename(from, to) != 0) th_reply("err mv: cannot rename %s to %s", from, to);
        else th_reply("moved %s to %s", from, to);
    } else if (strcmp(cmd, "rm") == 0 && val && val[0] == '/') {
        // deletes a file on the card (path from the card's root), e.g. a test's recordings
        char path[96];
        releaseAudioFile(val);
        snprintf(path, sizeof(path), "/sdcard%s", val);
        if (remove(path) != 0) th_reply("err rm: cannot delete %s", path);
        else th_reply("deleted %s", path);
    } else if (strcmp(cmd, "get") == 0 && val && val[0] == '/') {
        th_file_get(val);
    } else if (strcmp(cmd, "put") == 0 && val) {
        th_file_put_begin(val);
    } else if (strcmp(cmd, "putdata") == 0 && val) {
        th_file_put_data(val);
    } else if (strcmp(cmd, "putend") == 0) {
        th_file_put_end();
    } else if (strcmp(cmd, "ping") == 0) {
        th_reply("pong");
    } else {
        return 0;
    }
    return 1;
}

void th_exec_line(const char *line)
{
    char *s = strdup(line), *save = NULL;
    if (!s) return;
    for (char *tok = strtok_r(s, " \t\r\n", &save); tok; tok = strtok_r(NULL, " \t\r\n", &save)) {
        char *val = strchr(tok, ':');
        if (val) *val++ = '\0';
        if (!th_exec(tok, val)) th_reply("err unknown command '%s'", tok);
    }
    free(s);
    th_reply("done");
}
