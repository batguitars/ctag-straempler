// wave.c: waveform data for the editor, and copies of sounds into /USR (wave.h)
#include "wave.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "ff.h"
#include "cJSON.h"
#include "fileio.h"
#include "close_file.h"

static const char *TAG = "WAVE";

#define CHUNK_BYTES 8192

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

// FatFS file objects come from the heap: with a cache per file a FIL is about 600 bytes
// (over 4 KB with ESP-IDF's 4096-byte sectors: two on the UI task's stack overflowed it).
static FIL *fil_new(void)
{
    return heap_caps_malloc(sizeof(FIL), MALLOC_CAP_DMA);
}

static void *chunk_alloc(void)
{
    void *b = heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_DMA);
    return b ? b : malloc(CHUNK_BYTES);
}

void wave_peaks_free(wave_peaks_t *p)
{
    heap_caps_free(p->minmax);
    p->minmax = NULL;
    p->frames = p->n_blocks = 0;
}

int wave_peaks_write(const char *name, uint32_t frames, const int16_t *minmax, uint32_t n_blocks)
{
    char path[96];
    snprintf(path, sizeof(path), "/USR/%s.PKS", name);
    return wave_peaks_write_path(path, frames, minmax, n_blocks);
}

int wave_peaks_write_path(const char *path, uint32_t frames, const int16_t *minmax, uint32_t n_blocks)
{
    FIL *f = fil_new();
    UINT bw;
    uint8_t hdr[16];
    if (f == NULL || f_open(f, path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        heap_caps_free(f);
        return -1;
    }
    memcpy(hdr, "PKS1", 4);
    put32(hdr + 4, frames);
    put32(hdr + 8, WAVE_BLOCK_FRAMES);
    put32(hdr + 12, n_blocks);
    int ok = f_write(f, hdr, sizeof(hdr), &bw) == FR_OK && bw == sizeof(hdr);
    // the ESP32 is little-endian, as the file
    UINT bytes = n_blocks * 2 * sizeof(int16_t);
    ok = ok && f_write(f, minmax, bytes, &bw) == FR_OK && bw == bytes;
    ok = close_file(f) == FR_OK && ok;
    heap_caps_free(f);
    if (!ok) f_unlink(path);
    return ok ? 0 : -1;
}

int wave_peaks_load(const char *name, wave_peaks_t *p)
{
    char path[96];
    snprintf(path, sizeof(path), "/USR/%s.PKS", name);
    return wave_peaks_load_path(path, p);
}

int wave_peaks_load_path(const char *path, wave_peaks_t *p)
{
    FIL *f = fil_new();
    UINT br;
    uint8_t hdr[16];
    memset(p, 0, sizeof(*p));
    if (f == NULL || f_open(f, path, FA_READ) != FR_OK) {
        heap_caps_free(f);
        return -1;
    }
    int ok = f_read(f, hdr, sizeof(hdr), &br) == FR_OK && br == sizeof(hdr) && memcmp(hdr, "PKS1", 4) == 0 &&
             get32(hdr + 8) == WAVE_BLOCK_FRAMES;
    uint32_t frames = ok ? get32(hdr + 4) : 0, n = ok ? get32(hdr + 12) : 0;
    ok = ok && n == (frames + WAVE_BLOCK_FRAMES - 1) / WAVE_BLOCK_FRAMES && n <= 16 * 1024 * 1024 / 4;
    if (ok) {
        p->minmax = heap_caps_malloc((n ? n : 1) * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
        UINT bytes = n * 2 * sizeof(int16_t);
        ok = p->minmax && f_read(f, p->minmax, bytes, &br) == FR_OK && br == bytes;
    }
    f_close(f);
    heap_caps_free(f);
    if (!ok) {
        wave_peaks_free(p);
        return -1;
    }
    p->frames = frames;
    p->n_blocks = n;
    return 0;
}

int wave_peaks_build(const char *name, wave_progress_t progress)
{
    char raw[96], pks[96];
    snprintf(raw, sizeof(raw), "/USR/%s.RAW", name);
    snprintf(pks, sizeof(pks), "/USR/%s.PKS", name);
    return wave_peaks_build_path(raw, pks, progress);
}

int wave_peaks_build_path(const char *path, const char *pks_path, wave_progress_t progress)
{
    FIL *f = fil_new();
    UINT br;
    if (f == NULL || f_open(f, path, FA_READ) != FR_OK) {
        heap_caps_free(f);
        return -1;
    }
    uint32_t frames = f_size(f) / 4, n = (frames + WAVE_BLOCK_FRAMES - 1) / WAVE_BLOCK_FRAMES;
    int16_t *mm = heap_caps_malloc((n ? n : 1) * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    int16_t *buf = chunk_alloc();
    int ok = mm && buf;
    uint32_t fi = 0;
    int last_pct = -1;
    while (ok && fi < frames) {
        ok = f_read(f, buf, CHUNK_BYTES, &br) == FR_OK && br >= 4;
        for (uint32_t i = 0; ok && i < br / 4 && fi < frames; i++, fi++) {
            uint32_t b = fi / WAVE_BLOCK_FRAMES;
            int16_t l = buf[i * 2], r = buf[i * 2 + 1];
            int16_t lo = l < r ? l : r, hi = l < r ? r : l;
            if (fi % WAVE_BLOCK_FRAMES == 0) {
                mm[b * 2] = lo;
                mm[b * 2 + 1] = hi;
            } else {
                if (lo < mm[b * 2]) mm[b * 2] = lo;
                if (hi > mm[b * 2 + 1]) mm[b * 2 + 1] = hi;
            }
        }
        int pct = (int)((uint64_t)fi * 100 / (frames ? frames : 1));
        if (progress && pct != last_pct) progress(last_pct = pct);
    }
    f_close(f);
    heap_caps_free(f);
    if (ok) ok = wave_peaks_write_path(pks_path, frames, mm, n) == 0;
    ESP_LOGI(TAG, "Peaks of %s: %lu frames, %s", path, (unsigned long)frames, ok ? "written" : "failed");
    heap_caps_free(mm);
    free(buf);
    return ok ? 0 : -1;
}

int wave_columns(const char *name, const wave_peaks_t *p, uint32_t start, uint32_t len, int ncols,
                 int16_t *mins, int16_t *maxs)
{
    char path[96];
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    return wave_columns_path(path, p, start, len, ncols, mins, maxs);
}

int wave_columns_path(const char *raw_path, const wave_peaks_t *p, uint32_t start, uint32_t len, int ncols,
                      int16_t *mins, int16_t *maxs)
{
    for (int c = 0; c < ncols; c++) {
        mins[c] = 1;    // empty
        maxs[c] = 0;
    }
    if (len == 0 || ncols <= 0) return 0;

    // from the peak file down to half a block per column (a peak then shows at most two
    // columns wide); closer in, from the RAW (at most ncols half-blocks: 320 KB)
    if (len / ncols >= WAVE_BLOCK_FRAMES / 2) {
        for (int c = 0; c < ncols; c++) {
            uint32_t fs = start + (uint64_t)c * len / ncols, fe = start + (uint64_t)(c + 1) * len / ncols;
            if (fs >= p->frames) break;
            if (fe > p->frames) fe = p->frames;
            uint32_t b0 = fs / WAVE_BLOCK_FRAMES, b1 = (fe - 1) / WAVE_BLOCK_FRAMES;
            int16_t lo = 32767, hi = -32768;
            for (uint32_t b = b0; b <= b1 && b < p->n_blocks; b++) {
                if (p->minmax[b * 2] < lo) lo = p->minmax[b * 2];
                if (p->minmax[b * 2 + 1] > hi) hi = p->minmax[b * 2 + 1];
            }
            mins[c] = lo;
            maxs[c] = hi;
        }
        return 0;
    }

    // zoomed in: read the visible frames from the RAW (at most ncols blocks)
    FIL *f = fil_new();
    UINT br;
    if (f == NULL || f_open(f, raw_path, FA_READ) != FR_OK) {
        heap_caps_free(f);
        return -1;
    }
    uint32_t frames = f_size(f) / 4, end = start + len;
    if (end > frames) end = frames;
    int16_t *buf = chunk_alloc();
    int ok = buf && start < frames && f_lseek(f, (FSIZE_t)start * 4) == FR_OK;
    uint32_t fi = start;
    while (ok && fi < end) {
        UINT want = (end - fi) * 4 < CHUNK_BYTES ? (end - fi) * 4 : CHUNK_BYTES;
        ok = f_read(f, buf, want, &br) == FR_OK && br >= 4;
        for (uint32_t i = 0; ok && i < br / 4; i++, fi++) {
            int c = (int)((uint64_t)(fi - start) * ncols / len);
            int16_t l = buf[i * 2], r = buf[i * 2 + 1];
            int16_t lo = l < r ? l : r, hi = l < r ? r : l;
            if (mins[c] > maxs[c]) {
                mins[c] = lo;
                maxs[c] = hi;
            } else {
                if (lo < mins[c]) mins[c] = lo;
                if (hi > maxs[c]) maxs[c] = hi;
            }
        }
    }
    f_close(f);
    heap_caps_free(f);
    free(buf);
    return start >= frames || ok ? 0 : -1;
}

// copies bytes [offset, offset + length) of from (all of it: length UINT32_MAX) to to
static int copy_range(const char *from, const char *to, uint32_t offset, uint32_t length, wave_progress_t progress)
{
    FIL *src = fil_new(), *dst = fil_new();
    UINT br, bw;
    if (src == NULL || dst == NULL || f_open(src, from, FA_READ) != FR_OK) {
        heap_caps_free(src);
        heap_caps_free(dst);
        return -1;
    }
    if (f_open(dst, to, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        f_close(src);
        heap_caps_free(src);
        heap_caps_free(dst);
        return -1;
    }
    FSIZE_t size = f_size(src), done = 0;
    if (offset > size) offset = size;
    if (length > size - offset) length = size - offset;
    void *buf = chunk_alloc();
    int ok = buf != NULL && f_lseek(src, offset) == FR_OK, last_pct = -1;
    while (ok && done < length) {
        UINT want = length - done < CHUNK_BYTES ? length - done : CHUNK_BYTES;
        ok = f_read(src, buf, want, &br) == FR_OK && br == want &&
             f_write(dst, buf, br, &bw) == FR_OK && bw == br;
        done += br;
        int pct = (int)(done * 100 / length);
        if (progress && pct != last_pct) progress(last_pct = pct);
    }
    free(buf);
    f_close(src);
    ok = close_file(dst) == FR_OK && ok;
    heap_caps_free(src);
    heap_caps_free(dst);
    if (!ok) f_unlink(to);
    return ok ? 0 : -1;
}

// a free name in /USR: base, or base_2, base_3, ... (always numbered when numbered)
static int free_name(const char *base, bool numbered, char *name, size_t sz)
{
    char path[96];
    FILINFO fi;
    for (int n = numbered ? 2 : 1; n < 100; n++) {
        if (n == 1) snprintf(name, sz, "%.*s", USR_NAME_MAX, base);
        else snprintf(name, sz, "%.*s_%d", USR_NAME_MAX - 3, base, n);
        snprintf(path, sizeof(path), "/USR/%s.RAW", name);
        if (f_stat(path, &fi) == FR_NO_FILE) return 0;
    }
    return -1;
}

static void put_marks(cJSON *j, const wave_marks_t *m)
{
    cJSON *e = cJSON_CreateObject();
    cJSON_AddNumberToObject(e, "start", m->start);
    cJSON_AddNumberToObject(e, "end", m->end);
    cJSON *a = cJSON_AddArrayToObject(e, "slices");
    for (int i = 0; i < m->n; i++) cJSON_AddItemToArray(a, cJSON_CreateNumber(m->slices[i]));
    cJSON_DeleteItemFromObjectCaseSensitive(j, "edit");
    cJSON_AddItemToObject(j, "edit", e);
}

// the JSN of a new USR file name, from src_jsn (VFS path, may be NULL): the original's
// information with the new name; marks: replace "edit" (NULL: keep it)
static void write_new_jsn(const char *src_jsn, const char *name, const char *from_key, const char *from,
                          const wave_marks_t *marks)
{
    char buf[USR_NAME_MAX + 16];
    cJSON *j = src_jsn ? readJSONFileAsCJSON(src_jsn) : NULL;
    if (!cJSON_IsObject(j)) {
        cJSON_Delete(j);
        j = cJSON_CreateObject();
    }
    snprintf(buf, sizeof(buf), "%s.raw", name);
    cJSON_DeleteItemFromObjectCaseSensitive(j, "name");
    cJSON_AddStringToObject(j, "name", buf);
    cJSON_DeleteItemFromObjectCaseSensitive(j, "id");
    cJSON_AddStringToObject(j, "id", name);
    // Freesound keeps the tags as a list: the browsers show tags_s
    const cJSON *tags = cJSON_GetObjectItemCaseSensitive(j, "tags");
    if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(j, "tags_s")) && cJSON_IsArray(tags)) {
        char t[160] = "";
        const cJSON *tag;
        cJSON_ArrayForEach(tag, tags) {
            if (!cJSON_IsString(tag)) continue;
            size_t used = strlen(t);
            snprintf(t + used, sizeof(t) - used, "%s%s", used ? ", " : "", tag->valuestring);
        }
        cJSON_DeleteItemFromObjectCaseSensitive(j, "tags_s");
        cJSON_AddStringToObject(j, "tags_s", t);
    }
    // the User browser prints these as strings: every one must be there
    static const char *const keys[] = {"description", "tags_s", "username", "url", "license"};
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
        if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(j, keys[k]))) {
            cJSON_DeleteItemFromObjectCaseSensitive(j, keys[k]);
            cJSON_AddStringToObject(j, keys[k], "");
        }
    }
    cJSON_DeleteItemFromObjectCaseSensitive(j, from_key);
    cJSON_AddStringToObject(j, from_key, from);
    if (marks) put_marks(j, marks);
    char path[96];
    snprintf(path, sizeof(path), "/sdcard/USR/%s.JSN", name);
    writeJSONObject(path, j);
    cJSON_Delete(j);
}

