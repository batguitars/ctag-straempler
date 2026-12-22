/*
 * Asteroids: the game's logic (asteroids.h).
 *
 * Written for the Strämpler after the game in the Performer sequencer's firmware
 * (Asteroids.cpp), whose licence is:
 *
 * Copyright 2017-2018 Simon Kallweit <simon.kallweit@gmail.com>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this
 * software and associated documentation files (the "Software"), to deal in the Software
 * without restriction, including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software, and to permit
 * persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or
 * substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
 * PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE
 * FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 * OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */
#include <math.h>
#include <string.h>
#include "asteroids.h"

#define TWO_PI 6.2831853f

#define TURN_STEP (TWO_PI / 72)     /* 5 degrees */
#define TURN_SPEED (2 * TWO_PI)     /* radians/s: two turns a second */
#define THRUST 120.0f               /* pixels/s^2 */
#define DRAG 0.5f
#define MAX_SPEED 220.0f
#define SHIP_SCALE 1.4f
#define SHIP_RADIUS 7.0f

#define SHOT_SPEED 200.0f
#define SHOT_LIFE 1.0f
#define FIRE_REPEAT 0.25f

#define HYPER_WAIT 1.0f
#define HYPER_LOSS 8                /* one jump in this many destroys the ship */

#define SHIPS 3
#define EXTRA_SHIP_EVERY 10000
#define LEVEL_TIME 1.5f             /* the level's number shows, then the rocks come */
#define RESPAWN_TIME 1.5f
#define RESPAWN_LATEST 5.0f         /* by then even with a rock near the centre */
#define SAFE_TIME 2.0f
#define OVER_TIME 1.0f              /* before a press leaves "game over" */

#define SAUCER_WAIT_MIN 15.0f       /* seconds of play without one */
#define SAUCER_WAIT_MAX 25.0f
#define SAUCER_RADIUS 11.0f
#define SAUCER_SMALL_RADIUS 6.0f
#define SAUCER_SPEED 45.0f
#define SAUCER_SMALL_SPEED 65.0f
#define SAUCER_SCORE 200
#define SAUCER_SMALL_SCORE 1000
#define SAUCER_SMALL_FROM 3000      /* the score from which half of them are small */
#define SAUCER_SMALL_ONLY 10000     /* from here all are */
#define SAUCER_FIRE_EVERY 1.2f
#define SAUCER_SHOT_SPEED 150.0f
#define SAUCER_SHOT_LIFE 1.3f

static const float rock_radius[] = {6.0f, 11.0f, 20.0f};
static const int rock_score[] = {100, 50, 20};
static const float rock_speed_min[] = {35.0f, 25.0f, 15.0f};
static const float rock_speed_max[] = {80.0f, 55.0f, 35.0f};

static const ast_vec_t ship_shape[] = {{0, -5}, {5, 5}, {0, 3}, {-5, 5}};
#define SHIP_POINTS 4

/* radius 1: the hull, then the dome */
static const ast_vec_t saucer_hull[] = {{-1, 0.1f}, {-0.4f, -0.25f}, {0.4f, -0.25f}, {1, 0.1f},
                                        {0.4f, 0.5f}, {-0.4f, 0.5f}};
static const ast_vec_t saucer_dome[] = {{-0.4f, -0.25f}, {-0.2f, -0.7f}, {0.2f, -0.7f}, {0.4f, -0.25f}};

/* ------------------------------------------------------------------ helpers */

static uint32_t next_random(asteroids_t *g)     /* xorshift32 */
{
    uint32_t x = g->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return g->rng = x;
}

static float randf(asteroids_t *g, float lo, float hi)
{
    return lo + (hi - lo) * (float)(next_random(g) >> 8) * (1.0f / 16777216.0f);
}

/* one turn at most outside +-half a turn, as angles are after a step */
static float wrap_angle(float a) { return a > TWO_PI / 2 ? a - TWO_PI : a < -TWO_PI / 2 ? a + TWO_PI : a; }

static ast_vec_t direction(float angle) { return (ast_vec_t){sinf(angle), -cosf(angle)}; }

