/*
 * CTAG Strämpler simulator: runs the firmware (menus, display, SD card, audio engine) on
 * the desktop.
 *
 * The firmware starts exactly as on the module: app_main() -> initUI(). This file only
 * provides the window (the TFT framebuffer, scaled up, and a panel with the CV inputs,
 * pots and trigger inputs), turns keyboard and mouse input into the encoder events the
 * module's GPIO driver would send, and can play a script of such events (with screenshots)
 * for testing.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <getopt.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>
#include <SDL.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "tft_sim.h"
#include "sdcard_sim.h"
#include "sim_input.h"
#include "png_write.h"
#include "audio_sim.h"
#include "panel_sim.h"
#include "testharness.h"

#define WINDOW_TITLE "CTAG Strämpler simulator"

#include "esp_http_client.h"   /* sim_freesound_url */
#include "esp_http_server.h"   /* sim_http_port */

void app_main(void);
extern int sim_wifi_connected;

static atomic_int running = 1;
/* a window screenshot asked for by the script, taken by the main loop (it owns the renderer) */
static char *_Atomic winshot_path;

static void usage(const char *prog)
{
    printf("usage: %s [options]\n"
           "\n"
           "SD card:\n"
           "  --sd FILE        card image (default: straempler-sd.img); created and formatted\n"
           "                   if missing, and the firmware sets it up like a blank card\n"
           "  --sd-size MB     size of a newly created image (default: 256)\n"
           "  --import DIR     copy DIR's contents into the card's root, then start\n"
           "  --export DIR     copy the card's contents to DIR and exit\n"
           "\n"
           "window and sound:\n"
           "  --scale N        window scale (default: 3, i.e. 960x720 for the display)\n"
           "  --mute           no sound output (the audio engine still runs)\n"
           "  --wav FILE       record the audio output as a WAV file (16 bit stereo, 44.1 kHz)\n"
           "  --audio-in FILE  feed a WAV file into the audio input (External In), in a loop\n"
           "  --loopback       the outputs patched into the inputs (instead of --audio-in)\n"
           "                   (PCM 16/24/32 bit, mono or stereo, 44.1 kHz; default: silence)\n"
           "  --headless       no window and no sound; with --script or --stdin\n"
           "\n"
           "firmware:\n"
           "  --no-wifi        simulate a module that is not connected to WiFi\n"
           "  --http-port N    the web page and REST API on http://127.0.0.1:N/ (default 8080;\n"
           "                   the module uses port 80)\n"
           "  --freesound URL  send freesound.org's requests (API and previews) to URL instead,\n"
           "                   e.g. a local stand-in for tests (default: the real freesound,\n"
           "                   through curl, with the API key from the card's CONFIG.JSN)\n"
           "\n"
           "automation (the test harness's commands, see components/testharness):\n"
           "  --script CMDS    run commands at start, separated by spaces, then go on running\n"
           "                   (end with quit to exit), e.g. \"wait:3000 fwd:1 long shot:a.png quit\"\n"
           "  --stdin          read command lines from standard input and answer like the\n"
           "                   module's serial console (\"TH> ...\", \"TH> done\"); exits at the\n"
           "                   end of input. Used by tools/testharness/th.py --sim\n"
           "  commands:  fwd[:N] bwd[:N] press long wait:MS idle[:MS] saver\n"
           "             trig:N gate:N=MS cv:N=V cv:N=off rec:MS audio state ping\n"
           "             shot:FILE.png  winshot:FILE.png (window, panel included)  quit\n"
           "\n"
           "controls:\n"
           "  Right / Down / mouse wheel down   encoder: turn clockwise\n"
           "  Left / Up / mouse wheel up        encoder: turn anticlockwise\n"
           "  Enter / Space / click on screen   encoder: press (hold 0.5 s for a long press)\n"
           "  1 / 2 (hold)                      trigger input 1 / 2\n"
           "  panel: drag a slider or use the wheel on it (right click: reset); CV 1-4 are the\n"
           "         CV inputs, 5-8 the pots; hold TRIG 1/2 for a gate\n"
           "  F12                               save a screenshot (PNG)\n"
           "  Esc                               quit\n", prog);
}