int wave_copy(const char *src_raw, const char *src_jsn, const char *src_pks, const char *base, bool numbered,
              char *out, size_t out_sz, wave_progress_t progress)
{
    char name[USR_NAME_MAX + 1], path[96], tmp[96];
    FILINFO fi;
    if (free_name(base, numbered, name, sizeof(name)) != 0) return -1;

    // the RAW goes to a .TMP first: the browsers list only .RAW, so a broken copy never shows
    f_mkdir("/USR");
    snprintf(tmp, sizeof(tmp), "/USR/%s.TMP", name);
    if (copy_range(src_raw, tmp, 0, UINT32_MAX, progress) != 0) return -1;
    if (src_pks && f_stat(src_pks, &fi) == FR_OK) {
        char pks[96];
        snprintf(pks, sizeof(pks), "/USR/%s.PKS", name);
        copy_range(src_pks, pks, 0, UINT32_MAX, NULL);   // without it, it is made again when needed
    }
    write_new_jsn(src_jsn, name, "copied_from", src_raw, NULL);

    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    if (f_rename(tmp, path) != FR_OK) {
        f_unlink(tmp);
        return -1;
    }
    snprintf(out, out_sz, "%s", name);
    ESP_LOGI(TAG, "Copied %s to %s", src_raw, path);
    return 0;
}

