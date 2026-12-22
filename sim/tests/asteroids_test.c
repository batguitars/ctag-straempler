/* Asteroids' logic (components/game/asteroids.c): the rules, then long random games. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "asteroids.h"

static int failed, checks;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

#define DT (1.0f / 30)
static const asteroids_input_t NONE;
static asteroids_t g;

static void run(float seconds, asteroids_input_t in)
{
    for (float t = 0; t < seconds; t += DT) {
        asteroids_update(&g, DT, &in);
        in.turn = in.fire_presses = 0;
        in.hyperspace = false;
    }
}

/* a game in play, without rocks but one far-off still one, which keeps the level going */
static void playing(uint32_t seed)
{
    asteroids_init(&g, seed, 0);
    asteroids_update(&g, DT, &(asteroids_input_t){.fire_presses = 1});
    run(1.7f, NONE);
    memset(g.rocks, 0, sizeof(g.rocks));
    g.rocks[0] = (ast_rock_t){.pos = {20, 20}, .size = AST_LARGE, .used = true};
    g.safe = 0;
}

static ast_rock_t *put_rock(float x, float y, ast_size_t size)
{
    g.rocks[1] = (ast_rock_t){.pos = {x, y}, .size = size, .used = true};
    return &g.rocks[1];
}

static void test_start(void)
{
    asteroids_init(&g, 0, 1234);        /* seed 0 must work too */
    CHECK(g.state == AST_TITLE && g.best == 1234 && g.rng != 0);
    run(3, (asteroids_input_t){.turn = 3, .thrust = true, .hyperspace = true});
    CHECK(g.state == AST_TITLE);        /* only fire starts it */
    asteroids_update(&g, DT, &(asteroids_input_t){.fire = true, .fire_presses = 1});
    CHECK(g.state == AST_LEVEL && g.level == 1 && g.ships == 3 && g.score == 0 && g.alive);
    CHECK(g.sounds[AST_SND_FIRE] == 0 && asteroids_rock_count(&g) == 0);
    run(1.6f, NONE);
    CHECK(g.state == AST_PLAY && asteroids_rock_count(&g) == 4);
}

static void test_turn(void)
{
    playing(1);
    run(0.5f, (asteroids_input_t){.turn = 18});          /* 90 degrees clockwise: right */
    CHECK(fabsf(g.angle - 1.5708f) < 1e-3f);
    run(1, (asteroids_input_t){.thrust = true});
    CHECK(g.vel.x > 50 && fabsf(g.vel.y) < 1);
    CHECK(g.thrusting);
    run(DT, NONE);
    CHECK(!g.thrusting);
    run(3, (asteroids_input_t){.turn = -18});
    CHECK(fabsf(g.angle) < 1e-3f);
    run(3, (asteroids_input_t){.turn = 72});            /* once round */
    CHECK(fabsf(g.angle) < 1e-3f);
}

static void test_split_and_score(void)
{
    playing(2);
    put_rock(160, 80, AST_LARGE);
    run(0.5f, (asteroids_input_t){.fire_presses = 1});  /* straight up */
    CHECK(g.score == 20 && asteroids_rock_count(&g) == 3);
    int medium = 0;
    for (int i = 0; i < AST_MAX_ROCKS; i++) medium += g.rocks[i].used && g.rocks[i].size == AST_MEDIUM;
    CHECK(medium == 2 && g.sounds[AST_SND_ROCK_LARGE] == 1);
    playing(2);
    put_rock(160, 80, AST_SMALL);
    run(0.5f, (asteroids_input_t){.fire_presses = 1});
    CHECK(g.score == 100 && asteroids_rock_count(&g) == 1);
    CHECK(g.best == 100);
}