static ast_vec_t add(ast_vec_t a, ast_vec_t b, float k)     /* a + b * k */
{
    return (ast_vec_t){a.x + b.x * k, a.y + b.y * k};
}

/* off one edge entirely, then in again at the other */
static void wrap(ast_vec_t *p, float margin)
{
    if (p->x < -margin) p->x += AST_W + 2 * margin;
    else if (p->x > AST_W + margin) p->x -= AST_W + 2 * margin;
    if (p->y < -margin) p->y += AST_H + 2 * margin;
    else if (p->y > AST_H + margin) p->y -= AST_H + 2 * margin;
}

/* the distance squared from c to the line a-b */
static float dist2_to_path(ast_vec_t c, ast_vec_t a, ast_vec_t b)
{
    const float dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
    float t = len2 > 0.0f ? ((c.x - a.x) * dx + (c.y - a.y) * dy) / len2 : 0.0f;
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    const float ex = a.x + t * dx - c.x, ey = a.y + t * dy - c.y;
    return ex * ex + ey * ey;
}

static bool rock_within(const asteroids_t *g, ast_vec_t p, float distance)
{
    for (int i = 0; i < AST_MAX_ROCKS; i++) {
        const ast_rock_t *r = &g->rocks[i];
        if (!r->used) continue;
        const float d = distance + rock_radius[r->size];
        if (dist2_to_path(p, r->pos, r->pos) < d * d) return true;
    }
    return false;
}

float asteroids_rock_radius(ast_size_t size) { return rock_radius[size]; }

int asteroids_rock_count(const asteroids_t *g)
{
    int n = 0;
    for (int i = 0; i < AST_MAX_ROCKS; i++) n += g->rocks[i].used;
    return n;
}

/* ------------------------------------------------------------------ making things */

static void spawn_particle(asteroids_t *g, ast_vec_t pos, ast_vec_t dir, ast_vec_t vel, float life)
{
    for (int i = 0; i < AST_MAX_PARTICLES; i++) {
        ast_particle_t *p = &g->particles[i];
        if (p->left > 0.0f) continue;
        *p = (ast_particle_t){.pos = pos, .vel = vel, .dir = dir, .left = life, .life = life};
        return;
    }
}

static void explode(asteroids_t *g, ast_vec_t pos, ast_vec_t vel, int n)
{
    for (int i = 0; i < n; i++) {
        const ast_vec_t d = direction(randf(g, 0, TWO_PI));
        spawn_particle(g, pos, d, add(vel, d, randf(g, 25, 60)), randf(g, 0.5f, 1.0f));
    }
}

static void set_rock(asteroids_t *g, ast_rock_t *r, ast_size_t size, ast_vec_t pos, ast_vec_t drift)
{
    const ast_vec_t d = direction(randf(g, 0, TWO_PI));
    *r = (ast_rock_t){
        .pos = pos,
        .vel = add(drift, d, randf(g, rock_speed_min[size], rock_speed_max[size])),
        .angle = randf(g, 0, TWO_PI),
        .spin = randf(g, -2, 2),
        .size = size,
        .shape = next_random(g) % AST_SHAPES,
        .used = true,
    };
}

static ast_rock_t *free_rock(asteroids_t *g)
{
    for (int i = 0; i < AST_MAX_ROCKS; i++)
        if (!g->rocks[i].used) return &g->rocks[i];
    return NULL;
}

/* a rock just outside the screen, away from the ship */
static void spawn_large(asteroids_t *g)
{
    ast_rock_t *r = free_rock(g);
    if (!r) return;
    const float out = rock_radius[AST_LARGE];
    ast_vec_t p = {-out, -out};
    for (int tries = 0; tries < 20; tries++) {
        p = next_random(g) & 1 ? (ast_vec_t){randf(g, 0, AST_W), -out} : (ast_vec_t){-out, randf(g, 0, AST_H)};
        const float dx = p.x - g->pos.x, dy = p.y - g->pos.y;
        if (dx * dx + dy * dy > 80.0f * 80.0f) break;
    }
    set_rock(g, r, AST_LARGE, p, (ast_vec_t){0, 0});
}

