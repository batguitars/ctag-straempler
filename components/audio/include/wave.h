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

#define USR_NAME_MAX 64     // as rest-api.c: the player's path buffer holds "/USR/" + 64 + ".RAW"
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
// the same for any RAW (FatFS paths, e.g. "/RAW/865371.RAW" and its "/RAW/865371.PKS")
int wave_peaks_load_path(const char *pks_path, wave_peaks_t *p);
int wave_peaks_build_path(const char *raw_path, const char *pks_path, wave_progress_t progress);
int wave_peaks_write_path(const char *pks_path, uint32_t frames, const int16_t *minmax, uint32_t n_blocks);

// Fills ncols columns for frames [start, start + len): mins[c] <= maxs[c], or mins[c] >
// maxs[c] for a column past the end. 0 on success.
int wave_columns(const char *name, const wave_peaks_t *p, uint32_t start, uint32_t len, int ncols,
                 int16_t *mins, int16_t *maxs);
int wave_columns_path(const char *raw_path, const wave_peaks_t *p, uint32_t start, uint32_t len, int ncols,
                      int16_t *mins, int16_t *maxs);

// Copies a sound into /USR: its RAW (FatFS path) and its JSN (VFS path, may be NULL),
// with its peak file if it has one (FatFS path, may be NULL). The new name is base, or
// base_2, base_3, ... if taken (always numbered when numbered is true); it goes to out.
// The JSN keeps the original's information (a Freesound sound's license and author) with
// the new name. 0 on success.
int wave_copy(const char *src_raw, const char *src_jsn, const char *src_pks, const char *base, bool numbered,
              char *out, size_t out_sz, wave_progress_t progress);

// ---- markers (step 3): kept in the sound's JSN as "edit": {"start", "end", "slices": [...]}
#define WAVE_MAX_SLICES 32      // slice markers; the slices are the parts between start,
                                // the markers and end
typedef struct {
    uint32_t start, end;        // frames; end is exclusive
    int n;                      // markers, sorted, all inside (start, end)
    uint32_t slices[WAVE_MAX_SLICES];
} wave_marks_t;

void wave_marks_load(const char *name, uint32_t frames, wave_marks_t *m);   // defaults: all, no slices
int wave_marks_save(const char *name, const wave_marks_t *m);
int wave_marks_add(wave_marks_t *m, uint32_t frame);        // 0 added, -1 full/outside/already there
int wave_marks_delete_nearest(wave_marks_t *m, uint32_t frame);
void wave_marks_clip(wave_marks_t *m);                       // drops markers outside (start, end)
int wave_marks_slice_at(const wave_marks_t *m, uint32_t frame, uint32_t *from, uint32_t *to);  // index

#define WAVE_SNAP_FRAMES 220    // markers snap to a zero crossing within 5 ms
// the nearest zero crossing of L+R within max_dist frames of frame (else frame itself)
uint32_t wave_snap(const char *name, uint32_t frame, uint32_t max_dist);
// equal parts between start and end (each boundary snapped)
void wave_grid(const char *name, wave_marks_t *m, int parts);
// transients between start and end from the peak file: a block much louder than the ones
// before it. sensitivity 0 (few) .. 2 (many). Returns the markers found.
int wave_auto_slices(const char *name, const wave_peaks_t *p, wave_marks_t *m, int sensitivity);
// a kit: up to WAVE_KIT_MAX USR sounds joined (each from its start to its end marker) into
// a new /USR/KIT_nnnn, with a slice at each joint, so slice i is sound i. out: its name.
// 0 on success, -1 on errors.
#define WAVE_KIT_MAX 16
int wave_kit(const char *const *names, int n, char *out, size_t out_sz, wave_progress_t progress);

// deletes /USR/<name>.RAW, its JSN and PKS; 0 on success
int wave_delete(const char *name);
// renames a USR sound (RAW, PKS, JSN; the JSN's name and id follow); 0 on success, -2 if
// the new name is taken, -1 on other errors. The voices must have let go of the RAW.
int wave_rename(const char *from, const char *to);
// a USR file name: 1 to USR_NAME_MAX characters of A-Z a-z 0-9 _ -
bool wave_name_ok(const char *name);
// frames [start, end) to a new file <name>_T (or _T_2, ...) with the markers moved along
// and its peak file. 0 on success.
int wave_trim(const char *name, const wave_marks_t *m, char *out, size_t out_sz, wave_progress_t progress);
