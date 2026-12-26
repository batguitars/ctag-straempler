#pragma once
#include <stdbool.h>
#include <stdint.h>

// The tempo (Play > Tempo): the Delay's Time in note values, and a clock at a CV jack.

#define TEMPO_MIN 20
#define TEMPO_MAX 300
#define TEMPO_DEFAULT 120

// note values, shortest first; 0: off (the Delay's Time in ms). Saved in presets: add at the end only
enum { TEMPO_NOTE_OFF = 0, TEMPO_NOTES = 12 };
const char *tempo_note_name(int note);
// The note played for one that would last longer than max_ms: half of it, or half of that
int tempo_note_played(int note, float bpm, float max_ms);
float tempo_note_ms(int note, float bpm);

// ---- a clock, looked at once per block of the audio task
#define CLOCK_BLOCK_MS (32 * 1000.0f / 44100.0f)
#define CLOCK_RING 64
typedef struct {
    uint32_t now;                   // blocks
    uint32_t at[CLOCK_RING];        // when the last pulses came
    int head, n;                    // the newest's place, how many
    uint32_t count;                 // pulses so far
    struct { uint32_t at, count; } from, mid;   // the long mean's first pulse, and its next one
    float err;                      // how far off bpm may be (a part of it)
    bool high;                      // the input's level
    bool running;                   // pulses come (bpm keeps the last tempo when they stop)
    float bpm;                      // 0: none known yet
} clock_in_t;
void clock_in_reset(clock_in_t *c);
// cv: the jack's reading (0 V 2048, about 410 a volt); pulses: how many a beat has
void clock_in_block(clock_in_t *c, uint16_t cv, int pulses);

// ---- the beats, for what runs in time with the tempo (the LFOs): held to a clock's pulses, so
// they do not drift apart; its first pulse after a stop is beat 0
#define BEATS_ROUND 192
typedef struct {
    int beat;                       // 0 to BEATS_ROUND - 1
    float part;                     // of it, 0 to 1
    uint32_t first;                 // the clock's count at beat 0
    bool clocked;
} beat_t;
// once per block; c: the clock, NULL without one
void beat_block(beat_t *b, const clock_in_t *c, int pulses, float bpm);
// instead, by a timeline from outside (Ableton Link): it is at this beat, 0 to BEATS_ROUND
void beat_follow(beat_t *b, float at, float bpm);

// ---- the audio task (audio.c): the tempo and the beats come from outside (Ableton Link), unless a clock is at a CV jack: at the time
// at_us (esp_timer's, its low 32 bits) it was at this beat (0 to BEATS_ROUND). By one task, not more often than every few ms
void audioFollow(bool on, uint32_t at_us, float beat, float bpm);
