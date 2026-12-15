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
int audioGetPlayMode(int vid);      // voice_play_state_t
// a voice's file size, read position, start and end, in bytes (test harness state)
void audioGetPlayBounds(int vid, uint32_t *fsize, uint32_t *fpos, uint32_t *start, uint32_t *end);
// the file voice vid plays (FatFS path, e.g. "/RAW/865371.RAW") and its size in bytes; -1 if none
int audioVoiceFile(int vid, char *path, size_t size, uint32_t *fsize);
// voice vid's pitch CV: the smoothed reading in volts, the semitones played from the root
// (CV_PITCH_ROOT_V, before the Pitch setting) and the playback speed (0 with Pitch CV off)
void audioPitchCV(int vid, float *volts, float *semis, float *speed);
// output samples voice vid played with its FIFO run dry (the file reader behind, or the end)
uint32_t audioFifoDry(int vid);
// the voice's engine ("Sampler", "Macro Osc") and the Macro Osc's note (MIDI, 60 = C4)
const char *audioEngineName(int vid);
// the overload guard has paused the Macro Osc voices (the audio work past the block)
bool audioOverload(void);
void audioForceOverload(void);      // test builds: the harness's "overload"
float audioMacroNote(int vid);
// a voice's reader task and buffers (the test harness's state, for a voice whose reader
// stopped): the stage it is in, eTaskState, its counters, which task holds each lock,
// the buffer in use and the three buffers' lengths, the FIFO, envelope and the last read
typedef struct {
    const char *stage, *file_lock, *buffer_lock, *counter_lock;
    int task_state, manip_stage, buf_index, adsr_state, fade_state, last_fr;
    uint32_t wakes, switches, stale, retrigs, buf_len, buf_rpos, bufs_len[3], b, fifo_free, fifo_size, last_n, reads;
    uint32_t read_errors, reopens;
} audio_reader_diag_t;
void audioReaderDiag(int vid, audio_reader_diag_t *d);
void audioInjectReadError(int vid);     // test builds: the voice's next card read fails
void enableTrigModeLatch(uint8_t vid);
void disableTrigModeLatch(uint8_t vid);