static void place_ship(asteroids_t *g)
{
    g->alive = true;
    g->pos = (ast_vec_t){AST_W / 2, AST_H / 2};
    g->vel = (ast_vec_t){0, 0};
    g->angle = g->target = 0.0f;
    g->safe = SAFE_TIME;
    g->hyper_wait = g->flame_wait = 0.0f;
}

static void lose_ship(asteroids_t *g)
{
    g->alive = false;
    g->dead_time = 0.0f;
    g->ships--;
    g->sounds[AST_SND_SHIP]++;
    explode(g, g->pos, g->vel, 16);
}

static void set_state(asteroids_t *g, ast_state_t s)
{
    g->state = s;
    g->time = 0.0f;
}

static void no_saucer(asteroids_t *g)
{
    g->saucer.used = false;
    memset(g->saucer_shots, 0, sizeof(g->saucer_shots));
    g->saucer_wait = randf(g, SAUCER_WAIT_MIN, SAUCER_WAIT_MAX);
}

static void title(asteroids_t *g)
{
    no_saucer(g);
    memset(g->rocks, 0, sizeof(g->rocks));
    memset(g->shots, 0, sizeof(g->shots));
    memset(g->particles, 0, sizeof(g->particles));
    g->alive = false;
    g->thrusting = false;
    for (int i = 0; i < 9; i++)         /* rocks of all sizes behind the title */
        set_rock(g, &g->rocks[i], i % 3, (ast_vec_t){randf(g, 0, AST_W), randf(g, 0, AST_H)},
                 (ast_vec_t){0, 0});
    set_state(g, AST_TITLE);
}

static void start_game(asteroids_t *g)
{
    memset(g->rocks, 0, sizeof(g->rocks));
    g->level = 1;
    g->score = 0;
    g->ships = SHIPS;
    g->next_extra = EXTRA_SHIP_EVERY;
    no_saucer(g);
    place_ship(g);
    g->fire_wait = FIRE_REPEAT;         /* the press that starts the game is no shot */
    set_state(g, AST_LEVEL);
}

void asteroids_init(asteroids_t *g, uint32_t seed, int best)
{
    memset(g, 0, sizeof(*g));
    g->rng = seed ? seed : 1;           /* xorshift stays at 0 */
    g->best = best;
    g->pos = (ast_vec_t){AST_W / 2, AST_H / 2};
    for (int s = 0; s < AST_SHAPES; s++)
        for (int i = 0; i < AST_SHAPE_POINTS; i++) {
            const ast_vec_t d = direction(TWO_PI * i / AST_SHAPE_POINTS);
            const float r = randf(g, 0.6f, 1.0f);
            g->shapes[s][i] = (ast_vec_t){d.x * r, d.y * r};
        }
    title(g);
}

/* ------------------------------------------------------------------ playing */

static void add_score(asteroids_t *g, int n)
{
    g->score += n;
    if (g->score > g->best) g->best = g->score;
    if (g->score >= g->next_extra) {
        g->next_extra += EXTRA_SHIP_EVERY;
        g->ships++;
        g->sounds[AST_SND_EXTRA_SHIP]++;
    }
}

static void hit_rock(asteroids_t *g, ast_rock_t *r, bool scores)
{
    const ast_size_t size = r->size;
    const ast_vec_t pos = r->pos, drift = {r->vel.x * 0.5f, r->vel.y * 0.5f};
    explode(g, pos, drift, 4 + 3 * size);
    g->sounds[AST_SND_ROCK_SMALL + size]++;
    r->used = false;
    if (size > AST_SMALL)
        for (int i = 0; i < 2; i++) {
            ast_rock_t *piece = free_rock(g);
            if (piece) set_rock(g, piece, size - 1, pos, drift);
        }
    if (scores) add_score(g, rock_score[size]);
}

static float saucer_radius(const ast_saucer_t *s) { return s->small ? SAUCER_SMALL_RADIUS : SAUCER_RADIUS; }

