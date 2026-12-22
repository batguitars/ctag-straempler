/*
 * The easter egg's screen and controls (game.h); its rules are in asteroids.c.
 *
 * A whole screen takes about 90 ms to send, so only what changed is: the picture is drawn
 * into a frame in PSRAM (4 bits a pixel), compared with the last one in tiles of 8 x 8
 * pixels, and what differs is sent: neighbouring tiles together, cut to the rectangle that
 * changed. Only tiles something was drawn in, now or in the last frame, are looked at.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "tft.h"
#include "audio.h"
#include "cJSON.h"
#include "esp_log.h"
#include "fileio.h"
#include "display.h"
#include "game_sound.h"
#include "asteroids.h"
#include "game.h"

#define FRAME_US 33333
#define FAST_US 45000           /* encoder clicks closer than this turn FAST_STEPS as far */
#define FAST_STEPS 3

#define BEST_FILE "/sdcard/GAME.JSN"
#define BEST_MAX 99999999
#define SAVE_AFTER_S 1.2f       /* of "game over": the last shots, which still score, have ended */

#define TILE 8
#define TX (AST_W / TILE)
#define TY (AST_H / TILE)
#define ROW_WORDS (AST_W / 8)   /* 8 pixels of 4 bits a word: a tile's row is one word */
#define RUN 16                  /* tiles sent at once at most */

typedef struct {
    uint32_t px[AST_H][ROW_WORDS];
    uint32_t used[TY][(TX + 31) / 32];      /* a bit per tile: something was drawn in it */
} frame_t;

typedef struct {
    frame_t frame[2];
    asteroids_t ast;
} game_t;

static game_t *game;            /* PSRAM; NULL: no game */
static color_t *strip;          /* internal RAM: sent by DMA */
static int now_frame;           /* the frame drawn next; the other one is on the screen */
static int best;                /* the best score: on the card, and here if it cannot be written */
static int best_on_card = -1;   /* -1: not read yet */
static bool save_due;

static int turn;                /* clicks since the last frame */
static bool jump;
static uint32_t click_us;
static int64_t button_us, last_us, next_us;       /* button_us 0: not held */
static uint32_t presses_seen[2];

static uint32_t sounds_seen[AST_SND_COUNT];

static int64_t second_us;
static int n_frames, n_pixels, work_us;
static game_info_t info;        /* as of the last frame: for another task, which must not read *game */

/* ------------------------------------------------------------------ drawing into the frame */

static inline void plot(frame_t *f, int x, int y, uint32_t shade)
{
    if ((unsigned)x >= AST_W || (unsigned)y >= AST_H) return;
    uint32_t *w = &f->px[y][x >> 3];
    const int shift = (x & 7) * 4;
    if (((*w >> shift) & 15) < shade) *w = (*w & ~(15u << shift)) | shade << shift;
    f->used[y / TILE][x >> 8] |= 1u << (x >> 3 & 31);
}

static void draw_line(void *ctx, float x0, float y0, float x1, float y1, int shade)
{
    int x = (int)lroundf(x0), y = (int)lroundf(y0);
    const int ex = (int)lroundf(x1), ey = (int)lroundf(y1);
    const int dx = ex > x ? ex - x : x - ex, dy = ey > y ? y - ey : ey - y;
    const int sx = ex > x ? 1 : -1, sy = ey > y ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        plot(ctx, x, y, shade);
        if (x == ex && y == ey) return;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x += sx; }
        if (e2 <= dx) { err += dx; y += sy; }
    }
}

/* The letters as lines on a grid of 5 x 7 points: digit pairs x, y; a space lifts the pen */
static const char *const digits[] = {
    "0006464000", "2026", "004043030646", "00404606 0343", "000343 4046", "400003434606",
    "400006464303", "004046", "0006464000 0343", "430300404606"};
static const char *const letters[] = {
    "0602204246 0444", "00063645443303 3342413000", "40000646", "00062644422000", "40000646 0333",
    "400006 0333", "41400006464323", "0006 4046 0343", "0040 2026 0646", "40462604", "0006 400346",
    "000646", "0600224046", "06004640", "0006464000", "0600404303", "000626444000 2446",
    "0600404303 1346", "400003434606", "0040 2026", "00064640", "002640", "0006244640", "0046 4006",
    "002240 2226", "00400646"};

static float text_width(const char *s, float scale) { return (strlen(s) * 6 - 2) * scale; }

