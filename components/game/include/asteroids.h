/*
 * Asteroids, the easter egg: the game's logic only. No screen, sound or ESP-IDF calls, so
 * it is unit tested on the desktop (sim/tests/asteroids_test.c). The caller turns the
 * controls into asteroids_input_t, draws the lines asteroids_draw() hands it, and plays a
 * sound each time one of sounds[] has gone up.
 *
 * Modelled on the game in the Performer sequencer's firmware (src/apps/sequencer/asteroids),
 * Copyright 2017-2018 Simon Kallweit, MIT licence: see asteroids.c.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define AST_W 320
#define AST_H 240
#define AST_MAX_ROCKS 32        /* 8 large ones, each split into 4 small ones */
#define AST_MAX_SHOTS 4
#define AST_MAX_SAUCER_SHOTS 2
#define AST_MAX_PARTICLES 32
#define AST_SHAPES 4
#define AST_SHAPE_POINTS 12
#define AST_MAX_DT 0.05f        /* longer steps are cut to this: the game slows down */

typedef struct { float x, y; } ast_vec_t;

typedef struct {
    int turn;           /* steps of 5 degrees since the last update, clockwise positive */
    bool thrust;        /* held */
    bool fire;          /* held */
    int fire_presses;   /* presses since the last update */
    bool hyperspace;    /* pressed since the last update */
} asteroids_input_t;

typedef enum { AST_TITLE, AST_LEVEL, AST_PLAY, AST_OVER } ast_state_t;
typedef enum { AST_SMALL, AST_MEDIUM, AST_LARGE } ast_size_t;
typedef enum { AST_SND_FIRE, AST_SND_ROCK_SMALL, AST_SND_ROCK_MEDIUM, AST_SND_ROCK_LARGE,
               AST_SND_SHIP, AST_SND_HYPERSPACE, AST_SND_EXTRA_SHIP, AST_SND_BEAT_LOW,
               AST_SND_BEAT_HIGH, AST_SND_SAUCER, AST_SND_SAUCER_FIRE, AST_SND_COUNT } ast_sound_t;

typedef struct {
    ast_vec_t pos, vel;
    float angle, spin;
    uint8_t size, shape;
    bool used;
} ast_rock_t;

typedef struct {
    ast_vec_t pos, vel, dir;
    float left;                 /* seconds to live; 0: unused */
} ast_shot_t;

/* crosses the screen once, shooting: a large one anywhere, a small one at the ship */
typedef struct {
    ast_vec_t pos, vel;
    float turn_wait, fire_wait;
    bool used, small;
} ast_saucer_t;

typedef struct {
    ast_vec_t pos, vel, dir;
    float left, life;           /* left 0: unused */
} ast_particle_t;

typedef struct {
    ast_state_t state;
    float time;                 /* seconds in this state */
    int level, score, best, ships;      /* ships: the one flying included */
    int next_extra;             /* the score that brings the next extra ship */

    bool alive;
    ast_vec_t pos, vel;
    float angle, target;        /* radians, 0 up, clockwise; angle swings to target */
    float dead_time;            /* seconds since the ship was lost */
    float safe;                 /* seconds left in which nothing hits it (a new ship) */
    float fire_wait, hyper_wait, flame_wait;
    bool thrusting;             /* for the engine's sound */

    float beat_wait;
    bool beat_high;
    uint32_t sounds[AST_SND_COUNT];     /* how often each has been started */

    uint32_t rng;
    ast_vec_t shapes[AST_SHAPES][AST_SHAPE_POINTS];     /* radius 1 at most */
    ast_rock_t rocks[AST_MAX_ROCKS];
    ast_shot_t shots[AST_MAX_SHOTS];
    ast_shot_t saucer_shots[AST_MAX_SAUCER_SHOTS];
    ast_saucer_t saucer;
    float saucer_wait;          /* seconds of play until the next one */
    ast_particle_t particles[AST_MAX_PARTICLES];
} asteroids_t;

/* the title screen; best: the best score so far (the caller keeps g->best between games) */
void asteroids_init(asteroids_t *g, uint32_t seed, int best);
void asteroids_update(asteroids_t *g, float dt, const asteroids_input_t *in);

/* shade 1..15; the ends may lie outside the screen */
typedef void (*ast_line_fn)(void *ctx, float x0, float y0, float x1, float y1, int shade);
void asteroids_draw(const asteroids_t *g, ast_line_fn line, void *ctx);

int asteroids_rock_count(const asteroids_t *g);
float asteroids_rock_radius(ast_size_t size);