static void hit_saucer(asteroids_t *g)
{
    ast_saucer_t *s = &g->saucer;
    s->used = false;
    g->saucer_wait = randf(g, SAUCER_WAIT_MIN, SAUCER_WAIT_MAX);
    explode(g, s->pos, s->vel, 12);
    g->sounds[AST_SND_SAUCER]++;
    add_score(g, s->small ? SAUCER_SMALL_SCORE : SAUCER_SCORE);
}

static bool shoot(asteroids_t *g)
{
    for (int i = 0; i < AST_MAX_SHOTS; i++) {
        ast_shot_t *s = &g->shots[i];
        if (s->left > 0.0f) continue;
        const ast_vec_t d = direction(g->angle);
        *s = (ast_shot_t){.pos = add(g->pos, d, 5 * SHIP_SCALE), .vel = add(g->vel, d, SHOT_SPEED),
                          .dir = d, .left = SHOT_LIFE};
        g->sounds[AST_SND_FIRE]++;
        return true;
    }
    return false;
}

static void update_ship(asteroids_t *g, float dt, const asteroids_input_t *in)
{
    g->target += in->turn * TURN_STEP;
    const float left = g->target - g->angle, most = TURN_SPEED * dt;
    g->angle = fabsf(left) <= most ? g->target : g->angle + (left > 0 ? most : -most);
    if (fabsf(g->angle) > TWO_PI / 2) {         /* both, so the way left stays the same */
        const float turned = wrap_angle(g->angle) - g->angle;
        g->angle += turned;
        g->target += turned;
    }

    if (g->hyper_wait > 0.0f) g->hyper_wait -= dt;
    if (in->hyperspace && g->hyper_wait <= 0.0f) {
        g->hyper_wait = HYPER_WAIT;
        g->pos = (ast_vec_t){randf(g, 20, AST_W - 20), randf(g, 20, AST_H - 20)};
        g->vel = (ast_vec_t){0, 0};
        g->sounds[AST_SND_HYPERSPACE]++;
        if (next_random(g) % HYPER_LOSS == 0) {
            lose_ship(g);
            return;
        }
    }

    const ast_vec_t d = direction(g->angle);
    g->thrusting = in->thrust;
    if (g->flame_wait > 0.0f) g->flame_wait -= dt;
    if (in->thrust) {
        g->vel = add(g->vel, d, THRUST * dt);
        if (g->flame_wait <= 0.0f) {
            g->flame_wait = 0.05f;
            const ast_vec_t back = direction(g->angle + TWO_PI / 2 + randf(g, -0.3f, 0.3f));
            spawn_particle(g, add(g->pos, d, -4 * SHIP_SCALE), back, add(g->vel, back, 40), 0.35f);
        }
    }
    g->vel = add(g->vel, g->vel, -DRAG * dt);
    const float speed = sqrtf(g->vel.x * g->vel.x + g->vel.y * g->vel.y);
    if (speed > MAX_SPEED) g->vel = (ast_vec_t){g->vel.x * MAX_SPEED / speed, g->vel.y * MAX_SPEED / speed};
    g->pos = add(g->pos, g->vel, dt);
    wrap(&g->pos, SHIP_RADIUS);

    /* each press is a shot; held, one every FIRE_REPEAT */
    if (g->fire_wait > 0.0f) g->fire_wait -= dt;
    for (int i = 0; i < in->fire_presses && shoot(g); i++) g->fire_wait = FIRE_REPEAT;
    if (in->fire && g->fire_wait <= 0.0f && shoot(g)) g->fire_wait = FIRE_REPEAT;

    if (g->safe > 0.0f) g->safe -= dt;
}

