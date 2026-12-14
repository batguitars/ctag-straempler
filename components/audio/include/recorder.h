// recorder.h: records the codec input or the module's output to the SD card
//
// The audio task hands every block to recorder_audio_block(), which copies it (as 16 bit)
// into a ring buffer in PSRAM; a low-priority writer task moves it to the card in 8 KB
// blocks. A recording is written to /USR/REC.TMP and, once finished, renamed to
// /USR/REC_nnnn.RAW with a REC_nnnn.JSN next to it: the layout of web uploads, so the
// User browser and the slots take it as it is.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { REC_SRC_INPUT, REC_SRC_OUTPUT } rec_source_t;
typedef enum { REC_START_PRESS, REC_START_GATE0, REC_START_GATE1, REC_START_THRESHOLD } rec_start_t;

typedef struct {
    rec_source_t source;
    rec_start_t start;      // press: at once; gate N: while trigger input N is high;
                            // threshold: from the first sample at or above threshold_db
    int threshold_db;       // dBFS, e.g. -30
    bool mono;              // L+R mixed (still stored as two channels, see PROGRESS.md)
    int max_s;              // the recording stops after this many seconds
    bool monitor;           // Rec screen setting: hear the input while the screen is open
} rec_cfg_t;

typedef enum {
    REC_IDLE,       // nothing going on (also after a recording was discarded)
    REC_ARMED,      // waiting for the gate or the threshold
    REC_RECORDING,
    REC_SAVING,     // stopped; the writer empties the buffer and names the file
    REC_DONE,       // saved: see rec_status_t.name
    REC_ERROR       // nothing saved: see rec_status_t.error
} rec_state_t;

typedef struct {
    rec_state_t state;
    uint32_t frames;        // recorded so far (or in the saved file)
    uint32_t max_frames;
    bool cut_short;         // stopped early: the card fell behind and the buffer filled up
    char name[16];          // REC_DONE: the file's base name, e.g. "REC_0003"
    const char *error;      // REC_ERROR: what went wrong
} rec_status_t;

#define REC_SAMPLE_RATE 44100

void recorder_init(void);                       // buffer and writer task; once, at start-up
int recorder_arm(const rec_cfg_t *cfg);         // starts (press) or waits; -1 if busy or no buffer
void recorder_stop(void);                       // stops a recording, or disarms
void recorder_get_status(rec_status_t *st);
const char *recorder_state_name(rec_state_t s);

// Level meter: shows the source while monitor is on (the Record menu is open) or while
// armed or recording. Peaks are 0..1 full scale, the highest since the last call.
void recorder_set_monitor(bool on, rec_source_t src);
// Monitor (the Rec screen's setting): while the screen is open with the source on Input,
// the input goes to the output, at unity, unless External In already sends it there.
void recorder_set_listen(bool on);
void recorder_get_peaks(float *l, float *r);

// Audio task only. recorder_needs_input(): the codec input must be read even if External
// In is off. in is NULL when it was not read; gate[i] is true while trigger input i is high.
bool recorder_needs_input(void);
bool recorder_listening(void);      // add the input to the output (Monitor)
void recorder_audio_block(const int32_t *in, const int32_t *out, int n_samples, const bool gate[2]);