static void draw_text(frame_t *f, const char *s, float x, float y, float scale, int shade)
{
    for (; *s; s++, x += 6 * scale) {
        const char *p = *s >= '0' && *s <= '9' ? digits[*s - '0'] : *s >= 'A' && *s <= 'Z' ? letters[*s - 'A']
                      : *s == ':' ? "2121 2525" : "";
        float px = 0, py = 0;
        bool pen = false;
        while (*p) {
            if (*p == ' ') {
                pen = false;
                p++;
                continue;
            }
            const float nx = x + (p[0] - '0') * scale, ny = y + (p[1] - '0') * scale;
            if (pen) draw_line(f, px, py, nx, ny, shade);
            px = nx;
            py = ny;
            pen = true;
            p += 2;
        }
    }
}

static void draw_centred(frame_t *f, const char *s, float y, float scale, int shade)
{
    draw_text(f, s, (AST_W - text_width(s, scale)) / 2, y, scale, shade);
}

static void draw_all(frame_t *f, const asteroids_t *a)
{
    char s[24];
    asteroids_draw(a, draw_line, f);
    if (a->state == AST_TITLE) {
        draw_centred(f, "ASTEROIDS", 50, 4, 15);
        draw_centred(f, "FIRE TO START", 100, 2, 12);
        static const char *const help[][2] = {{"TURN", "ENCODER"}, {"THRUST", "TRIGGER 1"}, {"FIRE", "TRIGGER 2"},
                                              {"HYPERSPACE", "PRESS"}, {"LEAVE", "HOLD"}};
        for (int i = 0; i < 5; i++) {
            draw_text(f, help[i][0], 80, 136 + 14 * i, 1.25f, 8);
            draw_text(f, help[i][1], 176, 136 + 14 * i, 1.25f, 11);
        }
        if (a->best > 0) {
            snprintf(s, sizeof(s), "BEST %d", a->best);
            draw_centred(f, s, 218, 1.5f, 12);
        }
        return;
    }
    snprintf(s, sizeof(s), "%d", a->score);
    draw_text(f, s, 6, 6, 1.5f, 15);
    snprintf(s, sizeof(s), "%d", a->best);
    draw_text(f, s, AST_W - 6 - text_width(s, 1.5f), 6, 1.5f, 8);
    if (a->state == AST_LEVEL) {
        snprintf(s, sizeof(s), "LEVEL %d", a->level);
        draw_centred(f, s, 70, 2.5f, 12);
    } else if (a->state == AST_OVER) {
        draw_centred(f, "GAME OVER", 90, 3.5f, 15);
        if (a->score == a->best && a->score > 0) draw_centred(f, "BEST SCORE", 130, 2, 12);
    }
}

/* ------------------------------------------------------------------ to the screen */

static bool tile_used(const frame_t *f, int tx, int ty) { return f->used[ty][tx >> 5] >> (tx & 31) & 1; }

static bool tile_changed(const frame_t *a, const frame_t *b, int tx, int ty)
{
    if (!tile_used(a, tx, ty) && !tile_used(b, tx, ty)) return false;
    for (int y = ty * TILE; y < (ty + 1) * TILE; y++)
        if (a->px[y][tx] != b->px[y][tx]) return true;
    return false;
}

/* n changed tiles from tx: the smallest rectangle with all their changed pixels (less than
 * half of the tiles' pixels, on average) */
static void send_run(const frame_t *f, const frame_t *old, int tx, int ty, int n)
{
    uint32_t first = 0, last = 0;       /* the columns changed in the first and the last tile */
    int y0 = -1, y1 = 0;
    for (int y = ty * TILE; y < (ty + 1) * TILE; y++) {
        uint32_t row = 0;
        for (int t = tx; t < tx + n; t++) row |= f->px[y][t] ^ old->px[y][t];
        if (!row) continue;
        if (y0 < 0) y0 = y;
        y1 = y;
        first |= f->px[y][tx] ^ old->px[y][tx];
        last |= f->px[y][tx + n - 1] ^ old->px[y][tx + n - 1];
    }
    const int x0 = tx * TILE + __builtin_ctz(first) / 4;
    const int x1 = (tx + n) * TILE - 1 - __builtin_clz(last) / 4;
    color_t *out = strip;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            const uint8_t c = (f->px[y][x >> 3] >> (x & 7) * 4 & 15) * 17;
            *out++ = (color_t){c, c, c};
        }
    display_blit(x0, y0, x1, y1, strip);
    n_pixels += (x1 - x0 + 1) * (y1 - y0 + 1);
}