// ---- markers ----

void wave_marks_load(const char *name, uint32_t frames, wave_marks_t *m)
{
    char path[96];
    m->start = 0;
    m->end = frames;
    m->n = 0;
    snprintf(path, sizeof(path), "/sdcard/USR/%s.JSN", name);
    cJSON *j = readJSONFileAsCJSON(path);
    const cJSON *e = cJSON_GetObjectItemCaseSensitive(j, "edit");
    if (cJSON_IsObject(e)) {
        const cJSON *st = cJSON_GetObjectItemCaseSensitive(e, "start");
        const cJSON *en = cJSON_GetObjectItemCaseSensitive(e, "end");
        const cJSON *sl = cJSON_GetObjectItemCaseSensitive(e, "slices"), *v;
        if (cJSON_IsNumber(st) && st->valuedouble >= 0 && st->valuedouble < frames) m->start = (uint32_t)st->valuedouble;
        if (cJSON_IsNumber(en) && en->valuedouble > m->start && en->valuedouble <= frames) m->end = (uint32_t)en->valuedouble;
        cJSON_ArrayForEach(v, sl) {
            if (cJSON_IsNumber(v) && v->valuedouble >= 0) wave_marks_add(m, (uint32_t)v->valuedouble);
        }
    }
    cJSON_Delete(j);
}

