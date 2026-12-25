// preview.h: plays part of a sound from memory, mixed into the output (auditioning a slice
// in the editor). The UI task loads it; the audio task mixes it in. Up to PREVIEW_MAX_FRAMES
// (about 5.9 s), less if there is not the memory for it; a longer part is cut there.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PREVIEW_MAX_FRAMES (256 * 1024)

int preview_play(const char *name, uint32_t start, uint32_t frames);   // /USR/<name>.RAW; 0 ok
int preview_play_file(const char *path, uint32_t start, uint32_t frames);  // a RAW file ("/RAW/x.RAW"); 0 ok
void preview_stop(void);
void preview_release(void);     // stops and frees the buffer (leaving the editor)
// playing: whether it sounds; pos: the frame of the sound it is at
bool preview_status(uint32_t *pos);
const char *preview_file(void);  // the file played last ("" none): for the test harness

// audio task: adds the preview to the mix (full scale 1.0, interleaved stereo)
void preview_mix(float *sum, int n_samples);
