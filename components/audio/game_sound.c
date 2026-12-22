// game_sound.c: the easter egg's sounds (game_sound.h)
//
// Each sound is a tone or filtered noise whose pitch (the noise: whose low-pass) slides from
// one frequency to another while it dies away. In flash: it runs only during the game, when
// the voices are off and leave the cache alone.
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "game_sound.h"

#define RATE 44100.0f
#define SMOOTH 0.03f            // the level follows its curve within about 1 ms: no clicks
#define FADE_STEP (1.0f / 256)

typedef enum { SQUARE, SINE, NOISE, BEEPS } kind_t;
static const struct { kind_t kind; float from, to, seconds, level; } sounds[GS_COUNT] = {
    [GS_FIRE] = {SQUARE, 1100, 160, 0.20f, 0.12f},
    [GS_ROCK_SMALL] = {NOISE, 3500, 900, 0.30f, 0.22f},
    [GS_ROCK_MEDIUM] = {NOISE, 1800, 400, 0.45f, 0.26f},
    [GS_ROCK_LARGE] = {NOISE, 900, 150, 0.70f, 0.32f},
    [GS_SHIP] = {NOISE, 1400, 60, 1.40f, 0.38f},
    [GS_HYPERSPACE] = {SINE, 180, 2200, 0.35f, 0.20f},
    [GS_EXTRA_SHIP] = {BEEPS, 1320, 1320, 0.60f, 0.14f},
    [GS_BEAT_LOW] = {SINE, 72, 58, 0.13f, 0.35f},
    [GS_BEAT_HIGH] = {SINE, 84, 68, 0.13f, 0.35f},
    [GS_SAUCER] = {NOISE, 2400, 120, 0.90f, 0.32f},
    [GS_SAUCER_FIRE] = {SQUARE, 700, 1500, 0.15f, 0.09f},
};
#define THRUST_HZ 300
#define THRUST_LEVEL 0.16f
#define SIREN_LEVEL 0.13f
static const struct { float low, high, per_second; } siren[] = {    // up and down between the two
    [GS_LARGE_SAUCER] = {240, 380, 3.5f}, [GS_SMALL_SAUCER] = {520, 800, 6.0f}};

// the UI task's: how often each was started; the audio task plays one when it has gone up
static atomic_uint started[GS_COUNT];
static atomic_bool thrust;
static atomic_int saucer;       // a game_saucer_t

// the audio task's
static struct {
    unsigned seen;
    float left;                 // seconds; 0: over (its level still falls to 0)
    float level, phase, lp;
} st[GS_COUNT];
static float thrust_level, thrust_lp, master;
static float siren_level, siren_phase, siren_sweep;
static int siren_kind;           // the last one: it fades out as what it was
static uint32_t rng = 22222;

void gameSoundPlay(game_sound_t s) { atomic_fetch_add(&started[s], 1); }
void gameSoundThrust(bool on) { atomic_store(&thrust, on); }
void gameSoundSaucer(game_saucer_t s) { atomic_store(&saucer, s); }

void game_sound_reset(void)
{
    memset(st, 0, sizeof(st));
    for (int s = 0; s < GS_COUNT; s++) st[s].seen = atomic_load(&started[s]);
    thrust_level = thrust_lp = master = 0.0f;
    siren_level = siren_phase = siren_sweep = 0.0f;
}

static inline float noise(void)     // -1..1
{
    rng = rng * 1664525u + 1013904223u;
    return (int32_t)rng * (1.0f / 2147483648.0f);
}

// a one-pole low-pass: its coefficient, and the gain that keeps the noise's level
static float lowpass(float hz, float *gain)
{
    const float w = 6.2831853f * hz / RATE, c = w / (1.0f + w);
    *gain = sqrtf((2.0f - c) / c);
    return c;
}

static inline float sine(float phase)       // a parabola each half: near enough
{
    const float p = phase < 0.5f ? phase : phase - 0.5f, x = 16.0f * p * (0.5f - p);
    return phase < 0.5f ? x : -x;
}