static void app_task(void *arg)
{
    (void)arg;
    app_main();
    vTaskDelete(NULL);
}

static int save_screenshot(const char *name)
{
    int w, h;
    sim_display_size(&w, &h);
    uint8_t *rgb = malloc((size_t)w * h * 3);
    sim_display_copy_rgb(rgb, w, h);
    int rc = png_write_rgb(name, rgb, w, h);
    free(rgb);
    if (rc == 0) ESP_LOGI("SIM", "Saved %s", name);
    else ESP_LOGE("SIM", "Could not write %s", name);
    return rc;
}

static void msleep(int ms) { usleep((useconds_t)ms * 1000); }

/* simulator-only commands; the encoder and state commands are the firmware's test harness
 * (components/testharness), the same as on the module's serial console */
static int sim_exec(const char *tok, const char *val, int protocol)
{
    if (strcmp(tok, "shot") == 0 && val && !protocol) {
        /* with --stdin, shot streams the picture like the module (th_fb.c); th.py saves it */
        msleep(300);   /* let the screen settle */
        save_screenshot(val);
    } else if (strcmp(tok, "winshot") == 0 && val) {
        msleep(300);
        winshot_path = strdup(val);
        while (winshot_path && running) msleep(10);
    } else if (strcmp(tok, "quit") == 0) {
        running = 0;
    } else {
        return th_exec(tok, val);
    }
    return 1;
}

/* runs a line of commands; with protocol set, answers like the module's serial console
 * ("TH> err ...", then "TH> done") */
static void run_line(const char *line, int protocol)
{
    char *s = strdup(line), *save = NULL;
    for (char *tok = strtok_r(s, " ,;\t\r\n", &save); tok && running; tok = strtok_r(NULL, " ,;\t\r\n", &save)) {
        char *val = strchr(tok, ':');
        if (val) *val++ = '\0';
        if (sim_exec(tok, val, protocol)) continue;
        if (protocol) th_reply("err unknown command '%s'", tok);
        else fprintf(stderr, "script: unknown command '%s'\n", tok);
    }
    free(s);
    if (protocol) th_reply("done");
}

static void *script_thread(void *arg)
{
    run_line((const char *)arg, 0);
    return NULL;
}

/* --stdin: command lines on standard input, as on the module's serial console */
static void *stdin_thread(void *arg)
{
    (void)arg;
    char line[1024];
    th_reply("ready");
    while (running && fgets(line, sizeof(line), stdin)) run_line(line, 1);
    running = 0;   /* end of input: quit */
    return NULL;
}