static void send_changes(const frame_t *f, const frame_t *old)
{
    for (int ty = 0; ty < TY; ty++) {
        if (!(f->used[ty][0] | f->used[ty][1] | old->used[ty][0] | old->used[ty][1])) continue;
        for (int tx = 0; tx < TX;) {
            int n = 0;
            while (n < RUN && tx + n < TX && tile_changed(f, old, tx + n, ty)) n++;
            if (n) send_run(f, old, tx, ty, n);
            tx += n < RUN ? n + 1 : n;      /* (the tile that ended the run has not changed) */
        }
    }
}

static void clear_frame(frame_t *f)
{
    for (int ty = 0; ty < TY; ty++)
        for (int k = 0; k < 2; k++)
            for (; f->used[ty][k]; f->used[ty][k] &= f->used[ty][k] - 1) {
                const int tx = k * 32 + __builtin_ctz(f->used[ty][k]);
                for (int y = ty * TILE; y < (ty + 1) * TILE; y++) f->px[y][tx] = 0;
            }
}

static void play_sounds(const asteroids_t *a)
{
    static const game_sound_t sound[AST_SND_COUNT] = {
        [AST_SND_FIRE] = GS_FIRE, [AST_SND_ROCK_SMALL] = GS_ROCK_SMALL, [AST_SND_ROCK_MEDIUM] = GS_ROCK_MEDIUM,
        [AST_SND_ROCK_LARGE] = GS_ROCK_LARGE, [AST_SND_SHIP] = GS_SHIP, [AST_SND_HYPERSPACE] = GS_HYPERSPACE,
        [AST_SND_EXTRA_SHIP] = GS_EXTRA_SHIP, [AST_SND_BEAT_LOW] = GS_BEAT_LOW, [AST_SND_BEAT_HIGH] = GS_BEAT_HIGH,
        [AST_SND_SAUCER] = GS_SAUCER, [AST_SND_SAUCER_FIRE] = GS_SAUCER_FIRE};
    for (int i = 0; i < AST_SND_COUNT; i++) {
        if (a->sounds[i] != sounds_seen[i]) gameSoundPlay(sound[i]);
        sounds_seen[i] = a->sounds[i];
    }
    gameSoundThrust(a->thrusting);
    gameSoundSaucer(!a->saucer.used ? GS_NO_SAUCER : a->saucer.small ? GS_SMALL_SAUCER : GS_LARGE_SAUCER);
}

static void update_info(const asteroids_t *a)
{
    static const char *const states[] = {"title", "level", "play", "over"};
    info.state = states[a->state];
    info.level = a->level;
    info.score = a->score;
    info.best = a->best;
    info.ships = a->ships;
    info.rocks = asteroids_rock_count(a);
    info.saucer = !a->saucer.used ? 0 : a->saucer.small ? 2 : 1;
    info.angle_deg = ((int)lroundf(a->angle * 57.29578f) + 360) % 360;
    info.x = (int)a->pos.x;
    info.y = (int)a->pos.y;
    info.alive = a->alive;
    info.shots = a->sounds[AST_SND_FIRE];
    info.jumps = a->sounds[AST_SND_HYPERSPACE];
}

/* ------------------------------------------------------------------ the game's run */

static void load_best(void)
{
    if (best_on_card >= 0) return;
    best_on_card = 0;
    cJSON *j = fileExists(BEST_FILE) ? readJSONFileAsCJSON(BEST_FILE) : NULL;
    const cJSON *b = cJSON_GetObjectItemCaseSensitive(j, "best");
    if (cJSON_IsNumber(b) && b->valuedouble >= 0 && b->valuedouble <= BEST_MAX) best_on_card = b->valueint;
    cJSON_Delete(j);
    if (best_on_card > best) best = best_on_card;
}

/* when a game is over or left: not while playing, a write can take longer than a frame */
static void save_best(void)
{
    char s[32];
    if (best <= best_on_card) return;
    snprintf(s, sizeof(s), "{\"best\":%d}", best);
    if (writeJSONFile(BEST_FILE, s)) best_on_card = best;
    else ESP_LOGE("GAME", "The best score was not saved");
}

bool gameActive(void) { return game != NULL; }

