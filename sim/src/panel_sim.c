/*
 * Simulator: the control panel drawn next to the display.
 *
 * Eight sliders for the ADC channels the firmware reads (CV 1-4: the CV inputs, 5-8: the
 * pots; the menus' CV matrix calls them CV 1-8) and two buttons for the trigger inputs.
 * Drag a slider, or use the mouse wheel over it; right click resets it. Hold a trigger
 * button for a gate.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio_sim.h"
#include "panel_sim.h"

#define COL_W 12
#define COL_STRIDE 14
#define TRACK_TOP 22
#define TRACK_BOT 186
#define TRACK_H (TRACK_BOT - TRACK_TOP)
#define BTN_TOP 196
#define BTN_BOT 232

static int dragging = -1;       /* channel being dragged */
static int mouse_trig = -1;     /* trigger held with the mouse */

/* 3x5 pixel font for the labels; bit 2 is the left column */
static const struct { char c; unsigned char rows[5]; } font[] = {
    { 'C', { 7, 4, 4, 4, 7 } }, { 'V', { 5, 5, 5, 5, 2 } }, { 'I', { 7, 2, 2, 2, 7 } },
    { 'N', { 5, 7, 7, 5, 5 } }, { 'P', { 6, 5, 6, 4, 4 } }, { 'O', { 7, 5, 5, 5, 7 } },
    { 'T', { 7, 2, 2, 2, 2 } }, { 'S', { 7, 4, 7, 1, 7 } }, { 'R', { 6, 5, 6, 5, 5 } },
    { 'G', { 7, 4, 5, 5, 7 } }, { '0', { 7, 5, 5, 5, 7 } }, { '1', { 2, 6, 2, 2, 7 } },
    { '2', { 7, 1, 7, 4, 7 } }, { '3', { 7, 1, 7, 1, 7 } }, { '4', { 5, 5, 7, 1, 1 } },
    { '5', { 7, 4, 7, 1, 7 } }, { '6', { 7, 4, 7, 5, 7 } }, { '7', { 7, 1, 1, 1, 1 } },
    { '8', { 7, 5, 7, 5, 7 } },
};

static void draw_text(SDL_Renderer *ren, int x, int y, const char *s)
{
    for (; *s; s++, x += 4) {
        for (size_t g = 0; g < sizeof(font) / sizeof(font[0]); g++) {
            if (font[g].c != *s) continue;
            for (int r = 0; r < 5; r++)
                for (int b = 0; b < 3; b++)
                    if (font[g].rows[r] & (4 >> b)) SDL_RenderDrawPoint(ren, x + b, y + r);
        }
    }
}

static int text_w(const char *s) { return (int)strlen(s) * 4 - 1; }

static int col_left(int ch) { return 6 + ch * COL_STRIDE + (ch >= 4 ? 6 : 0); }
static int is_cv(int ch) { return ch < 4; }
static int val_to_y(int v) { return TRACK_BOT - v * TRACK_H / SIM_CV_MAX; }

static int y_to_val(int y)
{
    int v = (TRACK_BOT - y) * SIM_CV_MAX / TRACK_H;
    return v < 0 ? 0 : v > SIM_CV_MAX ? SIM_CV_MAX : v;
}

static int hit_channel(int x, int y)
{
    if (y < TRACK_TOP - 6 || y > TRACK_BOT + 6) return -1;
    for (int ch = 0; ch < SIM_CV_CHANNELS; ch++)
        if (x >= col_left(ch) - 1 && x <= col_left(ch) + COL_W) return ch;
    return -1;
}

static int hit_trig(int x, int y)
{
    if (y < BTN_TOP || y > BTN_BOT) return -1;
    if (x >= 6 && x < 60) return 0;
    if (x >= 64 && x < 118) return 1;
    return -1;
}

