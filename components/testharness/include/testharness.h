/*
 * Test harness: drives the firmware the way the module's controls would and reports its
 * state, for automated tests and for comparing the module with the desktop simulator.
 *
 * Firmware: built with CONFIG_STRAEMPLER_TEST_HARNESS (sdkconfig.test) it reads commands
 * from the serial console; without it the hooks below expand to nothing.
 * Simulator: th_cmd.c and th_state.c are compiled in and run its --script commands.
 *
 * Commands, separated by spaces (one line on the serial console):
 *   fwd[:N] bwd[:N]   turn the encoder N steps
 *   press long        short / long press
 *   wait:MS           pause
 *   state             reply with the firmware's state as JSON
 *   shot[:FILE]       send the display's contents as the menus drew them (also while the
 *                     screensaver shows); th.py saves them as FILE
 *   idle[:MS]         wait until nothing was drawn for MS ms (default 300; at most 10 s)
 *   reboot            restart; the harness says "TH> ready" again (last on its line)
 *   saver             start the screensaver now (any encoder action ends it)
 *   ping              reply "pong"
 * Replies are lines starting with "TH> "; a serial line ends with "TH> done".
 */
#pragma once
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

/* the encoder events go into the UI queue */
void th_init(QueueHandle_t ui_queue);
/* runs one command (val: the part after ':', or NULL); 1 if it was a harness command */
int th_exec(const char *cmd, const char *val);
/* runs a line of commands; replies "TH> err ..." for unknown ones */
void th_exec_line(const char *line);
/* prints a reply line: "TH> " + text */
void th_reply(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* sends the display's contents ("TH> shot ..." lines, th_fb.c) */
void th_fb_shot(void);
/* the firmware's state as a JSON string (to be freed) */
char *th_state_json(void);
/* firmware only: starts the task reading commands from the serial console */
void th_uart_start(void);
/* restarts the firmware (esp_restart() on the module); returns only if it cannot */
void th_platform_reboot(void);

#if CONFIG_STRAEMPLER_TEST_HARNESS
#define TH_START(ui_queue) do { th_init(ui_queue); th_uart_start(); } while (0)
#else
#define TH_START(ui_queue) do { (void)(ui_queue); } while (0)
#endif
