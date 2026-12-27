// tape.h: the tape's recordings and what is where on it (TAPE_PLAN, step 1; no sound yet)
//
// A tape is a folder, /TAPE/<name>/:
//   POOL.RAW   all recordings one after the other, 16 bit mono, 44.1 kHz; its room is laid out in one piece
//              when the tape is made, so recording changes nothing in the card's file table
//   TAPE.JSN   the clips (which part of the pool plays where on which track), loop, BPM, mixer
// A take goes to the pool's longest free part, and what it replaces is only no longer played: nothing that a
// list or the card's TAPE.JSN plays is written over. Undo is the list of clips from before. Places and lengths are in samples.
//
// One task at a time: there is no lock in here.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "ff.h"

#define TAPE_TRACKS 4
#define TAPE_RATE 44100
#define TAPE_LEN (6u * 60 * TAPE_RATE)
#define TAPE_CLIPS 512          // of all tracks together
#define TAPE_UNDO 8             // takes and edits
#define TAPE_NAME_MAX 32
#ifndef TAPE_POOL_MAX_S         // seconds of recordings: as many as fit up to the first, no tape below the second
#define TAPE_POOL_MAX_S (30 * 60)
#define TAPE_POOL_MIN_S (5 * 60)
#endif
#define TAPE_ALIGN 4096         // a take starts at a multiple of it: writes of 8 KB, none in what is there
#define TAPE_SILENCE UINT32_MAX

typedef enum
{
    TAPE_OK,
    TAPE_NAME,          // not a name: A-Z a-z 0-9 _ -
    TAPE_EXISTS,
    TAPE_NONE,          // no such tape
    TAPE_DAMAGED,       // its TAPE.JSN is missing or cannot be read; it is left alone
    TAPE_NO_ROOM,       // the card has no TAPE_POOL_MIN_S in one piece
    TAPE_CARD,          // the card failed
    TAPE_MEMORY,
    TAPE_POOL_FULL,
    TAPE_TOO_MANY,      // clips
    TAPE_NOT_SAVED,     // done, but only in memory: the card has the list from before
    TAPE_NOTHING,       // to undo or redo, to lift or drop; or an empty take
} tape_err_t;

typedef struct { uint32_t at, from, len; uint8_t track; } tape_clip_t;
enum { TAPE_SEND_DELAY, TAPE_SEND_REVERB, TAPE_SEND_CHORUS, TAPE_SENDS };
typedef struct { float level, pan; bool mute; float send[TAPE_SENDS]; } tape_track_t;        // 0..1, -1..1; the sends 0..1, after level and mute
typedef struct
{
    uint16_t n;
    tape_clip_t clip[TAPE_CLIPS];       // by track, then place; none overlap
    // a mix onto a track: this step changed the track's mixer too, from was to is (its sends stay as they are). mixed: the track + 1, 0: it did not
    uint8_t mixed;
    tape_track_t was, is;
} tape_list_t;

typedef struct
{
    char name[TAPE_NAME_MAX + 1];
    FIL pool;                       // open for reading and writing
    DWORD map[32];                  // its fast seek
    uint32_t pool_len;
    tape_track_t track[TAPE_TRACKS];
    uint8_t stereo;                 // a bit for tracks 1+2 and one for 3+4: the two are left and right of one stereo track (to
                                    // the deck and the pages; here each has its own clips and mixer all the same)
    float bpm;
    uint32_t loop_in, loop_out;
    bool loop;
    int dropped;                    // clips in TAPE.JSN that made no sense (tape_open)
    // the lists: undo steps, the one that plays (now), redo steps
    tape_list_t *list;              // TAPE_UNDO + 1
    int now, last;
    // what was lifted or copied, for tape_drop: its places from its start on. One track's: as track 0. It is not on the card,
    // but its recordings are kept like those of the lists
    tape_list_t *held;
    uint32_t held_len;              // 0: nothing
    bool held_all;                  // of all tracks
    bool held_pair;                 // of a stereo pair: left as track 0, right as 1
    uint32_t saved_end;             // the end of what the card's TAPE.JSN plays
    bool saved;                     // and that is one of the lists
    bool later;                     // takes, edits, undo and redo do not save: tape_save has to follow some time. Until then nothing
                                    // that the card's TAPE.JSN plays is recorded over: after a power cut it is all there
} tape_t;

// Both take some time on a large card (its file table is searched). On an error nothing is open, and no new
// tape is left behind
tape_err_t tape_make(tape_t **t, const char *name);
tape_err_t tape_open(tape_t **t, const char *name);
tape_err_t tape_delete(const char *name);    // not an open one
// Another tape with what t has now: only what is played is copied, one part after the other. buf: TAPE_ALIGN samples; goes: called
// again and again, false: it is given up (TAPE_NOTHING). Without all of it there is no new tape
tape_err_t tape_copy(tape_t *t, const char *name, int16_t *buf, bool (*goes)(int percent));
tape_err_t tape_rename(tape_t *t, const char *name);     // an open one: its folder; the undo steps stay
void tape_close(tape_t *t);         // (does not save)
tape_err_t tape_save(tape_t *t);    // after a change of loop, bpm or tracks; the ones below save themselves (but: later)

// What plays at `at` of a track: a place in the pool or TAPE_SILENCE, for the length returned (at most max;
// 0 only at the tape's end)
uint32_t tape_find(const tape_t *t, int track, uint32_t at, uint32_t max, uint32_t *from);
// after a failed read or write: FatFS refuses the pool from then on
bool tape_reopen(tape_t *t);
// the clip that plays there, or NULL
const tape_clip_t *tape_clip_at(const tape_t *t, int track, uint32_t at);

// A take: begin says where in the pool to write it, and how long it can be; end puts it on the track, in the
// place of what was there. begin forgets the redo steps (their recordings are overwritten)
tape_err_t tape_take_begin(tape_t *t, uint32_t *from, uint32_t *max);
tape_err_t tape_take_room(const tape_t *t, uint32_t *from, uint32_t *max);     // what begin would say; changes nothing
tape_err_t tape_take_end(tape_t *t, int track, uint32_t at, uint32_t from, uint32_t len);
// Of a pair, one step for both: `track` (0, 2) from `from`, the one after it from `right`. tracks, mixer: as tape_bounce's
tape_err_t tape_put_pair(tape_t *t, int track, unsigned tracks, uint32_t at, uint32_t from, uint32_t right, uint32_t len, const tape_track_t *mixer);

// Edits: a step for undo each, and only the list changes, no recording. TAPE_NOTHING: there is nothing there; then what
// is held stays too
#define TAPE_ALL (-1)           // as the track: all of them
#define TAPE_PAIR 16            // added to track 0 or 2: this one and the next. One track's sound dropped there goes to both; a
                                // pair's goes to a pair only
tape_err_t tape_lift(tape_t *t, int track, uint32_t at, uint32_t end, bool cut);       // into held; cut false: a copy
// held from `at` on, in the place of what is there. One track's goes to any track; of all tracks' only those change that
// held has something of
tape_err_t tape_drop(tape_t *t, int track, uint32_t at);
tape_err_t tape_split(tape_t *t, int track, uint32_t at);      // the clip there becomes two
// A recording as in tape_take_end, that is the mix of `tracks` (a bit each): they are empty there now. mixer: the
// track's from now on, or NULL: as it is; undo and redo take it back and forth
tape_err_t tape_bounce(tape_t *t, int track, unsigned tracks, uint32_t at, uint32_t from, uint32_t len, const tape_track_t *mixer);

tape_err_t tape_undo(tape_t *t);
tape_err_t tape_redo(tape_t *t);