int wave_marks_save(const char *name, const wave_marks_t *m)
{
    char path[96];
    snprintf(path, sizeof(path), "/sdcard/USR/%s.JSN", name);
    cJSON *j = readJSONFileAsCJSON(path);
    bool ok = cJSON_IsObject(j);            // every USR sound has one (uploads, recordings, copies)
    if (ok) {
        put_marks(j, m);
        ok = writeJSONObject(path, j);
    }
    cJSON_Delete(j);
    return ok ? 0 : -1;
}

int wave_marks_add(wave_marks_t *m, uint32_t f)
{
    if (m->n >= WAVE_MAX_SLICES || f <= m->start || f >= m->end) return -1;
    int i = 0;
    while (i < m->n && m->slices[i] < f) i++;
    if (i < m->n && m->slices[i] == f) return -1;
    memmove(&m->slices[i + 1], &m->slices[i], (m->n - i) * sizeof(m->slices[0]));
    m->slices[i] = f;
    m->n++;
    return 0;
}

int wave_marks_delete_nearest(wave_marks_t *m, uint32_t f)
{
    if (m->n == 0) return -1;
    int best = 0;
    for (int i = 1; i < m->n; i++) {
        uint32_t d = m->slices[i] > f ? m->slices[i] - f : f - m->slices[i];
        uint32_t db = m->slices[best] > f ? m->slices[best] - f : f - m->slices[best];
        if (d < db) best = i;
    }
    memmove(&m->slices[best], &m->slices[best + 1], (m->n - best - 1) * sizeof(m->slices[0]));
    m->n--;
    return 0;
}