int main(int argc, char **argv)
{
    const char *sd_image = "straempler-sd.img", *import_dir = NULL, *export_dir = NULL, *script = NULL;
    unsigned sd_size = 256;
    const char *wav_path = NULL, *audio_in = NULL;
    int scale = 3, headless = 0, mute = 0, use_stdin = 0;
    static const struct option opts[] = {
        { "sd", required_argument, 0, 's' },     { "sd-size", required_argument, 0, 'z' },
        { "import", required_argument, 0, 'i' }, { "export", required_argument, 0, 'e' },
        { "scale", required_argument, 0, 'x' },  { "headless", no_argument, 0, 'H' },
        { "script", required_argument, 0, 'S' }, { "no-wifi", no_argument, 0, 'W' },
        { "mute", no_argument, 0, 'm' },         { "stdin", no_argument, 0, 'I' },         { "wav", required_argument, 0, 'w' },
        { "audio-in", required_argument, 0, 'a' }, { "loopback", no_argument, 0, 'L' },
        { "http-port", required_argument, 0, 'P' }, { "freesound", required_argument, 0, 'F' },
        { "help", no_argument, 0, 'h' },
        { 0, 0, 0, 0 },
    };
    int c;
    while ((c = getopt_long(argc, argv, "h", opts, NULL)) != -1) {
        switch (c) {
        case 's': sd_image = optarg; break;
        case 'z': sd_size = (unsigned)atoi(optarg); break;
        case 'i': import_dir = optarg; break;
        case 'e': export_dir = optarg; break;
        case 'x': scale = atoi(optarg) > 0 ? atoi(optarg) : 1; break;
        case 'H': headless = 1; break;
        case 'S': script = optarg; break;
        case 'W': sim_wifi_connected = 0; break;
        case 'P': sim_http_port = atoi(optarg); break;
        case 'F': sim_freesound_url = optarg; break;
        case 'm': mute = 1; break;
        case 'I': use_stdin = 1; break;
        case 'w': wav_path = optarg; break;
        case 'a': audio_in = optarg; break;
        case 'L': { extern int sim_loopback; sim_loopback = 1; break; }
        default: usage(argv[0]); return c == 'h' ? 0 : 2;
        }
    }
    if (script && use_stdin) {
        fprintf(stderr, "--script and --stdin cannot be used together\n");
        return 2;
    }

    if (audio_in && sim_audio_in_open(audio_in) != 0) return 2;
    if (sim_sd_open(sd_image, sd_size) != 0) return 1;
    if (export_dir) return sim_sd_export(export_dir) == 0 ? 0 : 1;
    if (import_dir && sim_sd_import(import_dir) != 0) fprintf(stderr, "import had errors\n");

    SDL_Window *win = NULL;
    SDL_Renderer *ren = NULL;
    SDL_Texture *tex = NULL;
    if (!headless) {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
            fprintf(stderr, "SDL_Init: %s (use --headless without a display)\n", SDL_GetError());
            return 1;
        }
        /* the display is used in landscape (320x240), the control panel to its right */
        win = SDL_CreateWindow(WINDOW_TITLE, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               (320 + PANEL_W) * scale, 240 * scale, SDL_WINDOW_RESIZABLE);
        ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC) : NULL;
        if (!ren && win) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        if (!ren) {
            fprintf(stderr, "SDL window: %s\n", SDL_GetError());
            return 1;
        }
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, SIM_FB_MAX, SIM_FB_MAX);
    }
    uint8_t *rgb = malloc(SIM_FB_MAX * SIM_FB_MAX * 3);
    sim_audio_start(!headless && !mute, wav_path);

    /* start the firmware */
    xTaskCreate(app_task, "main", 8192, NULL, 1, NULL);
    if (script || use_stdin) {
        pthread_t th;
        pthread_create(&th, NULL, script ? script_thread : stdin_thread, (void *)script);
        pthread_detach(th);
    }

    unsigned shown_gen = ~0u, shown_panel = ~0u;
    int button = 0, key_trig[2] = { 0, 0 }, mouse_on_panel = 0, mx = 0, my = 0;
    char title[160] = "";
    while (running) {
        if (headless) {
            msleep(20);
            continue;
        }
        int dw, dh;
        sim_display_size(&dw, &dh);
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: running = 0; break;
            case SDL_KEYDOWN:
                switch (e.key.keysym.sym) {
                case SDLK_ESCAPE: running = 0; break;
                case SDLK_RIGHT: case SDLK_DOWN: sim_input_post(EV_ENC1_FWD); break;
                case SDLK_LEFT: case SDLK_UP: sim_input_post(EV_ENC1_BWD); break;
                case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
                    if (!e.key.repeat && !button) { button = 1; sim_input_post(EV_ENC1_BT_DWN); }
                    break;
                case SDLK_1: case SDLK_2: {
                    int n = e.key.keysym.sym == SDLK_1 ? 0 : 1;
                    if (!key_trig[n]) { key_trig[n] = 1; sim_trig_set(n, 1); }
                    break;
                }
                case SDLK_F12: {
                    char name[64];
                    time_t t = time(NULL);
                    strftime(name, sizeof(name), "screenshot-%Y%m%d-%H%M%S.png", localtime(&t));
                    save_screenshot(name);
                    break;
                }
                default: break;
                }
                break;
            case SDL_KEYUP:
                switch (e.key.keysym.sym) {
                case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
                    if (button) { button = 0; sim_input_post(EV_ENC1_BT_UP); }
                    break;
                case SDLK_1: case SDLK_2: {
                    int n = e.key.keysym.sym == SDLK_1 ? 0 : 1;
                    if (key_trig[n]) { key_trig[n] = 0; sim_trig_set(n, 0); }
                    break;
                }
                default: break;
                }
                break;
            /* mouse coordinates are in logical pixels: display at x < dw, panel to its right */
            case SDL_MOUSEMOTION:
                mx = e.motion.x;
                my = e.motion.y;
                panel_mouse_motion(mx - dw, my);
                break;
            case SDL_MOUSEWHEEL:
                if (panel_wheel(mx - dw, my, e.wheel.y)) break;
                for (int i = 0; i < abs(e.wheel.y); i++) sim_input_post(e.wheel.y < 0 ? EV_ENC1_FWD : EV_ENC1_BWD);
                break;
            case SDL_MOUSEBUTTONDOWN:
                mx = e.button.x;
                my = e.button.y;
                if (mx >= dw) {
                    mouse_on_panel = panel_mouse_down(mx - dw, my, e.button.button);
                } else if (e.button.button == SDL_BUTTON_LEFT && !button) {
                    button = 1;
                    sim_input_post(EV_ENC1_BT_DWN);
                }
                break;
            case SDL_MOUSEBUTTONUP:
                if (mouse_on_panel) {
                    panel_mouse_up(e.button.button);
                    mouse_on_panel = 0;
                } else if (e.button.button == SDL_BUTTON_LEFT && button) {
                    button = 0;
                    sim_input_post(EV_ENC1_BT_UP);
                }
                break;
            case SDL_WINDOWEVENT:
                if (e.window.event == SDL_WINDOWEVENT_EXPOSED || e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                    shown_gen = ~0u;
                break;
            }
        }

        /* the control under the mouse, in the title bar */
        char hover[128], want[160];
        panel_hover_text(mx - dw, my, hover, sizeof(hover));
        snprintf(want, sizeof(want), "%s%s%s", WINDOW_TITLE, hover[0] ? " - " : "", hover);
        if (strcmp(want, title) != 0) {
            snprintf(title, sizeof(title), "%s", want);
            SDL_SetWindowTitle(win, title);
        }

        unsigned gen = sim_display_generation(), psig = panel_signature();
        if (gen != shown_gen || psig != shown_panel) {
            shown_gen = gen;
            shown_panel = psig;
            sim_display_copy_rgb(rgb, dw, dh);
            SDL_Rect r = { 0, 0, dw, dh };
            SDL_UpdateTexture(tex, &r, rgb, dw * 3);
            SDL_RenderSetLogicalSize(ren, dw + PANEL_W, dh > PANEL_H ? dh : PANEL_H);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, &r, &r);
            panel_draw(ren, dw, 0);
            char *ws = winshot_path;
            if (ws) {
                int ow, oh;
                SDL_GetRendererOutputSize(ren, &ow, &oh);
                uint8_t *pix = malloc((size_t)ow * oh * 3);
                if (SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGB24, pix, ow * 3) == 0 &&
                    png_write_rgb(ws, pix, ow, oh) == 0)
                    ESP_LOGI("SIM", "Saved %s", ws);
                else
                    ESP_LOGE("SIM", "Could not save %s", ws);
                free(pix);
                free(ws);
                winshot_path = NULL;
            }
            SDL_RenderPresent(ren);
        } else if (winshot_path) {
            shown_gen = ~0u;   /* render once more and take the picture */
        } else {
            SDL_Delay(10);
        }
    }

    unsigned long long frames;
    unsigned underruns;
    double speed;
    sim_audio_stats(&frames, &underruns, &speed);
    ESP_LOGI("SIM", "Audio: %.1f s played at %.0f%% of real time, output ran dry %u times", frames / 44100.0,
             speed * 100, underruns);
    if (speed < 0.95)
        ESP_LOGW("SIM", "The sound output was too slow; try another backend: SDL_AUDIODRIVER=pipewire, alsa or pulseaudio");
    sim_audio_stop();
    if (!headless) SDL_Quit();
    /* the firmware's tasks never end: leave without waiting for them */
    fflush(stdout);
    _exit(0);
}
