// wave.c: waveform data for the editor, and copies of sounds into /USR (wave.h)
#include "wave.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "ff.h"
#include "cJSON.h"
#include "fileio.h"

static const char *TAG = "WAVE";

#define CHUNK_BYTES 8192
#define USR_NAME_MAX 64     // as rest-api.c: the player's path buffer holds "/USR/" + 64 + ".RAW"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

// FatFS file objects come from the heap: with ESP-IDF's settings (4096-byte sectors, a
// cache per file) a FIL is over 4 KB, and two on the UI task's stack overflowed it.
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
    FIL *f = fil_new();
    UINT bw;
    uint8_t hdr[16];
    snprintf(path, sizeof(path), "/USR/%s.PKS", name);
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
    ok = f_close(f) == FR_OK && ok;
    heap_caps_free(f);
    if (!ok) f_unlink(path);
    return ok ? 0 : -1;
}

int wave_peaks_load(const char *name, wave_peaks_t *p)
{
    char path[96];
    FIL *f = fil_new();
    UINT br;
    uint8_t hdr[16];
    memset(p, 0, sizeof(*p));
    snprintf(path, sizeof(path), "/USR/%s.PKS", name);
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
    char path[96];
    FIL *f = fil_new();
    UINT br;
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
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
    if (ok) ok = wave_peaks_write(name, frames, mm, n) == 0;
    ESP_LOGI(TAG, "Peaks of %s: %lu frames, %s", name, (unsigned long)frames, ok ? "written" : "failed");
    heap_caps_free(mm);
    free(buf);
    return ok ? 0 : -1;
}

int wave_columns(const char *name, const wave_peaks_t *p, uint32_t start, uint32_t len, int ncols,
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
    char path[96];
    FIL *f = fil_new();
    UINT br;
    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    if (f == NULL || f_open(f, path, FA_READ) != FR_OK) {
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

static int copy_file(const char *from, const char *to, wave_progress_t progress)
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
    void *buf = chunk_alloc();
    int ok = buf != NULL, last_pct = -1;
    while (ok && done < size) {
        ok = f_read(src, buf, CHUNK_BYTES, &br) == FR_OK && br > 0 &&
             f_write(dst, buf, br, &bw) == FR_OK && bw == br;
        done += br;
        int pct = (int)(done * 100 / size);
        if (progress && pct != last_pct) progress(last_pct = pct);
    }
    free(buf);
    f_close(src);
    ok = f_close(dst) == FR_OK && ok;
    heap_caps_free(src);
    heap_caps_free(dst);
    if (!ok) f_unlink(to);
    return ok ? 0 : -1;
}

int wave_copy(const char *src_raw, const char *src_jsn, const char *src_pks, const char *base, bool numbered,
              char *out, size_t out_sz, wave_progress_t progress)
{
    char name[USR_NAME_MAX + 1], path[96], tmp[96];
    FILINFO fi;
    int found = 0;
    for (int n = numbered ? 2 : 1; n < 100 && !found; n++) {
        if (n == 1) snprintf(name, sizeof(name), "%.*s", USR_NAME_MAX, base);
        else snprintf(name, sizeof(name), "%.*s_%d", USR_NAME_MAX - 3, base, n);
        snprintf(path, sizeof(path), "/USR/%s.RAW", name);
        found = f_stat(path, &fi) == FR_NO_FILE;
    }
    if (!found) return -1;

    // the RAW goes to a .TMP first: the browsers list only .RAW, so a broken copy never shows
    f_mkdir("/USR");
    snprintf(tmp, sizeof(tmp), "/USR/%s.TMP", name);
    if (copy_file(src_raw, tmp, progress) != 0) return -1;
    if (src_pks && f_stat(src_pks, &fi) == FR_OK) {
        char pks[96];
        snprintf(pks, sizeof(pks), "/USR/%s.PKS", name);
        copy_file(src_pks, pks, NULL);      // without it, it is made again when needed
    }

    cJSON *j = src_jsn ? readJSONFileAsCJSON(src_jsn) : NULL;
    if (!cJSON_IsObject(j)) {
        cJSON_Delete(j);
        j = cJSON_CreateObject();
    }
    char buf[USR_NAME_MAX + 8];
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
    cJSON_DeleteItemFromObjectCaseSensitive(j, "copied_from");
    cJSON_AddStringToObject(j, "copied_from", src_raw);
    snprintf(path, sizeof(path), "/sdcard/USR/%s.JSN", name);
    writeJSONObject(path, j);
    cJSON_Delete(j);

    snprintf(path, sizeof(path), "/USR/%s.RAW", name);
    if (f_rename(tmp, path) != FR_OK) {
        f_unlink(tmp);
        return -1;
    }
    snprintf(out, out_sz, "%s", name);
    ESP_LOGI(TAG, "Copied %s to %s", src_raw, path);
    return 0;
}
