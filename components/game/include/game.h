/*
 * The easter egg: Asteroids on the module's screen. All calls from the UI task, except
 * gameInfo(). The menus' M_GAME state starts and stops it; ui.c hands it the encoder and
 * its button, and runs its frames. The trigger buttons it reads from the audio task.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool gameStart(void);           /* false: not enough memory, nothing changed */
void gameStop(void);            /* frees everything; the screen is the caller's again */
bool gameActive(void);

/* an encoder click: 1 clockwise, -1 anticlockwise; at_us: when (esp_timer's low 32 bits) */
void gameTurn(int direction, uint32_t at_us);
/* at_us: when (esp_timer) */
void gameButton(bool down, int64_t at_us);     /* down: hyperspace; held for GAME_LEAVE_MS: leaves */
#define GAME_LEAVE_MS 1500

int gameWaitMs(void);           /* until the next frame is due (0: now) */
bool gameFrame(void);           /* runs it if due; false: the player wants to leave */

/* for the test harness ("state") */
typedef struct {
    const char *state;
    int level, score, best, ships, rocks, angle_deg, x, y;
    int saucer;                 /* 0: none, 1: large, 2: small */
    bool alive;
    uint32_t shots, jumps;      /* fired, hyperspace, since gameStart */
    int fps, frame_us, pixels;  /* the last second: frames, average work and pixels sent per frame */
} game_info_t;
bool gameInfo(game_info_t *i);  /* false: no game */