void wave_marks_clip(wave_marks_t *m)
{
    int k = 0;
    for (int i = 0; i < m->n; i++)
        if (m->slices[i] > m->start && m->slices[i] < m->end) m->slices[k++] = m->slices[i];
    m->n = k;
}

int wave_marks_slice_at(const wave_marks_t *m, uint32_t f, uint32_t *from, uint32_t *to)
{
    if (f < m->start || f >= m->end) return -1;
    int i = 0;
    while (i < m->n && m->slices[i] <= f) i++;
    *from = i == 0 ? m->start : m->slices[i - 1];
    *to = i == m->n ? m->end : m->slices[i];
    return i;
}

uint32_t wave_snap(const char *name, uint32_t frame, uint32_t max_dist)
{
    char path[96];
    UINT br;
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    FIL *f = fil_new();
    if (f == NULL || f_open(f, path, FA_READ) != FR_OK) {
        heap_caps_free(f);
        return frame;
    }
    uint32_t frames = f_size(f) / 4;
    uint32_t a = frame > max_dist ? frame - max_dist : 0, b = frame + max_dist + 1;
    if (b > frames) b = frames;
    int16_t *buf = b > a ? malloc((b - a) * 4) : NULL;
    uint32_t best = frame, best_d = UINT32_MAX;
    if (buf && f_lseek(f, (FSIZE_t)a * 4) == FR_OK && f_read(f, buf, (b - a) * 4, &br) == FR_OK) {
        uint32_t n = br / 4;
        for (uint32_t i = 1; i < n; i++) {
            int prev = buf[(i - 1) * 2] + buf[(i - 1) * 2 + 1], cur = buf[i * 2] + buf[i * 2 + 1];
            if ((prev < 0 && cur >= 0) || (prev > 0 && cur <= 0)) {
                uint32_t at = a + i, d = at > frame ? at - frame : frame - at;
                if (d < best_d) {
                    best_d = d;
                    best = at;
                }
            }
        }
    }
    free(buf);
    f_close(f);
    heap_caps_free(f);
    return best;
}

