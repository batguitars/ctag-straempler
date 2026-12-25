// tape_deck.h: plays a tape (tape.h) beside the voices and records onto it
//
// The audio task (deck_block) takes 32 frames a track from memory, mixes them in and hands over the take; it
// starts, stops, loops and punches by itself, so a slow card delays none of it. The deck's task keeps the
// tracks read ahead, writes the take and does everything else with the card. Requests return at once; what
// became of them is in the status.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "tape.h"

#define DECK_TRACKS 4           // (at the most the tape's TAPE_TRACKS)
#define DECK_LOOP_MIN TAPE_RATE // samples: a shorter loop is made this long

// a voice as it goes into the mix (as Rec's "voice 1"); mix: both voices, External In, delay and reverb,
// without the tape
typedef enum { DECK_SRC_VOICE1, DECK_SRC_VOICE2, DECK_SRC_INPUT, DECK_SRC_MIX, DECK_SRC_COUNT } deck_src_t;

typedef struct
{
    bool open, busy;            // busy: a request or the end of a take is being worked on
    char name[TAPE_NAME_MAX + 1];
    tape_err_t err;             // of the last request or take
    bool playing, recording;
    bool armed;                 // Rec is on: it records when it plays
    bool waiting;               // for the beat it starts on
    uint32_t pos;               // samples from the tape's start
    int track;
    deck_src_t src;
    bool add, on_beat;
    bool loop;
    uint32_t loop_in, loop_out;
    tape_track_t mix[DECK_TRACKS];
    uint32_t pool_left;         // samples that can still be recorded
    int undo, redo;             // steps there are
    int clips;
    uint32_t levels;            // another number: deck_columns has other levels
    int mixdown;                // percent, -1: none under way
    char mixed[16];             // the last mix down's sound in /USR, or ""
    // since it was opened: blocks a track had no sound for, takes the card ended early, the least read-ahead
    // while playing (samples)
    uint32_t dry, cut_short, least;
} deck_status_t;

// The memory (0.8 MB of PSRAM) and the task's work are there only while a tape is open. false: no memory, or
// too many requests are waiting. When a tape cannot be made or opened, the one that was open stays
bool deck_open(const char *name, bool make);
void deck_close(void);
bool deck_delete(void);         // the open tape
void deck_play(bool on);
void deck_on_beat(bool on);     // it starts with the next beat (Play > Tempo, or the clock at a CV jack)
void deck_record(bool on);      // while it plays: punch in and out; stopped: when it plays
void deck_target(int track, deck_src_t src);        // for the next take
void deck_add(bool on);         // a take is added to what the track has; off: replaces it
bool deck_seek(uint32_t pos);
bool deck_loop(bool on, uint32_t in, uint32_t out);
// a loop's last ms fade over into what lies before its start; at the most 100, 0: off (the jump only does not click)
void deck_loop_fade(int ms);
bool deck_undo(void);           // refused (TAPE_NOTHING) while recording. In a loop each pass is a take
bool deck_redo(void);
bool deck_mixer(int track, float level, float pan, bool mute);
// the loop, or without one all there is, as a stereo sound /USR/TAPE_nnnn; stops the tape. Again: gives up
bool deck_mixdown(void);
void deck_input_delay(int samples);     // how much later the input comes in than what was heard with it
void deck_status(deck_status_t *st);
// What a track has between from and to, in n columns: 0 nothing, 1 a clip, 2 a clip starts; and its highest
// level there, 1 to 255, 0: not known yet. false: not now
bool deck_columns(int track, uint32_t from, uint32_t to, uint8_t *col, uint8_t *level, int n);
const char *deck_err_name(tape_err_t e);
const char *deck_src_name(deck_src_t s);

// ---- the audio task only
int deck_wants(void);           // a bit for each deck_src_t that deck_block is to get
// sum: the mix, n samples (two a frame), the tape is added to it; in: the codec's input or NULL; voice: the
// voices' signals where wanted, or NULL; beat: one begins in this block
void deck_block(float *sum, const int32_t *in, float *const voice[2], int n, bool beat);
// a trigger button as the tape's (0: play and stop, 1: records while down), at its edges
void deck_button(int which, bool down);
bool deck_moving(void);         // plays or records: it needs the card
bool deck_runs_low(void);       // and has little in hand (for the web server)