static void test_shots(void)
{
    playing(3);
    asteroids_update(&g, DT, &(asteroids_input_t){.fire_presses = 9});
    CHECK(g.sounds[AST_SND_FIRE] == AST_MAX_SHOTS);
    run(1.1f, NONE);
    for (int i = 0; i < AST_MAX_SHOTS; i++) CHECK(g.shots[i].left <= 0);
    const uint32_t n = g.sounds[AST_SND_FIRE];
    run(0.95f, (asteroids_input_t){.fire = true});      /* held: at once, then 4 a second */
    CHECK(g.sounds[AST_SND_FIRE] - n >= 3 && g.sounds[AST_SND_FIRE] - n <= 4);

    /* the longest step, the fastest shot: no way through a small rock, wherever it lies */
    for (int y = 40; y < 100; y++) {
        playing(4);
        g.vel = (ast_vec_t){0, -220};
        put_rock(160, y, AST_SMALL);
        asteroids_update(&g, 1, &(asteroids_input_t){.fire_presses = 1});
        g.pos = (ast_vec_t){300, 200};
        for (int i = 0; i < 12; i++) asteroids_update(&g, 1, &NONE);
        CHECK(g.score == 100);
    }
}

static void test_ships(void)
{
    playing(5);
    put_rock(160, 120, AST_SMALL);
    asteroids_update(&g, DT, &NONE);
    CHECK(!g.alive && g.ships == 2 && g.state == AST_PLAY && g.sounds[AST_SND_SHIP] == 1);
    run(1.6f, NONE);
    CHECK(g.alive && g.safe > 0);
    put_rock(160, 120, AST_LARGE);      /* nothing hits a new ship */
    run(1, NONE);
    CHECK(g.alive && g.ships == 2);
    run(1.5f, NONE);
    CHECK(!g.alive && g.ships == 1);
    memset(&g.rocks[1], 0, sizeof(g.rocks) - sizeof(g.rocks[0]));
    put_rock(160, 120, AST_LARGE);      /* on the centre: the ship waits, but not for ever */
    run(3, NONE);
    CHECK(!g.alive);
    run(2.2f, NONE);
    CHECK(g.alive);
    for (int i = 0; i < 90 && g.state != AST_OVER; i++) asteroids_update(&g, DT, &NONE);
    CHECK(g.state == AST_OVER && g.ships == 0);
    asteroids_update(&g, DT, &(asteroids_input_t){.fire_presses = 1});
    CHECK(g.state == AST_OVER);         /* too soon: the last shots of a lost game */
    run(1.1f, NONE);
    asteroids_update(&g, DT, &(asteroids_input_t){.fire_presses = 1});
    CHECK(g.state == AST_TITLE && g.best > 0);

    playing(6);
    g.score = 9950;
    put_rock(160, 80, AST_SMALL);
    run(0.5f, (asteroids_input_t){.fire_presses = 1});
    CHECK(g.ships == 4 && g.next_extra == 20000 && g.sounds[AST_SND_EXTRA_SHIP] == 1);
}

static void test_hyperspace(void)
{
    int lost = 0, stayed = 0;
    for (uint32_t s = 1; s <= 4000; s++) {
        playing(s * 7919);
        g.vel = (ast_vec_t){50, 0};
        memset(&g.rocks[0], 0, sizeof(g.rocks[0]));
        g.rocks[0] = (ast_rock_t){.pos = {-20, -20}, .size = AST_LARGE, .used = true};
        asteroids_update(&g, DT, &(asteroids_input_t){.hyperspace = true});
        CHECK(g.pos.x >= 19 && g.pos.x <= AST_W - 19 && g.pos.y >= 19 && g.pos.y <= AST_H - 19);
        CHECK(g.sounds[AST_SND_HYPERSPACE] == 1);
        lost += !g.alive;
        stayed += g.pos.x == 160 && g.pos.y == 120;
        if (g.alive) {
            CHECK(g.vel.x == 0);
            asteroids_update(&g, DT, &(asteroids_input_t){.hyperspace = true});
            CHECK(g.sounds[AST_SND_HYPERSPACE] == 1);   /* not again within a second */
        }
    }
    printf("hyperspace: %d of 4000 ships lost (1 in 8: 500)\n", lost);
    CHECK(lost > 400 && lost < 600 && stayed == 0);
}

static void test_levels(void)
{
    playing(8);
    for (int level = 2; level <= 9; level++) {
        memset(g.rocks, 0, sizeof(g.rocks));
        asteroids_update(&g, DT, &NONE);
        CHECK(g.state == AST_LEVEL && g.level == level);
        g.safe = 100;
        run(1.6f, NONE);
        CHECK(g.state == AST_PLAY && asteroids_rock_count(&g) == (level + 3 > 8 ? 8 : level + 3));
    }
}