static void move_all(asteroids_t *g, float dt)
{
    for (int i = 0; i < AST_MAX_ROCKS; i++) {
        ast_rock_t *r = &g->rocks[i];
        if (!r->used) continue;
        r->pos = add(r->pos, r->vel, dt);
        r->angle = wrap_angle(r->angle + r->spin * dt);
        wrap(&r->pos, rock_radius[r->size]);
    }
    for (int i = 0; i < AST_MAX_PARTICLES; i++) {
        ast_particle_t *p = &g->particles[i];
        if (p->left <= 0.0f) continue;
        p->pos = add(p->pos, p->vel, dt);
        p->left -= dt;
    }
    for (int i = 0; i < AST_MAX_SHOTS; i++) {
        ast_shot_t *s = &g->shots[i];
        if (s->left <= 0.0f) continue;
        const ast_vec_t from = s->pos;
        s->pos = add(s->pos, s->vel, dt);
        s->left -= dt;
        /* its whole path in this step: a fast shot moves further than a small rock is wide */
        const float across = saucer_radius(&g->saucer);
        if (g->saucer.used && dist2_to_path(g->saucer.pos, from, s->pos) <= across * across) {
            s->left = 0.0f;
            hit_saucer(g);
            continue;
        }
        for (int k = 0; k < AST_MAX_ROCKS; k++) {
            ast_rock_t *r = &g->rocks[k];
            const float radius = rock_radius[r->size];
            if (!r->used || dist2_to_path(r->pos, from, s->pos) > radius * radius) continue;
            s->left = 0.0f;
            hit_rock(g, r, true);
            break;
        }
        wrap(&s->pos, 0.0f);
    }
}

static void ship_against_rocks(asteroids_t *g)
{
    if (!g->alive || g->safe > 0.0f) return;
    for (int i = 0; i < AST_MAX_ROCKS; i++) {
        ast_rock_t *r = &g->rocks[i];
        if (!r->used) continue;
        const float d = SHIP_RADIUS * 0.8f + rock_radius[r->size] * 0.9f;
        if (dist2_to_path(g->pos, r->pos, r->pos) > d * d) continue;
        hit_rock(g, r, true);
        lose_ship(g);
        return;
    }
}

/* ------------------------------------------------------------------ the saucer */

static void spawn_saucer(asteroids_t *g)
{
    ast_saucer_t *s = &g->saucer;
    s->small = g->score >= SAUCER_SMALL_ONLY || (g->score >= SAUCER_SMALL_FROM && (next_random(g) & 1));
    const bool from_left = next_random(g) & 1;
    const float out = saucer_radius(s), speed = s->small ? SAUCER_SMALL_SPEED : SAUCER_SPEED;
    s->pos = (ast_vec_t){from_left ? -out : AST_W + out, randf(g, 40, AST_H - 40)};
    s->vel = (ast_vec_t){from_left ? speed : -speed, 0};
    s->turn_wait = randf(g, 0.8f, 1.6f);
    s->fire_wait = SAUCER_FIRE_EVERY;
    s->used = true;
}

static void saucer_shoot(asteroids_t *g)
{
    const ast_saucer_t *s = &g->saucer;
    for (int i = 0; i < AST_MAX_SAUCER_SHOTS; i++) {
        ast_shot_t *shot = &g->saucer_shots[i];
        if (shot->left > 0.0f) continue;
        float angle = randf(g, 0, TWO_PI);
        if (s->small) {             /* at the ship, closer as the score rises */
            const float off = g->score >= SAUCER_SMALL_ONLY ? 0.1f : 0.3f;
            angle = atan2f(g->pos.x - s->pos.x, s->pos.y - g->pos.y) + randf(g, -off, off);
        }
        const ast_vec_t d = direction(angle);
        *shot = (ast_shot_t){.pos = add(s->pos, d, saucer_radius(s)), .vel = {d.x * SAUCER_SHOT_SPEED, d.y * SAUCER_SHOT_SPEED},
                             .dir = d, .left = SAUCER_SHOT_LIFE};
        g->sounds[AST_SND_SAUCER_FIRE]++;
        return;
    }
}