void wave_grid(const char *name, wave_marks_t *m, int parts)
{
    m->n = 0;
    for (int k = 1; k < parts; k++) {
        uint32_t at = m->start + (uint32_t)((uint64_t)(m->end - m->start) * k / parts);
        wave_marks_add(m, wave_snap(name, at, WAVE_SNAP_FRAMES));
    }
}

// where the sound starts in the block at frame at: the first frame reaching thr (L+R),
// walked back to the last zero or change of sign before it (at most 64 frames), so the
// slice starts on the attack itself, not on the silence before it
static uint32_t onset_in(const char *name, uint32_t at, int thr)
{
    char path[96];
    UINT br = 0;
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    FIL *f = fil_new();
    int16_t *buf = malloc(WAVE_BLOCK_FRAMES * 4);
    uint32_t r = at;
    if (f && buf && f_open(f, path, FA_READ) == FR_OK) {
        if (f_lseek(f, (FSIZE_t)at * 4) == FR_OK && f_read(f, buf, WAVE_BLOCK_FRAMES * 4, &br) == FR_OK) {
            int n = br / 4, i = 0;
            while (i < n && abs(buf[i * 2] + buf[i * 2 + 1]) < thr) i++;
            if (i < n) {
                int sign = buf[i * 2] + buf[i * 2 + 1] > 0, j = i;
                while (j > 0 && i - j < 64) {
                    int v = buf[(j - 1) * 2] + buf[(j - 1) * 2 + 1];
                    if (v == 0 || (v > 0) != sign) break;
                    j--;
                }
                r = at + j;
            }
        }
        f_close(f);
    }
    free(buf);
    heap_caps_free(f);
    return r;
}

int wave_auto_slices(const char *name, const wave_peaks_t *p, wave_marks_t *m, int sensitivity)
{
    static const float ratio[] = {4.0f, 2.5f, 1.6f};      // louder than the blocks before
    static const int floor_level[] = {3277, 1638, 655};    // and at least -20/-26/-34 dBFS
    if (sensitivity < 0) sensitivity = 0;
    if (sensitivity > 2) sensitivity = 2;
    m->n = 0;
    uint32_t b0 = m->start / WAVE_BLOCK_FRAMES + 1, b1 = (m->end + WAVE_BLOCK_FRAMES - 1) / WAVE_BLOCK_FRAMES;
    if (b1 > p->n_blocks) b1 = p->n_blocks;
    uint32_t last = 0;
    for (uint32_t b = b0; b < b1 && m->n < WAVE_MAX_SLICES; b++) {
        int amp = abs(p->minmax[b * 2]) > abs(p->minmax[b * 2 + 1]) ? abs(p->minmax[b * 2]) : abs(p->minmax[b * 2 + 1]);
        int sum = 0, cnt = 0;
        for (uint32_t k = b >= 4 ? b - 4 : 0; k < b; k++, cnt++)
            sum += abs(p->minmax[k * 2]) > abs(p->minmax[k * 2 + 1]) ? abs(p->minmax[k * 2]) : abs(p->minmax[k * 2 + 1]);
        float before = cnt ? (float)sum / cnt : 0.0f;
        if (before < 1.0f) before = 1.0f;
        if (amp < floor_level[sensitivity] || amp < ratio[sensitivity] * before) continue;
        if (last && b - last < 4) continue;     // at least 46 ms apart
        uint32_t at = onset_in(name, b * WAVE_BLOCK_FRAMES, amp / 4);
        if (wave_marks_add(m, at) == 0) last = b;
    }
    return m->n;
}

