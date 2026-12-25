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
 *   state             reply with the firmware's state as JSON (with "browser": the file
 *                     the last file browser showed)
 *   shot[:FILE]       send the display's contents as the menus drew them (also while the
 *                     screensaver shows); th.py saves them as FILE
 *   idle[:MS]         wait until nothing was drawn for MS ms (default 300; at most 10 s)
 *   reboot            restart; the harness says "TH> ready" again (last on its line)
 *   saver             start the screensaver now (the next encoder command ends it; the
 *                     harness's encoder commands are never taken as its wake-up)
 *   trig:N            10 ms pulse on trigger input N (1, 2)
 *   gate:N=MS         trigger input N high for MS ms
 *   cv:N=V            CV N (1-8: CV inputs 1-4, pots 5-8) reads V (0-4095, 2048 = centre)
 *   cv:N=off          CV N reads the input again
 *   rec:MS            start recording the audio output (at most 10 s), then go on
 *   audio[:FILE]      wait for the recording's end and send a summary per 50 ms (th_io.c);
 *                     th.py saves it as FILE (CSV)
 *   ping              reply "pong"
 * Replies are lines starting with "TH> "; a serial line ends with "TH> done".
 */
#pragma once
#include "sdkconfig.h"
#include <stdint.h>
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
int th_at_main(void);       /* th_state.c: the main menu is active */
int th_main_tab(void);      /* its selected tab, 0 Play .. 5 More */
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

/* ---- the audio engine's inputs and output (th_io.c) ---- */
#define TH_CV_CHANNELS 8
void th_trig_set(int n, int high);     /* n 0/1; high -1: the input again */
#define TH_CV_SWEEP (-2)                /* th_cv_set: a new value every block (CPU tests) */
void th_cv_set(int ch, int value);     /* ch 0-7; value -1: the input again */
int th_rec_start(int ms);
void th_inlevel(int ms);
void th_tone(const char *val);
void th_audio_report(void);
void th_rec_save(const char *path);
void th_freq_report(void);   /* "freq": each channel's frequency of the recording, precisely */
void th_sdbench(const char *val);      /* th_sd.c: "sdbench" */
void th_sdread(const char *val);       /* th_sd.c: "sdread" */
void th_tape(const char *val);         /* th_deck.c: "tape" */
void th_tapebench(const char *val);    /* th_tape.c: "tapebench" */
void th_blocktime(const char *val);    /* th_sd.c: "blocktime" */
void th_slowblock(const char *val);    /* th_sd.c: "slowblock" */
void th_file_get(const char *path);     /* th_file.c: "get", "put", "putdata", "putend" */
void th_file_put_begin(const char *val);
void th_file_put_data(const char *b64);
void th_file_put_end(void);

/* Hook in the file browsers (menu.c): the file shown, reported by "state" as
 * "browser": {"name", "index", "count"}. In test builds and the simulator only. */
#if CONFIG_STRAEMPLER_TEST_HARNESS || defined(STRAEMPLER_SIM)
void th_browser_hook(const char *name, int index, int count);
#define TH_BROWSER(name, index, count) th_browser_hook((name), (index), (count))
/* the waveform view (Rec > Edit): file, its frames, the view, the cursor, the last redraw's time;
   name NULL: the view was left */
void th_wave_hook(const char *name, uint32_t frames, uint32_t start, uint32_t len, uint32_t cursor, int zoom_mode, int draw_ms);
#define TH_WAVE(name, frames, start, len, cursor, zoom_mode, draw_ms) \
    th_wave_hook((name), (frames), (start), (len), (cursor), (zoom_mode), (draw_ms))
/* its markers and the action list's entry (NULL: the list is closed) */
void th_wave_edit_hook(const char *action, uint32_t start, uint32_t end, int n, const uint32_t *slices);
#define TH_WAVE_EDIT(action, start, end, n, slices) th_wave_edit_hook((action), (start), (end), (n), (slices))
#else
#define TH_BROWSER(name, index, count) ((void)0)
#define TH_WAVE(name, frames, start, len, cursor, zoom_mode, draw_ms) ((void)0)
#define TH_WAVE_EDIT(action, start, end, n, slices) ((void)0)
#endif

/* TH_STAGE("text"): what a background job (a freesound download, an MP3 decode) is doing
 * now, so "moslow" can say what went on when the Macro Osc's renders were held up */
#if CONFIG_STRAEMPLER_TEST_HARNESS || defined(STRAEMPLER_SIM)
#ifdef __cplusplus
extern "C"
#else
extern
#endif
const char *volatile th_stage;
#define TH_STAGE(text) (th_stage = (text))
#else
#define TH_STAGE(text) ((void)0)
#endif

/* Hooks in the audio task (audio.c): in test builds and the simulator only. */
#if CONFIG_STRAEMPLER_TEST_HARNESS || defined(STRAEMPLER_SIM)
int th_trig_hook(int vid, int level);
/* CV ch's reading as the audio task used it last (overrides applied) */
uint16_t th_cv_reading(int ch);
/* the physical trigger input vid: its level (0: high gate), edges and short pulses (< 5 ms) */
void th_trig_stats(int vid, int *level, uint32_t *edges, uint32_t *short_pulses);
void th_cv_hook(uint16_t *ctrl);
void th_audio_hook(const int32_t *out, int n_samples);
/* "inlevel": the codec input, measured raw */
bool th_input_wanted(void);
void th_input_hook(const int32_t *in, int n_samples);
#define TH_INPUT_WANTED() th_input_wanted()
#define TH_INPUT_TAP(in, n_samples) th_input_hook((in), (n_samples))
/* "tone": a test tone replaces the output (before the recorder and the DAC) */
void th_tone_hook(int32_t *out, int n_samples);
#define TH_OUTPUT_TONE(out, n_samples) th_tone_hook((out), (n_samples))
#define TH_TRIG_LEVEL(vid, level) th_trig_hook((vid), (level))
#define TH_CV(ctrl) th_cv_hook(ctrl)
#define TH_AUDIO_TAP(out, n_samples) th_audio_hook((out), (n_samples))
/* the voices' card reads (file reader tasks), timed for "sdbench" */
int64_t th_now_us(void);
void th_sd_read_hook(int64_t t0);
void th_sd_reads(unsigned *n, long long *max_us);   /* since the last call; NULL: only from here on */
void th_tape_block(int n_samples);      /* "tapebench": the audio task's part (from th_audio_hook) */
#define TH_SD_READ_START() th_now_us()
#define TH_SD_READ_END(t0) th_sd_read_hook(t0)
/* the audio task's work per block (after reading the input, before writing the output),
 * timed for "blocktime" */
void th_block_hook(int64_t t0);
#define TH_BLOCK_START() th_now_us()
#define TH_BLOCK_END(t0) th_block_hook(t0)
/* the block's parts, for "blocktime" (cycles): TH_PART_T() a time, TH_PART(part, t0) adds
 * the cycles since t0 to the part */
enum { TH_P_PRE, TH_P_V0_BLOCK, TH_P_V0_RENDER, TH_P_V0_CHAIN, TH_P_V1_BLOCK, TH_P_V1_RENDER,
       TH_P_V1_CHAIN, TH_P_DELAY, TH_P_REVERB, TH_P_POST,
       /* the block's other work: triggers, the settings queues (parse_*), the modulation of
        * play modes and pitch, the recorder taps / check_state /
        * effect settings */
       TH_P_TRIG, TH_P_PARSE, TH_P_MOD, TH_P_MISC,
       /* before the input is read: the tempo, the LFOs, the matrix */
       TH_P_CONTROLS,
       /* within the voices' chains (both voices together; not added to the block's sum):
        * the settings and modulation before the render, the envelope pass, distortion, the
        * output pass (filters, pan, sends, fade, mix) */
       TH_P_CH_SETUP, TH_P_CH_ENV, TH_P_CH_DIST, TH_P_CH_OUT,
       /* within TH_P_MOD: play modes / slices, pitch CV */
       TH_P_MOD_PM, TH_P_MOD_PITCH, TH_P_N };
#define TH_P_SUB_FIRST TH_P_CH_SETUP
uint32_t th_cycles(void);
double th_cycles_us(uint64_t cycles);
void th_part_hook(int part, uint32_t t0);
#define TH_PART_T() th_cycles()
#define TH_PART(part, t0) th_part_hook((part), (t0))
#else
#define TH_PART_T() ((uint32_t)0)
#define TH_PART(part, t0) ((void)(t0))
#define TH_BLOCK_START() ((int64_t)0)
#define TH_BLOCK_END(t0) ((void)(t0))
#define TH_SD_READ_START() ((int64_t)0)
#define TH_SD_READ_END(t0) ((void)(t0))
#define TH_TRIG_LEVEL(vid, level) (level)
#define TH_CV(ctrl) ((void)0)
#define TH_AUDIO_TAP(out, n_samples) ((void)0)
#define TH_INPUT_WANTED() false
#define TH_INPUT_TAP(in, n_samples) ((void)0)
#define TH_OUTPUT_TONE(out, n_samples) ((void)0)
#endif