/* It flies over the rocks (it would not get far among them); its shots break them. */
static void update_saucer(asteroids_t *g, float dt)
{
    ast_saucer_t *s = &g->saucer;
    if (!s->used) {
        if (g->state != AST_PLAY || !g->alive) return;
        g->saucer_wait -= dt;
        if (g->saucer_wait <= 0.0f) spawn_saucer(g);
        return;
    }
    s->turn_wait -= dt;
    if (s->turn_wait <= 0.0f) {     /* level, or up or down at an angle */
        s->turn_wait = randf(g, 0.8f, 1.6f);
        s->vel.y = ((int)(next_random(g) % 3) - 1) * 0.6f * fabsf(s->vel.x);
    }
    s->pos = add(s->pos, s->vel, dt);
    const float out = saucer_radius(s);
    if (s->pos.x < -out || s->pos.x > AST_W + out) {        /* across: gone, no score */
        s->used = false;
        g->saucer_wait = randf(g, SAUCER_WAIT_MIN, SAUCER_WAIT_MAX);
        return;
    }
    if (s->pos.y < -out) s->pos.y += AST_H + 2 * out;
    else if (s->pos.y > AST_H + out) s->pos.y -= AST_H + 2 * out;
    s->fire_wait -= dt;
    if (s->fire_wait <= 0.0f && g->alive) {
        s->fire_wait = SAUCER_FIRE_EVERY;
        saucer_shoot(g);
    }
}

static void move_saucer_shots(asteroids_t *g, float dt)
{
    for (int i = 0; i < AST_MAX_SAUCER_SHOTS; i++) {
        ast_shot_t *s = &g->saucer_shots[i];
        if (s->left <= 0.0f) continue;
        const ast_vec_t from = s->pos;
        s->pos = add(s->pos, s->vel, dt);
        s->left -= dt;
        const float r = SHIP_RADIUS * 0.8f;
        if (g->alive && g->safe <= 0.0f && dist2_to_path(g->pos, from, s->pos) <= r * r) {
            s->left = 0.0f;
            lose_ship(g);
            continue;
        }
        for (int k = 0; k < AST_MAX_ROCKS; k++) {
            ast_rock_t *rock = &g->rocks[k];
            const float radius = rock_radius[rock->size];
            if (!rock->used || dist2_to_path(rock->pos, from, s->pos) > radius * radius) continue;
            s->left = 0.0f;
            hit_rock(g, rock, false);
            break;
        }
        wrap(&s->pos, 0.0f);
    }
}

static void ship_against_saucer(asteroids_t *g)
{
    if (!g->saucer.used || !g->alive || g->safe > 0.0f) return;
    const float d = SHIP_RADIUS * 0.8f + saucer_radius(&g->saucer) * 0.8f;
    if (dist2_to_path(g->pos, g->saucer.pos, g->saucer.pos) > d * d) return;
    hit_saucer(g);
    lose_ship(g);
}

/* the two notes, faster as the rocks go */
static void heartbeat(asteroids_t *g, float dt)
{
    g->beat_wait -= dt;
    if (g->beat_wait > 0.0f) return;
    int work = 0;           /* small rocks still to come: a large one counts 4 */
    for (int i = 0; i < AST_MAX_ROCKS; i++)
        if (g->rocks[i].used) work += 1 << g->rocks[i].size;
    g->beat_wait = 0.25f + 0.75f * (work > 16 ? 1.0f : work / 16.0f);
    g->sounds[g->beat_high ? AST_SND_BEAT_HIGH : AST_SND_BEAT_LOW]++;
    g->beat_high = !g->beat_high;
}

void asteroids_update(asteroids_t *g, float dt, const asteroids_input_t *in)
{
    if (!(dt > 0.0f)) dt = 0.0f;
    if (dt > AST_MAX_DT) dt = AST_MAX_DT;
    g->time += dt;
    g->thrusting = false;

    if (g->state == AST_TITLE && in->fire_presses > 0) {
        start_game(g);
        return;
    }
    if (g->state == AST_OVER && in->fire_presses > 0 && g->time > OVER_TIME) {
        title(g);
        return;
    }

    const bool playing = g->state == AST_LEVEL || g->state == AST_PLAY;
    if (playing) {
        if (g->alive) {
            update_ship(g, dt, in);
        } else {
            g->dead_time += dt;
            const ast_vec_t centre = {AST_W / 2, AST_H / 2};
            if (g->dead_time > RESPAWN_LATEST || (g->dead_time > RESPAWN_TIME && !rock_within(g, centre, 40)))
                place_ship(g);
        }
    }
    move_all(g, dt);
    if (!playing) return;
    update_saucer(g, dt);
    move_saucer_shots(g, dt);
    ship_against_rocks(g);
    ship_against_saucer(g);

    if (g->ships <= 0) {
        g->thrusting = false;
        no_saucer(g);
        set_state(g, AST_OVER);
    } else if (g->state == AST_LEVEL && g->time > LEVEL_TIME) {
        const int n = g->level + 3 > AST_MAX_ROCKS / 4 ? AST_MAX_ROCKS / 4 : g->level + 3;
        for (int i = 0; i < n; i++) spawn_large(g);
        g->beat_wait = 0.0f;
        set_state(g, AST_PLAY);
    } else if (g->state == AST_PLAY) {
        if (asteroids_rock_count(g) == 0 && !g->saucer.used) {
            g->level++;
            set_state(g, AST_LEVEL);
        } else {
            heartbeat(g, dt);
        }
    }
}

