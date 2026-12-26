#pragma once
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "audio_types.h"
#include "dsp_lib.h"
#include "fill_buffer.h"

void audioSelfStart(bool on);         // Settings > Voice Start: what no envelope closes sounds without a trigger
void audioVoicesAnew(void);           // a preset was loaded: also what a trigger had stopped
float audioEnvLevel(int k);           // an envelope now, 0 to 1

void initAudio(QueueHandle_t ui_queue_v0, QueueHandle_t ui_queue_v1, QueueHandle_t eff_queue, 
    QueueHandle_t cv_queue_v0, QueueHandle_t cv_queue_v1, QueueHandle_t _mode_handle_v0, QueueHandle_t _mode_handle_v1, 
    QueueHandle_t matrix_event_queue, QueueHandle_t ui_ev_q);
void assignAudioFiles();
// voices playing this slot file (e.g. "/RAW/123.RAW") switch to silence until the next
// assignAudioFiles(), so that the file can be rewritten
void releaseAudioFile(const char *file);
// the markers of /USR/<name>.RAW changed (Rec > Edit): voices playing it read its slices again
void audioSlicesChanged(const char *name);
// Slice mode: the slice a voice plays (0-based; -1 before the first trigger), and how many
int audioGetSlice(int vid, int *count);
// where they are, in frames: at[0..n-1] their starts, at[n] the last one's end; returns n (0: none
// read yet). gen: another number once the voice's sound or its markers have changed
#define AUDIO_SLICE_MARKS 34        // WAVE_MAX_SLICES + 2
int audioSliceMarks(int vid, uint32_t at[AUDIO_SLICE_MARKS], uint32_t *gen);
int audioGetPlayMode(int vid);      // voice_play_state_t
// a voice's file size, read position, start and end, in bytes (test harness state)
void audioGetPlayBounds(int vid, uint32_t *fsize, uint32_t *fpos, uint32_t *start, uint32_t *end);
// the file voice vid plays (FatFS path, e.g. "/RAW/865371.RAW") and its size in bytes; -1 if none
int audioVoiceFile(int vid, char *path, size_t size, uint32_t *fsize);
// the clock's jack (3 to 8; 0: none, the tempo is the menu's) and its pulses a beat
void audioClockPulses(int pulses);
// the tempo in use; clock: 1 the jack's clock runs, 0 it does not (its last tempo, or the
// menu's before it ever came), -1 there is none
float audioTempo(int *clock);
// The tempo and the beats come from outside (Ableton Link), unless a clock is at a CV jack: at the time
// at_us (esp_timer's, its low 32 bits) it was at this beat (0 to BEATS_ROUND). By one task, not more often than every few ms
void audioFollow(bool on, uint32_t at_us, float beat, float bpm);
// voice vid's pitch CV: the smoothed reading in volts, the semitones played from the root
// (CV_PITCH_ROOT_V, before the Pitch setting) and the playback speed (0 with Pitch CV off)
void audioPitchCV(int vid, float *volts, float *semis, float *speed);
// output samples voice vid played with its FIFO run dry (the file reader behind, or the end)
uint32_t audioFifoDry(int vid);
// pieces of 1 KB a sample voice read from PSRAM in the audio task: not in internal RAM in time (read_stage.h)
uint32_t audioUnstaged(int vid);
// a voice plays a sound from the card (from its trigger until the sound or its envelope ends): the web server
// keeps off it
bool audioSamplePlaying(void);
bool audioVoicesRead(void);             // one of the voices plays a sample that is not read to its end
void audioTapeButtons(bool on);          // Tape > Setup > Buttons: the trigger inputs work the tape (tape_deck.h)
// the voice's engine ("Sampler", "Macro Osc", "WORM") and the Macro Osc's note (MIDI, 60 = C4)
const char *audioEngineName(int vid);
// the play screen's live waveform of a Macro Osc voice: its last n (at most AUDIO_SCOPE_LEN)
// output samples, oldest first, and the note's period in samples. Returns false while the
// voice is silent (not the Macro Osc, its envelope off, or paused).
#define AUDIO_SCOPE_LEN 4096
bool audioScopeRead(int vid, int16_t *dst, int n, float *period);
void audioScopeDone(int vid);       // the screen drew it: the next frame may be posted
void audioScopeFlat(int vid, bool wanted);  // a silent voice's flat line: was not drawn, is to come again; or was, and need not
// the load monitor: blocks whose work ran past the block's time, and Macro Osc blocks late
// (silent) since start-up; both should stay 0
uint32_t audioOverBlocks(void);
uint32_t audioLateBlocks(void);
// the output's peaks, 1 full scale, since the last call (one reader: the Live page), and how many
// blocks went over full scale, where they are cut off, since start-up
void audioOutPeaks(float *l, float *r);
uint32_t audioOutClips(void);
// start-up finished (app_main): the output, silent until now, fades in
void audioStartupDone(void);
// trigger input vid as the audio task reads it: held now, and its presses since start-up
bool audioTrigger(int vid, uint32_t *presses);
// the game (components/game): on, everything the module plays fades out (23 ms) and the
// triggers start no voice; off, it fades in again, the voices silent until their next trigger
void audioGame(bool on);
bool audioReady(void);           // start-up finished: the menus draw (the boot logo till then)
uint32_t audioLongGaps(void);       // more than 1.5 ms between two blocks' writes
uint32_t audioI2sUnderruns(void);   // the output ran dry: the DMA sent an old buffer again
void audioI2sPrefill(void);          // test builds: the spare output buffers filled with silence
uint32_t audioI2sStalls(void);      // the I2S link restarted after a stall (should stay 0)
uint32_t audioCodecRepairs(void);   // the codec's setup sent again after a stall (should stay 0)
float audioMacroNote(int vid);
// what the Macro Osc plays now, the CV matrix included: its model, and Harmonics, Timbre,
// Morph and Decay (0..1)
int audioMacroModel(int vid);
void audioMacroValues(int vid, float v[4]);
// the same of the WORM: its mode; X, Y, Z (0..1) and the speed it plays at
int audioWormMode(int vid);
void audioWormValues(int vid, float v[4]);
// a voice's reader task and buffers (the test harness's state, for a voice whose reader
// stopped): the stage it is in, eTaskState, its counters, which task holds each lock,
// the buffer in use and all the buffers' lengths, the FIFO, envelope and the last read
typedef struct {
    const char *stage, *file_lock, *buffer_lock;
    int task_state, manip_stage, buf_index, adsr_state, fade_state, last_fr;
    uint32_t wakes, switches, stale, retrigs, buf_len, buf_rpos, bufs_len[13], b, ahead, ahead_want, fifo_free, fifo_size, last_n, reads;
    uint32_t read_errors, reopens, slow_read_us;       // slow_read_us: the longest read since a tape was opened or closed
} audio_reader_diag_t;
void audioReaderDiag(int vid, audio_reader_diag_t *d);
void audioReadAhead(bool tape);         // the sample voices read further ahead, for a tape beside them
// a sounding sample voice needs the card first: it has less than half of what it should in hand; before a write,
// which can take long, less than nearly all
bool audioReadersShort(bool write);
void audioInjectReadError(int vid);     // test builds: the voice's next card read fails
void enableTrigModeLatch(uint8_t vid);
void disableTrigModeLatch(uint8_t vid);




