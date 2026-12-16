/*
 * Simulator: ESP-IDF runtime pieces the firmware uses (logging, error names, heap figures,
 * esp_timer, restart).
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include "esp_log.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"

uint64_t sim_time_us(void);

/* ---- logging ---- */

static esp_log_level_t log_level = ESP_LOG_INFO;
static pthread_mutex_t log_m = PTHREAD_MUTEX_INITIALIZER;

uint32_t esp_log_timestamp(void) { return (uint32_t)(sim_time_us() / 1000); }

void esp_log_level_set(const char *tag, esp_log_level_t level)
{
    if (tag && strcmp(tag, "*") == 0) log_level = level;
}

void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...)
{
    if (level > log_level) return;
    static const char letters[] = "-EWIDV";
    static const char *colors[] = { "", "\033[0;31m", "\033[0;33m", "\033[0;32m", "", "" };
    int tty = isatty(STDOUT_FILENO);
    va_list ap;
    va_start(ap, format);
    pthread_mutex_lock(&log_m);
    /* the line goes out in pieces: hold stdout's own lock, which printf takes too, so a
     * harness reply ("TH> ready", "TH> done") from another thread cannot land inside it;
     * th.py would not see it as a line of its own and wait for it (an intermittent hang) */
    flockfile(stdout);
    if (tty) fputs(colors[level], stdout);
    printf("%c (%u) %s: ", letters[level], esp_log_timestamp(), tag);
    vprintf(format, ap);
    if (tty && colors[level][0]) fputs("\033[0m", stdout);
    putchar('\n');
    fflush(stdout);
    funlockfile(stdout);
    pthread_mutex_unlock(&log_m);
    va_end(ap);
}

const char *esp_err_to_name(esp_err_t code)
{
    switch (code) {
    case ESP_OK: return "ESP_OK";
    case ESP_FAIL: return "ESP_FAIL";
    case ESP_ERR_NO_MEM: return "ESP_ERR_NO_MEM";
    case ESP_ERR_INVALID_ARG: return "ESP_ERR_INVALID_ARG";
    case ESP_ERR_INVALID_STATE: return "ESP_ERR_INVALID_STATE";
    case ESP_ERR_INVALID_SIZE: return "ESP_ERR_INVALID_SIZE";
    case ESP_ERR_NOT_FOUND: return "ESP_ERR_NOT_FOUND";
    case ESP_ERR_NOT_SUPPORTED: return "ESP_ERR_NOT_SUPPORTED";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    case ESP_ERR_HTTP_CONNECT: return "ESP_ERR_HTTP_CONNECT";
    default: return "ERROR";
    }
}

/* ---- heap: the module has ~4 MB PSRAM and ~90 KB free internal RAM after start-up ---- */

size_t heap_caps_get_free_size(unsigned caps)
{
    return (caps & MALLOC_CAP_INTERNAL) ? 90 * 1024 : 3600 * 1024;
}
size_t heap_caps_get_largest_free_block(unsigned caps) { return heap_caps_get_free_size(caps) / 2; }
size_t heap_caps_get_minimum_free_size(unsigned caps) { return heap_caps_get_free_size(caps); }
uint32_t esp_get_free_heap_size(void) { return 3600 * 1024; }
uint32_t esp_get_minimum_free_heap_size(void) { return 3500 * 1024; }

void esp_restart(void)
{
    ESP_LOGW("SIM", "esp_restart() called: the simulator exits");
    exit(0);
}

/* ---- esp_timer, on FreeRTOS software timers (tick resolution) ---- */

struct sim_esp_timer {
    esp_timer_cb_t cb;
    void *arg;
    TimerHandle_t t;
    int periodic;
};

int64_t esp_timer_get_time(void) { return (int64_t)sim_time_us(); }

static void esp_timer_trampoline(TimerHandle_t t)
{
    struct sim_esp_timer *et = pvTimerGetTimerID(t);
    et->cb(et->arg);
}

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    struct sim_esp_timer *et = calloc(1, sizeof(*et));
    if (!et) return ESP_ERR_NO_MEM;
    et->cb = args->callback;
    et->arg = args->arg;
    *out = et;
    return ESP_OK;
}

static esp_err_t start(esp_timer_handle_t et, uint64_t us, int periodic)
{
    TickType_t ticks = pdMS_TO_TICKS(us / 1000);
    if (ticks == 0) ticks = 1;
    if (et->t == NULL || et->periodic != periodic) {
        if (et->t) xTimerStop(et->t, 0);
        et->t = xTimerCreate("esp_timer", ticks, periodic, et, esp_timer_trampoline);
        et->periodic = periodic;
        return xTimerStart(et->t, 0) == pdPASS ? ESP_OK : ESP_FAIL;
    }
    return xTimerChangePeriod(et->t, ticks, 0) == pdPASS ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us) { return start(t, us, 0); }
esp_err_t esp_timer_start_periodic(esp_timer_handle_t t, uint64_t us) { return start(t, us, 1); }

esp_err_t esp_timer_stop(esp_timer_handle_t et)
{
    if (!et->t || !xTimerIsTimerActive(et->t)) return ESP_ERR_INVALID_STATE;
    xTimerStop(et->t, 0);
    return ESP_OK;
}

esp_err_t esp_timer_delete(esp_timer_handle_t et)
{
    if (et->t) xTimerDelete(et->t, 0);
    /* the FreeRTOS timer keeps a pointer to et; leak it rather than risk a late callback */
    return ESP_OK;
}

bool esp_timer_is_active(esp_timer_handle_t et) { return et->t && xTimerIsTimerActive(et->t); }
