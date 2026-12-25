// tape_deck.h: plays a tape (tape.h) beside the voices and records onto it
//
// The audio task (deck_block) takes 32 frames a track from memory, mixes them in and hands over the take; it
// starts, stops and punches by itself, so a slow card delays none of it. The deck's task keeps the tracks
// read ahead, writes the take and does everything else with the card. Requests return at once; what became of
// them is in the status.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "tape.h"

#define DECK_TRACKS 2           // of the tape's TAPE_TRACKS

// a voice as it goes into the mix (as Rec's "voice 1"); mix: both voices, External In, delay and reverb,
// without the tape
typedef enum { DECK_SRC_VOICE1, DECK_SRC_VOICE2, DECK_SRC_INPUT, DECK_SRC_MIX, DECK_SRC_COUNT } deck_src_t;

typedef struct
{
    bool open, busy;            // busy: a request or the end of a take is being worked on
    char name[TAPE_NAME_MAX + 1];
    tape_err_t err;             // of the last request or take
    bool playing, recording;
    uint32_t pos;               // samples from the tape's start
    int track;
    deck_src_t src;
    uint32_t pool_left;         // samples that can still be recorded
    int undo, redo;             // steps there are
    int clips;
    // since it was opened: blocks a track had no sound for, takes the card ended early, the least read-ahead
    // while playing (samples)
    uint32_t dry, cut_short, least;
} deck_status_t;

// The memory (0.8 MB of PSRAM) and the task's work are there only while a tape is open. false: no memory, or
// a request is still waiting
bool deck_open(const char *name, bool make);
void deck_close(void);
void deck_play(bool on);
void deck_record(bool on);      // while it plays: punch in and out; stopped: when it plays
void deck_target(int track, deck_src_t src);        // for the next take
bool deck_seek(uint32_t pos);
bool deck_undo(void);           // refused (TAPE_NOTHING) while recording
bool deck_redo(void);
bool deck_mixer(int track, float level, float pan, bool mute);
void deck_input_delay(int samples);     // how much later the input comes in than what was heard with it
void deck_status(deck_status_t *st);
const char *deck_err_name(tape_err_t e);
const char *deck_src_name(deck_src_t s);

// ---- the audio task only
bool deck_wants_input(void);
bool deck_wants_voice(int vid);
// sum: the mix, n samples (two a frame), the tape is added to it; in: the codec's input or NULL; voice: the
// voices' signals where wanted, or NULL
void deck_block(float *sum, const int32_t *in, float *const voice[2], int n);
bool deck_moving(void);         // plays or records: it needs the card
