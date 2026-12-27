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
    bool waiting;               // for the beat or the trigger it starts on
    bool counting;              // it waits for the count-in; count: the beats of it there were
    int count;
    bool for_trigger;           // Rec is on, and records from the next trigger on
    uint32_t pos;               // samples from the tape's start
    int track;
    deck_src_t src;
    bool add, on_beat, on_trigger;
    bool loop;
    uint32_t loop_in, loop_out;
    bool part_waits;            // that loop begins when the one that plays comes round (deck_part)
    tape_track_t mix[DECK_TRACKS];
    int stereo;                 // 1: tracks 1+2 are a stereo pair, 2: 3+4, 3: both. `track` is then the pair's first
    uint32_t pool_left;         // samples that can still be recorded
    int undo, redo;             // steps there are
    int clips;
    uint32_t levels;            // another number: deck_columns has other levels
    int mixdown;                // percent, -1: none under way
    int copying;                // the same
    char mixed[16];             // the last mix down's sound in /USR, or ""
    int mixed_track;            // or the track it went onto, from 1 on; 0: none
    bool mixed_cut;             // it was over full scale somewhere, and is cut off there
    uint32_t held;              // samples: what was lifted or copied; 0: nothing
    bool held_all;              // of all tracks
    // since it was opened: blocks a track had no sound for, takes the card ended early, the least read-ahead
    // while playing (samples)
    uint32_t dry, cut_short, least;
    uint32_t faults;            // card reads and writes that failed (most of them tried again, unheard)
    // the longest read and write (us; closing a take and saving the list are writes), and writes over 50 ms
    uint32_t slow_read, slow_write, long_writes;
    bool unsaved;               // the card's TAPE.JSN is older than what plays (a minute at most)
} deck_status_t;

// The memory (0.9 MB of PSRAM) and the task's work are there only while a tape is open. false: no memory, or
// too many requests are waiting. When a tape cannot be made or opened, the one that was open stays
bool deck_open(const char *name, bool make);
// asked by the deck's task when a tape does not fit into the memory: something else gives back what it can spare
// (true: it did). NULL: there is nothing
extern bool (*deck_make_room)(void);
void deck_close(void);
// Tracks 1+2 (1), 3+4 (2) or both (3) as a stereo pair, 0: four mono tracks; the tape's own, it stops for it. A pair records left
// and right, has one mixer (the first track's, its pan as balance) and is edited as one. What is on the tracks stays as it is
bool deck_stereo(int which);
bool deck_delete(void);         // the open tape
// Another tape with what is on the open one, as compact as it goes, without its undo steps; the open one stops and stays open.
// Again: gives up
bool deck_copy(const char *name);
bool deck_rename(const char *name);     // the open tape, also while it plays
void deck_play(bool on);
void deck_on_beat(bool on);     // it starts with the next beat (Play > Tempo, or the clock at a CV jack)
// Rec begins with the next trigger of the voice it records (Input, Mix: of either), and the tape with it if it stands
void deck_on_trigger(bool on);
// Rec on a standing tape: this many beats with a click each, then it starts with the next one; 0: none. Not with deck_on_trigger
void deck_count_in(int beats);
void deck_record(bool on);      // while it plays: punch in and out; stopped: when it plays
void deck_target(int track, deck_src_t src);        // for the next take
void deck_add(bool on);         // a take is added to what the track has; off: replaces it
bool deck_seek(uint32_t pos);
bool deck_loop(bool on, uint32_t in, uint32_t out);
// The loop as long as it is, to the next part of the tape (dir 1) or the one before (-1). While it plays it waits until the
// loop comes round; asked again meanwhile, it is one more on. TAPE_NOTHING: no loop, or the tape has no such part
bool deck_part(int dir);
// the loop from in to out, moved to where its first sound (of the tracks heard) starts. TAPE_NOTHING: none, or it records
bool deck_loop_onset(uint32_t in, uint32_t out);
// a loop's last ms fade over into what lies before its start; at the most 100, 0: off (the jump only does not click). A track
// without sound there does not fade
void deck_loop_fade(int ms);
bool deck_undo(void);           // refused (TAPE_NOTHING) while recording. In a loop each pass is a take
bool deck_redo(void);
// Edits of the tape, a step for undo each (tape.h); not while recording either. Lift takes a part away, Copy leaves it there;
// Drop puts the last one down at `at`, as often as wanted: when the tape stands it goes on to its end, for the next one.
// The part: the take at `at` of the track, what the loop has of the track, or of all tracks
typedef enum { DECK_LIFT, DECK_COPY, DECK_DROP, DECK_SPLIT } deck_edit_t;
typedef enum { DECK_TAKE, DECK_LOOP, DECK_LOOP_ALL } deck_part_t;
bool deck_edit(deck_edit_t what, deck_part_t part, int track, uint32_t at);
bool deck_mixer(int track, float level, float pan, bool mute);
// how much of a track goes into the delay and the reverb (0 to 1), as it is heard: after its level, pan and mute. A mix down is
// without them; a take from the mix has what comes back from them
bool deck_sends(int track, const float send[TAPE_SENDS]);
// the loop, or without one all there is; stops the tape. Again: gives up. onto -1: as a stereo sound /USR/TAPE_nnnn. A track:
// what is heard goes onto it, in mono (a pair: in stereo), and is gone from the others: one step for undo. If the track has nothing else, it plays
// at 100 % in the centre from then on; else its level and pan stay as they are
bool deck_mixdown(int onto);
// The highest level of what Rec records, since the last call (1: full scale). It is measured for a second after each call
float deck_level(void);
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
// voices' signals where wanted, or NULL; what: DECK_AT_*, what begins in this block
enum { DECK_AT_BEAT = 1, DECK_AT_TRIG1 = 2, DECK_AT_TRIG2 = 4 };
void deck_block(float *sum, const int32_t *in, float *const voice[2], int n, int what);
// what the last deck_block had for a send (TAPE_SEND_*), n samples (the chorus's: mono, n / 2); NULL: nothing. (It runs after the effects: for the next block)
const float *deck_send(int which);
// a trigger button as the tape's (0: play and stop, 1: records while down), at its edges
void deck_button(int which, bool down);
// the CV Matrix's: a part on (1) or back; a track's level is moved: by add (0 to 200 %), then times mul
void deck_part_trigger(int dir);
void deck_track_moved(int track, bool moved, float add, float mul);
bool deck_moving(void);         // plays or records: it needs the card
bool deck_runs_low(void);       // and has little in hand (for the web server)