static int lines, bad_lines;
static void line(void *ctx, float x0, float y0, float x1, float y1, int shade)
{
    (void)ctx;
    lines++;
    const float m = 300;    /* a lost ship's particles: 1 s at 220 + 60 pixels/s */
    bad_lines += !(x0 > -m && x0 < AST_W + m && x1 > -m && x1 < AST_W + m && y0 > -m && y0 < AST_H + m
                   && y1 > -m && y1 < AST_H + m && shade >= 1 && shade <= 15);
}

/* pressing at random for hours of play: nothing leaves its bounds, no piece of a rock is lost */
static void test_random_games(void)
{
    uint32_t r = 99;
    int games = 0, top_level = 0, most_rocks = 0, most_lines = 0;
    asteroids_init(&g, 4711, 0);
    for (int i = 0; i < 2000000; i++) {
        r = r * 1664525u + 1013904223u;
        const uint32_t k = r >> 8;
        const ast_state_t before = g.state;
        asteroids_input_t in = {.turn = k % 7 == 0 ? (int)(k / 7 % 5) - 2 : 0, .thrust = k / 64 % 16 == 0,
                                .fire = i / 200 % 2, .fire_presses = k / 1024 % 8 == 0,
                                .hyperspace = k / 8192 % 500 == 0};
        asteroids_update(&g, (k / 4096 % 60) * 0.001f, &in);
        if (before == AST_PLAY && g.state == AST_OVER) games++;
        if (g.level > top_level) top_level = g.level;
        const int n = asteroids_rock_count(&g);
        if (n > most_rocks) most_rocks = n;
        CHECK(isfinite(g.pos.x) && isfinite(g.pos.y) && g.pos.x >= -8 && g.pos.x <= AST_W + 8
              && g.pos.y >= -8 && g.pos.y <= AST_H + 8);
        CHECK(fabsf(g.vel.x) < 221 && fabsf(g.vel.y) < 221 && g.ships >= 0);
        lines = 0;
        asteroids_draw(&g, line, NULL);
        if (lines > most_lines) most_lines = lines;
    }
    CHECK(bad_lines == 0);
    CHECK(games > 10);
    printf("random play: %d games, level %d reached, best %d, at most %d rocks and %d lines\n",
           games, top_level, g.best, most_rocks, most_lines);

    /* the most pieces there can be: 8 large rocks, all split twice */
    playing(10);
    memset(g.rocks, 0, sizeof(g.rocks));
    for (int i = 0; i < 8; i++) g.rocks[i] = (ast_rock_t){.pos = {20 + 38 * i, 60}, .size = AST_LARGE, .used = true};
    g.safe = 1e6f;
    for (int pass = 0; pass < 2; pass++) {
        const ast_size_t size = pass ? AST_MEDIUM : AST_LARGE;
        for (int i = 0; i < AST_MAX_ROCKS; i++)
            while (g.rocks[i].used && g.rocks[i].size == size) {
                memset(g.shots, 0, sizeof(g.shots));
                /* a shot standing at this rock may hit another one first: again until it is hit */
                g.shots[0] = (ast_shot_t){.pos = g.rocks[i].pos, .left = 1};
                asteroids_update(&g, 0, &NONE);
            }
    }
    CHECK(asteroids_rock_count(&g) <= AST_MAX_ROCKS);
    CHECK(g.score >= 8 * 20 + 16 * 50);
    int small = 0;
    for (int i = 0; i < AST_MAX_ROCKS; i++) small += g.rocks[i].used;
    CHECK(small + (g.score - 8 * 20 - 16 * 50) / 100 == 32);    /* there, or shot meanwhile */
}

int main(void)
{
    test_start();
    test_turn();
    test_split_and_score();
    test_shots();
    test_ships();
    test_hyperspace();
    test_levels();
    test_random_games();
    printf("asteroids: %d checks, %d failed (state: %zu bytes)\n", checks, failed, sizeof(asteroids_t));
    return failed != 0;
}
