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
#define TAPE_UNDO 8             // takes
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
    TAPE_NOTHING,       // to undo or redo; or an empty take
} tape_err_t;

typedef struct { uint32_t at, from, len; uint8_t track; } tape_clip_t;
typedef struct { uint16_t n; tape_clip_t clip[TAPE_CLIPS]; } tape_list_t;      // by track, then place; none overlap
typedef struct { float level, pan; bool mute; } tape_track_t;                  // 0..1, -1..1

typedef struct
{
    char name[TAPE_NAME_MAX + 1];
    FIL pool;                       // open for reading and writing
    DWORD map[32];                  // its fast seek
    uint32_t pool_len;
    tape_track_t track[TAPE_TRACKS];
    float bpm;
    uint32_t loop_in, loop_out;
    bool loop;
    int dropped;                    // clips in TAPE.JSN that made no sense (tape_open)
    // the lists: undo steps, the one that plays (now), redo steps
    tape_list_t *list;              // TAPE_UNDO + 1
    int now, last;
    uint32_t saved_end;             // the end of what the card's TAPE.JSN plays
    bool saved;                     // and that is one of the lists
    bool later;                     // takes, undo and redo do not save: tape_save has to follow some time. Until then nothing
                                    // that the card's TAPE.JSN plays is recorded over: after a power cut it is all there
} tape_t;

// Both take some time on a large card (its file table is searched). On an error nothing is open, and no new
// tape is left behind
tape_err_t tape_make(tape_t **t, const char *name);
tape_err_t tape_open(tape_t **t, const char *name);
tape_err_t tape_delete(const char *name);    // not an open one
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

tape_err_t tape_undo(tape_t *t);
tape_err_t tape_redo(tape_t *t);