int wave_trim(const char *name, const wave_marks_t *m, char *out, size_t out_sz, wave_progress_t progress)
{
    char base[USR_NAME_MAX + 4], nn[USR_NAME_MAX + 1], src[96], tmp[96], path[96], jsn[96];
    snprintf(base, sizeof(base), "%.*s_T", USR_NAME_MAX - 5, name);
    if (free_name(base, false, nn, sizeof(nn)) != 0) return -1;
    snprintf(src, sizeof(src), "/USR/%s.RAW", name);
    snprintf(tmp, sizeof(tmp), "/USR/%s.TMP", nn);
    if (copy_range(src, tmp, m->start * 4, (m->end - m->start) * 4, progress) != 0) return -1;
    wave_marks_t t = {.start = 0, .end = m->end - m->start, .n = 0};
    for (int i = 0; i < m->n; i++) wave_marks_add(&t, m->slices[i] - m->start);
    snprintf(jsn, sizeof(jsn), "/sdcard/USR/%s.JSN", name);
    write_new_jsn(jsn, nn, "trimmed_from", name, &t);
    snprintf(path, sizeof(path), "/USR/%s.RAW", nn);
    if (f_rename(tmp, path) != FR_OK) {
        f_unlink(tmp);
        return -1;
    }
    wave_peaks_build(nn, NULL);     // if it fails, it is made when the file is opened
    snprintf(out, out_sz, "%s", nn);
    ESP_LOGI(TAG, "Trimmed %s (%lu-%lu) to %s", name, (unsigned long)m->start, (unsigned long)m->end, path);
    return 0;
}

bool wave_name_ok(const char *name)
{
    size_t n = strlen(name);
    if (n == 0 || n > USR_NAME_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    }
    return true;
}

int wave_delete(const char *name)
{
    char path[96];
    if (!wave_name_ok(name)) return -1;
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    if (f_unlink(path) != FR_OK) return -1;
    snprintf(path, sizeof(path), "/USR/%s.JSN", name);
    f_unlink(path);
    snprintf(path, sizeof(path), "/USR/%s.PKS", name);
    f_unlink(path);
    ESP_LOGI(TAG, "Deleted %s", name);
    return 0;
}

int wave_rename(const char *from, const char *to)
{
    char a[96], b[96];
    FILINFO fi;
    if (!wave_name_ok(from) || !wave_name_ok(to)) return -1;
    snprintf(b, sizeof(b), "/USR/%s.RAW", to);
    // FatFS names are case-insensitive: only a change of case may meet "itself"
    if (strcasecmp(from, to) != 0 && f_stat(b, &fi) != FR_NO_FILE) return -2;
    snprintf(a, sizeof(a), "/USR/%s.RAW", from);
    if (f_rename(a, b) != FR_OK) return -1;
    snprintf(a, sizeof(a), "/USR/%s.PKS", from);
    snprintf(b, sizeof(b), "/USR/%s.PKS", to);
    f_rename(a, b);
    snprintf(a, sizeof(a), "/USR/%s.JSN", from);
    snprintf(b, sizeof(b), "/USR/%s.JSN", to);
    if (f_rename(a, b) == FR_OK) {
        char path[96], raw[USR_NAME_MAX + 8];
        snprintf(path, sizeof(path), "/sdcard/USR/%s.JSN", to);
        cJSON *j = readJSONFileAsCJSON(path);
        if (cJSON_IsObject(j)) {
            snprintf(raw, sizeof(raw), "%s.raw", to);
            cJSON_DeleteItemFromObjectCaseSensitive(j, "name");
            cJSON_AddStringToObject(j, "name", raw);
            cJSON_DeleteItemFromObjectCaseSensitive(j, "id");
            cJSON_AddStringToObject(j, "id", to);
            writeJSONObject(path, j);
        }
        cJSON_Delete(j);
    }
    ESP_LOGI(TAG, "Renamed %s to %s", from, to);
    return 0;
}