void panel_draw(SDL_Renderer *ren, int x0, int y0)
{
    SDL_Rect bg = { x0, y0, PANEL_W, PANEL_H };
    SDL_SetRenderDrawColor(ren, 0x20, 0x20, 0x24, 255);
    SDL_RenderFillRect(ren, &bg);

    SDL_SetRenderDrawColor(ren, 0xb0, 0xb0, 0xb0, 255);
    int ga = col_left(0), gb = col_left(4), gw = 3 * COL_STRIDE + COL_W;
    draw_text(ren, x0 + ga + (gw - text_w("CV IN")) / 2, y0 + 4, "CV IN");
    draw_text(ren, x0 + gb + (gw - text_w("POTS")) / 2, y0 + 4, "POTS");

    for (int ch = 0; ch < SIM_CV_CHANNELS; ch++) {
        int x = x0 + col_left(ch), v = sim_cv_get(ch);
        char num[2] = { (char)('1' + ch), 0 };
        SDL_SetRenderDrawColor(ren, 0xb0, 0xb0, 0xb0, 255);
        draw_text(ren, x + (COL_W - 3) / 2, y0 + 13, num);

        SDL_Rect track = { x + 2, y0 + TRACK_TOP, COL_W - 4, TRACK_H + 1 };
        SDL_SetRenderDrawColor(ren, 0x38, 0x38, 0x40, 255);
        SDL_RenderFillRect(ren, &track);

        int vy = val_to_y(v), from = is_cv(ch) ? val_to_y(2048) : TRACK_BOT;
        SDL_Rect fill = { x + 2, y0 + (vy < from ? vy : from), COL_W - 4, abs(from - vy) + 1 };
        if (is_cv(ch)) SDL_SetRenderDrawColor(ren, 0x2a, 0xa1, 0x98, 255);
        else SDL_SetRenderDrawColor(ren, 0xd0, 0x8a, 0x20, 255);
        SDL_RenderFillRect(ren, &fill);

        if (is_cv(ch)) {   /* 0 V mark */
            SDL_SetRenderDrawColor(ren, 0x80, 0x80, 0x88, 255);
            SDL_RenderDrawLine(ren, x, y0 + val_to_y(2048), x + COL_W - 1, y0 + val_to_y(2048));
        }
        SDL_Rect handle = { x, y0 + vy - 1, COL_W, 3 };
        SDL_SetRenderDrawColor(ren, 0xf0, 0xf0, 0xf0, 255);
        SDL_RenderFillRect(ren, &handle);
    }

    for (int n = 0; n < 2; n++) {
        SDL_Rect b = { x0 + (n ? 64 : 6), y0 + BTN_TOP, 54, BTN_BOT - BTN_TOP };
        if (sim_trig_get(n)) SDL_SetRenderDrawColor(ren, 0xe0, 0x50, 0x30, 255);
        else SDL_SetRenderDrawColor(ren, 0x38, 0x38, 0x40, 255);
        SDL_RenderFillRect(ren, &b);
        SDL_SetRenderDrawColor(ren, 0xf0, 0xf0, 0xf0, 255);
        const char *label = n ? "TRIG 2" : "TRIG 1";
        draw_text(ren, b.x + (b.w - text_w(label)) / 2, b.y + (b.h - 5) / 2, label);
    }
}

int panel_mouse_down(int x, int y, int button)
{
    int ch = hit_channel(x, y);
    if (ch >= 0) {
        if (button == SDL_BUTTON_RIGHT) {
            sim_cv_set(ch, sim_cv_default(ch));
        } else if (button == SDL_BUTTON_LEFT) {
            dragging = ch;
            sim_cv_set(ch, y_to_val(y));
        }
        return 1;
    }
    int t = hit_trig(x, y);
    if (t >= 0) {
        if (button == SDL_BUTTON_LEFT) {
            mouse_trig = t;
            sim_trig_set(t, 1);
        }
        return 1;
    }
    return x >= 0 && x < PANEL_W && y >= 0 && y < PANEL_H;
}

void panel_mouse_up(int button)
{
    if (button != SDL_BUTTON_LEFT) return;
    dragging = -1;
    if (mouse_trig >= 0) {
        sim_trig_set(mouse_trig, 0);
        mouse_trig = -1;
    }
}

void panel_mouse_motion(int x, int y)
{
    (void)x;
    if (dragging >= 0) sim_cv_set(dragging, y_to_val(y));
}

int panel_wheel(int x, int y, int dy)
{
    int ch = hit_channel(x, y);
    if (ch < 0) return x >= 0 && x < PANEL_W && y >= 0 && y < PANEL_H;
    sim_cv_set(ch, sim_cv_get(ch) + dy * 64);
    return 1;
}

void panel_hover_text(int x, int y, char *buf, size_t len)
{
    int ch = dragging >= 0 ? dragging : hit_channel(x, y);
    int t = hit_trig(x, y);
    buf[0] = '\0';
    if (ch >= 0) {
        int v = sim_cv_get(ch);
        if (is_cv(ch))
            snprintf(buf, len, "CV %d (CV input %d): %d, %+.0f%%", ch + 1, ch + 1, v, (v - 2048) * 100.0 / 2048);
        else
            snprintf(buf, len, "CV %d (%s): %d, %.0f%%", ch + 1, sim_cv_name(ch), v, v * 100.0 / SIM_CV_MAX);
    } else if (t >= 0) {
        snprintf(buf, len, "Trigger %d (key %d): %s", t + 1, t + 1, sim_trig_get(t) ? "high" : "low");
    }
}

unsigned panel_signature(void)
{
    unsigned s = 0;
    for (int ch = 0; ch < SIM_CV_CHANNELS; ch++) s = s * 31 + (unsigned)sim_cv_get(ch);
    return s * 4 + (unsigned)(sim_trig_get(0) | sim_trig_get(1) << 1);
}