bool gameStart(void)
{
    if (game) return true;
    strip = heap_caps_malloc(RUN * TILE * TILE * sizeof(color_t), MALLOC_CAP_DMA);
    game_t *g = strip ? heap_caps_calloc(1, sizeof(game_t), MALLOC_CAP_SPIRAM) : NULL;
    if (!g) {
        heap_caps_free(strip);
        strip = NULL;
        return false;
    }
    load_best();
    asteroids_init(&g->ast, (uint32_t)esp_timer_get_time(), best);
    turn = 0;
    jump = save_due = false;
    button_us = click_us = 0;
    now_frame = 0;
    n_frames = n_pixels = work_us = 0;
    memset(&info, 0, sizeof(info));
    update_info(&g->ast);
    for (int i = 0; i < 2; i++) audioTrigger(i, &presses_seen[i]);
    second_us = last_us = next_us = esp_timer_get_time();
    TFT_resetclipwin();
    TFT_fillScreen(TFT_BLACK);
    memset(sounds_seen, 0, sizeof(sounds_seen));
    audioGame(true);
    game = g;
    return true;
}

void gameStop(void)
{
    if (!game) return;
    game_t *g = game;
    best = g->ast.best;
    game = NULL;
    gameSoundThrust(false);
    gameSoundSaucer(GS_NO_SAUCER);
    audioGame(false);
    heap_caps_free(g);
    heap_caps_free(strip);
    strip = NULL;
    save_best();
}

void gameTurn(int direction, uint32_t at_us)
{
    turn += at_us - click_us < FAST_US ? FAST_STEPS * direction : direction;
    click_us = at_us;
}

void gameButton(bool down, int64_t at_us)
{
    if (down) jump = true;
    button_us = down ? at_us : 0;
}

int gameWaitMs(void)
{
    const int64_t left = next_us - esp_timer_get_time();
    return left > 0 ? (int)(left / 1000) : 0;
}

bool gameFrame(void)
{
    const int64_t now = esp_timer_get_time();
    if (now < next_us) return true;
    if (button_us && now - button_us >= GAME_LEAVE_MS * 1000LL) return false;
    next_us += FRAME_US;
    if (next_us < now) next_us = now;       /* late: no catching up */

    asteroids_input_t in = {.turn = turn, .hyperspace = jump};
    uint32_t pressed[2];
    bool held[2];
    for (int i = 0; i < 2; i++) {
        uint32_t n;
        held[i] = audioTrigger(i, &n);
        pressed[i] = n - presses_seen[i];
        presses_seen[i] = n;
    }
    const float dt = (now - last_us) * 1e-6f;
    last_us = now;
    turn = 0;
    jump = false;

    /* the screensaver knows only the encoder: the triggers count here too */
    if (screensaverActive()) {              /* the game stands still; a trigger wakes the screen */
        gameSoundThrust(false);
        gameSoundSaucer(GS_NO_SAUCER);
        if (pressed[0] || pressed[1]) screensaverStop();
        return true;
    }
    if (held[0] || held[1] || pressed[0] || pressed[1]) screensaverActivity();

    in.thrust = held[0] || pressed[0];      /* (a press shorter than a frame, too) */
    in.fire = held[1];
    in.fire_presses = pressed[1];
    const ast_state_t before = game->ast.state;
    asteroids_update(&game->ast, dt, &in);
    play_sounds(&game->ast);

    frame_t *f = &game->frame[now_frame], *old = &game->frame[!now_frame];
    clear_frame(f);
    draw_all(f, &game->ast);
    send_changes(f, old);
    now_frame = !now_frame;
    if (game->ast.state == AST_OVER && before != AST_OVER) save_due = true;
    if (save_due && (game->ast.state != AST_OVER || game->ast.time > SAVE_AFTER_S)) {
        save_due = false;
        best = game->ast.best;
        save_best();
    }
    update_info(&game->ast);

    const int64_t end = esp_timer_get_time();
    n_frames++;
    work_us += (int)(end - now);
    if (end - second_us >= 1000000) {
        info.fps = (int)(n_frames * 1000000LL / (end - second_us));
        info.frame_us = work_us / n_frames;
        info.pixels = n_pixels / n_frames;
        n_frames = n_pixels = work_us = 0;
        second_us = end;
    }
    return true;
}

bool gameInfo(game_info_t *i)
{
    *i = info;
    return gameActive();
}
