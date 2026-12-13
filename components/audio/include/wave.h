// wave.h: waveform data for the editor (Rec > Edit), and copies of sounds into /USR
//
// A sound's peak file, /USR/<name>.PKS, holds the minimum and maximum sample (left and
// right together) of every WAVE_BLOCK_FRAMES frames:
//     "PKS1", u32 frames, u32 block frames, u32 blocks, then per block int16 min, int16 max
// (little-endian). The recorder writes it with the recording; for other files
// wave_peaks_build() makes it from the RAW once. The screen's columns come from it when a
// column spans at least half a block, otherwise from the RAW's visible part.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WAVE_BLOCK_FRAMES 512

typedef struct {
    uint32_t frames;
    uint32_t n_blocks;
    int16_t *minmax;        // n_blocks pairs: min, max
} wave_peaks_t;

typedef void (*wave_progress_t)(int percent);

// name: the base name in /USR, e.g. "REC_0001". 0 on success.
int wave_peaks_load(const char *name, wave_peaks_t *p);
void wave_peaks_free(wave_peaks_t *p);
int wave_peaks_build(const char *name, wave_progress_t progress);
int wave_peaks_write(const char *name, uint32_t frames, const int16_t *minmax, uint32_t n_blocks);

// Fills ncols columns for frames [start, start + len): mins[c] <= maxs[c], or mins[c] >
// maxs[c] for a column past the end. 0 on success.
int wave_columns(const char *name, const wave_peaks_t *p, uint32_t start, uint32_t len, int ncols,
                 int16_t *mins, int16_t *maxs);

// Copies a sound into /USR: its RAW (FatFS path) and its JSN (VFS path, may be NULL),
// with its peak file if it has one (FatFS path, may be NULL). The new name is base, or
// base_2, base_3, ... if taken (always numbered when numbered is true); it goes to out.
// The JSN keeps the original's information (a Freesound sound's license and author) with
// the new name. 0 on success.
int wave_copy(const char *src_raw, const char *src_jsn, const char *src_pks, const char *base, bool numbered,
              char *out, size_t out_sz, wave_progress_t progress);
