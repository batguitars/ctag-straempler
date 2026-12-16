/*
 * Test harness, firmware only: reads command lines from the serial console (the UART the
 * log goes to) and runs them. Replies start with "TH> "; each line ends with "TH> done".
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_log.h"
#include "esp_system.h"
#include "testharness.h"

static const char *TAG = "TH";
#define TH_UART CONFIG_ESP_CONSOLE_UART_NUM
#define LINE_MAX_LEN 512

static void th_uart_task(void *arg)
{
    (void)arg;
    static char line[LINE_MAX_LEN];
    size_t len = 0;
    for (;;) {
        uint8_t c;
        if (uart_read_bytes(TH_UART, &c, 1, portMAX_DELAY) != 1) continue;
        if (c == '\r' || c == '\n') {
            if (len == 0) continue;
            line[len] = '\0';
            len = 0;
            th_exec_line(line);
        } else if (len < LINE_MAX_LEN - 1) {
            line[len++] = (char)c;
        } else {
            len = 0;
            th_reply("err line too long");
        }
    }
}

void th_platform_reboot(void)
{
    fflush(stdout);
    uart_wait_tx_done(TH_UART, pdMS_TO_TICKS(100));
    esp_restart();
}

void th_uart_start(void)
{
    /* with the driver installed, the log goes through it too, and both stay in order */
    esp_err_t err = uart_driver_install(TH_UART, 1024, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART driver: %s; test harness not started", esp_err_to_name(err));
        return;
    }
    uart_vfs_dev_use_driver(TH_UART);
    xTaskCreate(th_uart_task, "th_uart", 6144, NULL, 5, NULL);   // (4 KB: 530 bytes left after "tasks")
    ESP_LOGW(TAG, "Test harness listening on the serial console (test build)");
    th_reply("ready");
}