/* ------------------------------------------------------------------ drawing */

static void draw_shape(ast_line_fn line, void *ctx, const ast_vec_t *v, int n, ast_vec_t pos,
                       float angle, float scale, int shade)
{
    const float s = sinf(angle) * scale, c = cosf(angle) * scale;
    ast_vec_t a = {pos.x + v[n - 1].x * c - v[n - 1].y * s, pos.y + v[n - 1].x * s + v[n - 1].y * c};
    for (int i = 0; i < n; i++) {
        const ast_vec_t b = {pos.x + v[i].x * c - v[i].y * s, pos.y + v[i].x * s + v[i].y * c};
        line(ctx, a.x, a.y, b.x, b.y, shade);
        a = b;
    }
}

static void draw_shots(ast_line_fn line, void *ctx, const ast_shot_t *shots, int n)
{
    for (int i = 0; i < n; i++) {
        const ast_shot_t *s = &shots[i];
        if (s->left <= 0.0f) continue;
        const ast_vec_t b = add(s->pos, s->dir, 3);
        line(ctx, s->pos.x, s->pos.y, b.x, b.y, 15);
    }
}

static void draw_saucer(ast_line_fn line, void *ctx, const ast_saucer_t *s)
{
    const float r = saucer_radius(s) * 1.1f;
    draw_shape(line, ctx, saucer_hull, 6, s->pos, 0, r, 13);
    draw_shape(line, ctx, saucer_dome, 4, s->pos, 0, r, 13);
    line(ctx, s->pos.x - r, s->pos.y + 0.1f * r, s->pos.x + r, s->pos.y + 0.1f * r, 13);
}

void asteroids_draw(const asteroids_t *g, ast_line_fn line, void *ctx)
{
    for (int i = 0; i < AST_MAX_ROCKS; i++) {
        const ast_rock_t *r = &g->rocks[i];
        if (r->used)
            draw_shape(line, ctx, g->shapes[r->shape], AST_SHAPE_POINTS, r->pos, r->angle,
                       rock_radius[r->size], 9);
    }
    for (int i = 0; i < AST_MAX_PARTICLES; i++) {
        const ast_particle_t *p = &g->particles[i];
        if (p->left <= 0.0f) continue;
        const ast_vec_t b = add(p->pos, p->dir, 3);
        line(ctx, p->pos.x, p->pos.y, b.x, b.y, 1 + (int)(14.0f * p->left / p->life));
    }
    draw_shots(line, ctx, g->shots, AST_MAX_SHOTS);
    draw_shots(line, ctx, g->saucer_shots, AST_MAX_SAUCER_SHOTS);
    if (g->saucer.used) draw_saucer(line, ctx, &g->saucer);
    if (g->state == AST_TITLE) return;
    /* a new ship blinks while nothing can hit it */
    if (g->alive && (g->safe <= 0.0f || (int)(g->safe * 8) % 2 == 0))
        draw_shape(line, ctx, ship_shape, SHIP_POINTS, g->pos, g->angle, SHIP_SCALE, 15);
    const int spare = g->ships - g->alive;
    for (int i = 0; i < spare && i < 8; i++)
        draw_shape(line, ctx, ship_shape, SHIP_POINTS, (ast_vec_t){10 + 12 * i, 28}, 0, 0.9f, 9);
}
