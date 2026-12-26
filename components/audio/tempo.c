#include "tempo.h"
#include <math.h>
#include <string.h>

static const struct { const char *name; float beats; } notes[TEMPO_NOTES] = {
    {"Off", 0.0f}, {"1/32", 0.125f}, {"1/16 triplet", 1.0f / 6.0f}, {"1/16", 0.25f}, {"1/8 triplet", 1.0f / 3.0f},
    {"1/16 dotted", 0.375f}, {"1/8", 0.5f}, {"1/4 triplet", 2.0f / 3.0f}, {"1/8 dotted", 0.75f}, {"1/4", 1.0f},
    {"1/4 dotted", 1.5f}, {"1/2", 2.0f}};

const char *tempo_note_name(int note)
{
    return notes[note > 0 && note < TEMPO_NOTES ? note : 0].name;
}

float tempo_note_ms(int note, float bpm)
{
    if (note <= 0 || note >= TEMPO_NOTES || !(bpm > 0.0f)) return 0.0f;
    return notes[note].beats * 60000.0f / bpm;
}

int tempo_note_played(int note, float bpm, float max_ms)
{
    while (tempo_note_ms(note, bpm) > max_ms) {
        int half = 0;
        for (int i = 1; i < note; i++)
            if (fabsf(notes[i].beats - 0.5f * notes[note].beats) < 0.001f) half = i;
        if (half == 0) break;
        note = half;
    }
    return note;
}

#define CLOCK_RISE (2048 + 410)         // a pulse begins above about 1 V
#define CLOCK_FALL (2048 + 205)         // and is over below about 0.5 V
#define CLOCK_SPAN 2756                 // a tempo is noticed over the pulses of up to 2 s
#define CLOCK_LONG 11025                // and measured over the last 8 to 16 s
#define CLOCK_EDGE 2.0f                 // a distance is this many blocks off at the most (seen once a block; jitter)
#define CLOCK_LOST 4410                 // the first pulse forgotten after 3.2 s without a second

void clock_in_reset(clock_in_t *c)
{
    memset(c, 0, sizeof(*c));
}

static uint32_t pulse_at(const clock_in_t *c, int ago)
{
    return c->at[(c->head + CLOCK_RING - ago) % CLOCK_RING];
}

void clock_in_block(clock_in_t *c, uint16_t cv, int pulses)
{
    const bool was = c->high;
    c->now++;
    if (cv > CLOCK_RISE) c->high = true;
    else if (cv < CLOCK_FALL) c->high = false;
    const uint32_t since = c->n > 0 ? c->now - pulse_at(c, 0) : 0;
    const float mean = c->n > 1 ? (pulse_at(c, 0) - pulse_at(c, c->n - 1)) / (float)(c->n - 1) : 0.0f;
    if (c->n > 0 && since > (c->n > 1 ? 4.0f * mean + 4.0f : CLOCK_LOST)) {
        c->running = false;
        c->n = 0;
    }
    if (!c->high || was) return;
    if (c->n > 0 && since < 3) return;                  // (a contact's bounce)
    // another distance than before: a new tempo, measured from the last pulse on
    if (c->n > 1 && fabsf(since - mean) > 2.5f + 0.12f * mean) c->n = 1;
    c->head = (c->head + 1) % CLOCK_RING;
    c->at[c->head] = c->now;
    c->count++;
    if (c->n < CLOCK_RING) c->n++;
    while (c->n > 3 && c->now - pulse_at(c, c->n - 1) > CLOCK_SPAN) c->n--;
    if (c->n < 3) return;                               // two alike distances: a missed pulse changes nothing
    // the last pulses (up to 2 s) and all since from (up to 16 s). They differ: another tempo, measured anew
    const uint32_t first = pulse_at(c, c->n - 1);
    const float span = c->now - first, dist = span / (c->n - 1);
    float len = c->now - c->from.at;
    if (!c->running || c->n == 3 || fabsf(len / (c->count - c->from.count) - dist) > 2.0f * CLOCK_EDGE * (1.0f / span + 1.0f / len) * dist) {
        c->from.at = first;
        c->from.count = c->count - (c->n - 1);
        c->mid = c->from;
    } else if (c->now - c->mid.at >= CLOCK_LONG) {
        c->from = c->mid;
        c->mid.at = c->now;
        c->mid.count = c->count;
    }
    len = c->now - c->from.at;
    const float bpm = 60000.0f * (c->count - c->from.count) / (len * CLOCK_BLOCK_MS * (pulses > 0 ? pulses : 1));
    if (bpm < TEMPO_MIN * 0.98f || bpm > TEMPO_MAX * 1.02f) return;
    c->running = true;
    // a new value only if it is another tempo, or clearly more exact: the Delay's Time stays still
    const float err = CLOCK_EDGE / len;
    if (c->bpm > 0.0f && fabsf(bpm - c->bpm) <= (err + c->err) * c->bpm && err > 0.6f * c->err) return;
    c->bpm = bpm;
    c->err = err;
}

// one block on, a little faster or slower towards beat + part: there in about 40 ms, never backwards
static float towards(const beat_t *b, int beat, float part, float step)
{
    float off = beat - b->beat + part - b->part - step;
    if (off > BEATS_ROUND / 2) off -= BEATS_ROUND;
    if (off < -BEATS_ROUND / 2) off += BEATS_ROUND;
    off *= 0.02f;
    return step + (off > 0.5f * step ? 0.5f * step : off < -0.5f * step ? -0.5f * step : off);
}

static void go(beat_t *b, float step)
{
    b->part += step;
    while (b->part >= 1.0f) {
        b->part -= 1.0f;
        b->beat = (b->beat + 1) % BEATS_ROUND;
    }
}

void beat_follow(beat_t *b, float at, float bpm)
{
    const float step = bpm * (CLOCK_BLOCK_MS / 60000.0f);
    const int beat = (int)at;
    if (!b->clocked) {
        b->beat = beat % BEATS_ROUND;
        b->part = at - beat;
        b->clocked = true;
        return;
    }
    go(b, towards(b, beat, at - beat, step));
}

void beat_block(beat_t *b, const clock_in_t *c, int pulses, float bpm)
{
    float step = bpm * (CLOCK_BLOCK_MS / 60000.0f);
    if (pulses < 1) pulses = 1;
    if (c && c->running) {
        const bool begins = !b->clocked;
        if (begins) b->first = c->count - (c->n - 1);
        // where the pulses say it is: the last one's beat, and on from there up to the next one
        float on = (c->now - pulse_at(c, 0)) * step * pulses;
        if (on > 1.0f) on = 1.0f;
        const uint32_t n = c->count - b->first;
        const int beat = n / pulses % BEATS_ROUND;
        const float part = (n % pulses + on) / pulses;
        if (begins) {
            b->beat = beat;
            b->part = part;
        } else step = towards(b, beat, part, step);
    }
    b->clocked = c && c->running;
    go(b, step);
}
