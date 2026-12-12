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
#include "freertos/queue.h"
#include "ui_events.h"
#include "testharness.h"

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
    ui_ev_ts_t ev = { .event = event, .event_data = NULL };
    if (ui_queue) xQueueSend(ui_queue, &ev, pdMS_TO_TICKS(1000));
}

/* the UI loop (ui.c) ignores button edges less than 120 ms apart and reports a long press
 * when the button is held for 500 ms */
static void press(int hold_ms)
{
    post(EV_ENC1_BT_DWN);
    sleep_ms(hold_ms);
    post(EV_ENC1_BT_UP);
    sleep_ms(200);
}

int th_exec(const char *cmd, const char *val)
{
    int n = val ? atoi(val) : 1;
    if (strcmp(cmd, "fwd") == 0 || strcmp(cmd, "bwd") == 0) {
        for (int i = 0; i < n; i++) {
            post(cmd[0] == 'f' ? EV_ENC1_FWD : EV_ENC1_BWD);
            sleep_ms(60);
        }
        sleep_ms(150);
    } else if (strcmp(cmd, "press") == 0) {
        press(100);
    } else if (strcmp(cmd, "long") == 0) {
        press(800);
    } else if (strcmp(cmd, "wait") == 0) {
        sleep_ms(n);
    } else if (strcmp(cmd, "state") == 0) {
        char *json = th_state_json();
        printf("TH> state %s\n", json ? json : "null");
        fflush(stdout);
        free(json);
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
