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
#define CLOCK_SPAN 2756                 // the mean is taken over the pulses of up to 2 s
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
    if (c->n < CLOCK_RING) c->n++;
    while (c->n > 3 && c->now - pulse_at(c, c->n - 1) > CLOCK_SPAN) c->n--;
    if (c->n < 3) return;                               // two alike distances: a missed pulse changes nothing
    const float bpm = 60000.0f * (c->n - 1) / ((c->now - pulse_at(c, c->n - 1)) * CLOCK_BLOCK_MS * (pulses > 0 ? pulses : 1));
    if (bpm < TEMPO_MIN * 0.98f || bpm > TEMPO_MAX * 1.02f) return;
    c->running = true;
    // small differences are the reading's: the Delay's Time stays still
    if (fabsf(bpm - c->bpm) > 0.003f * c->bpm) c->bpm = bpm;
}