// the saucer's siren added to out (mono)
static void render_siren(float *out, int frames)
{
    const int kind = atomic_load(&saucer);
    if (kind != GS_NO_SAUCER) siren_kind = kind;
    else if (siren_level < 1e-5f) return;
    const float want = kind != GS_NO_SAUCER ? SIREN_LEVEL : 0.0f;
    siren_sweep += siren[siren_kind].per_second * frames / RATE;
    if (siren_sweep >= 1.0f) siren_sweep -= 1.0f;
    const float up = siren_sweep < 0.5f ? 2.0f * siren_sweep : 2.0f - 2.0f * siren_sweep;
    const float step = (siren[siren_kind].low + (siren[siren_kind].high - siren[siren_kind].low) * up) / RATE;
    for (int i = 0; i < frames; i++) {
        siren_level += (want - siren_level) * 0.002f;       // 11 ms
        siren_phase += step;
        if (siren_phase >= 1.0f) siren_phase -= 1.0f;
        out[i] += sine(siren_phase) * siren_level;
    }
}

// one sound's next frames added to out (mono)
static void render_one(int s, float *out, int frames)
{
    const float done = 1.0f - st[s].left / sounds[s].seconds;
    float want = 0.0f;
    if (st[s].left > 0.0f) {
        want = sounds[s].level * (1.0f - done) * (sounds[s].kind == SINE ? 1.0f : 1.0f - done);
        if (sounds[s].kind == BEEPS) want = (int)(done * 10) & 1 ? 0.0f : sounds[s].level;
    } else if (st[s].level < 1e-5f) {
        st[s].level = 0.0f;
        return;
    }
    const float hz = sounds[s].from * powf(sounds[s].to / sounds[s].from, done);
    float level = st[s].level, phase = st[s].phase, lp = st[s].lp;
    if (sounds[s].kind == NOISE) {
        float gain;
        const float c = lowpass(hz, &gain);
        for (int i = 0; i < frames; i++) {
            level += (want - level) * SMOOTH;
            lp += (noise() - lp) * c;
            out[i] += lp * gain * level;
        }
    } else {
        const float step = hz / RATE;
        for (int i = 0; i < frames; i++) {
            level += (want - level) * SMOOTH;
            phase += step;
            if (phase >= 1.0f) phase -= 1.0f;
            const float x = sounds[s].kind == SINE ? sine(phase) : phase < 0.5f ? 1.0f : -1.0f;
            out[i] += x * level;
        }
    }
    st[s].level = level;
    st[s].phase = phase;
    st[s].lp = lp;
    st[s].left -= frames / RATE;
    if (st[s].left < 0.0f) st[s].left = 0.0f;
}

void game_sound_render(float *buf, int n_words, bool on)
{
    float mono[32];
    if (!on && master <= 0.0f) return;
    for (int s = 0; s < GS_COUNT; s++) {
        const unsigned n = atomic_load(&started[s]);
        if (n == st[s].seen) continue;
        st[s].seen = n;
        st[s].left = sounds[s].seconds;
    }
    for (int at = 0; at < n_words / 2; at += 32) {
        const int frames = n_words / 2 - at < 32 ? n_words / 2 - at : 32;
        memset(mono, 0, sizeof(mono));
        for (int s = 0; s < GS_COUNT; s++) render_one(s, mono, frames);

        render_siren(mono, frames);
        const float want = atomic_load(&thrust) ? THRUST_LEVEL : 0.0f;
        if (want > 0.0f || thrust_level > 1e-5f) {
            float gain;
            const float c = lowpass(THRUST_HZ, &gain);
            for (int i = 0; i < frames; i++) {
                thrust_level += (want - thrust_level) * 0.002f;     // 11 ms
                thrust_lp += (noise() - thrust_lp) * c;
                mono[i] += thrust_lp * gain * thrust_level;
            }
        }
        for (int i = 0; i < frames; i++) {
            master += on ? FADE_STEP : -FADE_STEP;
            master = master < 0.0f ? 0.0f : master > 1.0f ? 1.0f : master;
            // everything at once stays under full scale, bent softly
            float x = mono[i];
            x = x > 3.0f ? 3.0f : x < -3.0f ? -3.0f : x;
            x = x * (27.0f + x * x) / (27.0f + 9.0f * x * x) * master * 0.9f;
            buf[2 * (at + i)] += x;
            buf[2 * (at + i) + 1] += x;
        }
    }
}