int wave_kit(const char *const *names, int n, char *out, size_t out_sz, wave_progress_t progress)
{
    char nn[16], path[96], tmp[96];
    FILINFO fi;
    if (n < 1 || n > WAVE_KIT_MAX) return -1;
    nn[0] = 0;
    for (int k = 1; k < 10000 && !nn[0]; k++) {
        snprintf(path, sizeof(path), "/USR/KIT_%04d.RAW", k);
        if (f_stat(path, &fi) == FR_NO_FILE) snprintf(nn, sizeof(nn), "KIT_%04d", k);
    }
    if (!nn[0]) return -1;
    // the parts: each sound's start..end, and the total for the progress
    uint32_t from[WAVE_KIT_MAX], len[WAVE_KIT_MAX], total = 0;
    for (int i = 0; i < n; i++) {
        snprintf(path, sizeof(path), "/USR/%s.RAW", names[i]);
        if (!wave_name_ok(names[i]) || f_stat(path, &fi) != FR_OK) return -1;
        wave_marks_t m;
        wave_marks_load(names[i], (uint32_t)(fi.fsize / 4), &m);
        from[i] = m.start;
        len[i] = m.end - m.start;
        if (len[i] == 0) return -1;
        total += len[i];
    }
    FIL *src = fil_new(), *dst = fil_new();
    void *buf = chunk_alloc();
    snprintf(tmp, sizeof(tmp), "/USR/%s.TMP", nn);
    int ok = src && dst && buf && f_open(dst, tmp, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK;
    bool dst_open = ok;
    wave_marks_t marks = {.start = 0, .end = total, .n = 0};
    uint32_t done = 0;
    int last_pct = -1;
    for (int i = 0; ok && i < n; i++) {
        if (i > 0) wave_marks_add(&marks, done);
        snprintf(path, sizeof(path), "/USR/%s.RAW", names[i]);
        ok = f_open(src, path, FA_READ) == FR_OK;
        if (!ok) break;
        ok = f_lseek(src, (FSIZE_t)from[i] * 4) == FR_OK;
        uint32_t left = len[i] * 4;
        while (ok && left > 0) {
            UINT want = left < CHUNK_BYTES ? left : CHUNK_BYTES, br, bw;
            ok = f_read(src, buf, want, &br) == FR_OK && br == want &&
                 f_write(dst, buf, br, &bw) == FR_OK && bw == br;
            left -= br;
            int pct = (int)(((uint64_t)done * 4 + len[i] * 4 - left) * 100 / ((uint64_t)total * 4));
            if (progress && pct != last_pct) progress(last_pct = pct);
        }
        f_close(src);
        done += len[i];
    }
    if (dst_open) ok = close_file(dst) == FR_OK && ok;
    heap_caps_free(src);
    heap_caps_free(dst);
    free(buf);
    snprintf(path, sizeof(path), "/USR/%s.RAW", nn);
    if (!ok || f_rename(tmp, path) != FR_OK) {
        f_unlink(tmp);
        return -1;
    }
    // its information: the sounds it holds, in order
    char list[WAVE_KIT_MAX * (USR_NAME_MAX + 2) + 1] = "";
    for (int i = 0; i < n; i++) {
        size_t used = strlen(list);
        snprintf(list + used, sizeof(list) - used, "%s%s", i ? ", " : "", names[i]);
    }
    write_new_jsn(NULL, nn, "kit_of", list, &marks);
    char jsn[96];
    snprintf(jsn, sizeof(jsn), "/sdcard/USR/%s.JSN", nn);
    cJSON *j = readJSONFileAsCJSON(jsn);
    if (cJSON_IsObject(j)) {
        char d[160];
        snprintf(d, sizeof(d), "Kit of %d sounds: %s", n, list);
        cJSON_DeleteItemFromObjectCaseSensitive(j, "description");
        cJSON_AddStringToObject(j, "description", d);
        writeJSONObject(jsn, j);
    }
    cJSON_Delete(j);
    wave_peaks_build(nn, NULL);     // if it fails, it is made when the file is opened
    snprintf(out, out_sz, "%s", nn);
    ESP_LOGI(TAG, "Kit %s: %d sounds, %lu frames", nn, n, (unsigned long)total);
    return 0;
}
