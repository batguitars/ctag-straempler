#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fileio.h"
#include "tape.h"

static const char *TAG = "TAPE";

#define DIR_ALL "/TAPE"
#define KEEP_FREE (1024 * 1024)     // bytes the pool leaves on the card: TAPE.JSN is saved beside the old one

// /TAPE/<name>/<file>, for FatFS (vfs: for fileio.c)
static const char *path_of(char *out, size_t size, bool vfs, const char *name, const char *file)
{
    snprintf(out, size, "%s" DIR_ALL "/%s%s%s", vfs ? "/sdcard" : "", name, file[0] ? "/" : "", file);
    return out;
}
#define PATH(name, file) path_of((char[80]){0}, 80, false, name, file)
#define VFS_PATH(name, file) path_of((char[80]){0}, 80, true, name, file)

static bool name_ok(const char *name)
{
    const size_t n = strlen(name);
    return n > 0 && n <= TAPE_NAME_MAX &&
           strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == n;
}

static bool exists(const char *path)
{
    FILINFO *fi = malloc(sizeof(*fi));      // (long names: too much for a small stack)
    const bool yes = fi && f_stat(path, fi) == FR_OK;
    free(fi);
    return yes;
}

static tape_t *new_tape(const char *name)
{
    tape_t *t = heap_caps_calloc(1, sizeof(*t), MALLOC_CAP_SPIRAM);
    if (!t) return NULL;
    t->list = heap_caps_calloc(TAPE_UNDO + 1, sizeof(*t->list), MALLOC_CAP_SPIRAM);
    if (!t->list)
    {
        heap_caps_free(t);
        return NULL;
    }
    strcpy(t->name, name);
    for (int i = 0; i < TAPE_TRACKS; i++) t->track[i] = (tape_track_t){.level = 1.0f};
    t->bpm = 120.0f;
    t->loop_out = 8 * TAPE_RATE;        // four bars
    return t;
}

static void free_tape(tape_t *t)
{
    heap_caps_free(t->list);
    heap_caps_free(t);
}

void tape_close(tape_t *t)
{
    if (!t) return;
    f_close(&t->pool);
    free_tape(t);
}

static FRESULT open_pool(tape_t *t)
{
    FRESULT fr = f_open(&t->pool, PATH(t->name, "POOL.RAW"), FA_READ | FA_WRITE | FA_OPEN_EXISTING);
    if (fr != FR_OK) return fr;
    const FSIZE_t n = f_size(&t->pool) / 2;
    t->pool_len = n > UINT32_MAX / 2 ? UINT32_MAX / 2 : (uint32_t)n;
    // (a pool copied to another card can be in many pieces: then the seeks search)
    t->map[0] = sizeof(t->map) / sizeof(t->map[0]);
    t->pool.cltbl = t->map;
    if (f_lseek(&t->pool, CREATE_LINKMAP) != FR_OK) t->pool.cltbl = NULL;
    return FR_OK;
}

bool tape_reopen(tape_t *t)
{
    // (a close that fails keeps the file locked: it has to be tried again, or it cannot be opened any more)
    const FRESULT fr = f_close(&t->pool);
    return (fr == FR_OK || fr == FR_INVALID_OBJECT) && open_pool(t) == FR_OK;
}

// ---- the lists

static uint32_t list_end(const tape_list_t *l)
{
    uint32_t end = 0;
    for (int i = 0; i < l->n; i++)
        if (l->clip[i].from + l->clip[i].len > end) end = l->clip[i].from + l->clip[i].len;
    return end;
}

static bool before(const tape_clip_t *a, const tape_clip_t *b)
{
    return a->track != b->track ? a->track < b->track : a->at < b->at;
}

static void insert(tape_list_t *l, tape_clip_t c)
{
    int i = l->n++;
    for (; i > 0 && before(&c, &l->clip[i - 1]); i--) l->clip[i] = l->clip[i - 1];
    l->clip[i] = c;
}

// to: from without what track has in [at, end); a clip across it is cut in two
static void cut_out(tape_list_t *to, const tape_list_t *from, int track, uint32_t at, uint32_t end)
{
    to->n = 0;
    for (int i = 0; i < from->n; i++)
    {
        const tape_clip_t c = from->clip[i];
        const uint32_t c_end = c.at + c.len;
        if (c.track != track || c_end <= at || c.at >= end)
        {
            to->clip[to->n++] = c;
            continue;
        }
        if (c.at < at)
        {
            to->clip[to->n] = c;
            to->clip[to->n++].len = at - c.at;
        }
        if (c_end > end)
            to->clip[to->n++] = (tape_clip_t){.at = end, .from = c.from + (end - c.at), .len = c_end - end, .track = c.track};
    }
}

const tape_clip_t *tape_clip_at(const tape_t *t, int track, uint32_t at)
{
    const tape_list_t *l = &t->list[t->now];
    for (int i = 0; i < l->n; i++)
        if (l->clip[i].track == track && l->clip[i].at <= at && at - l->clip[i].at < l->clip[i].len) return &l->clip[i];
    return NULL;
}

uint32_t tape_find(const tape_t *t, int track, uint32_t at, uint32_t max, uint32_t *from)
{
    *from = TAPE_SILENCE;
    if (at >= TAPE_LEN) return 0;
    uint32_t len = TAPE_LEN - at;
    const tape_list_t *l = &t->list[t->now];
    for (int i = 0; i < l->n; i++)
    {
        const tape_clip_t *c = &l->clip[i];
        if (c->track != track || c->at + c->len <= at) continue;
        if (c->at > at) len = c->at - at;       // silence up to it
        else
        {
            *from = c->from + (at - c->at);
            len = c->at + c->len - at;
        }
        break;
    }
    return len < max ? len : max;
}

// ---- TAPE.JSN

tape_err_t tape_save(tape_t *t)
{
    const tape_list_t *l = &t->list[t->now];
    const size_t size = 256 + TAPE_TRACKS * 80 + l->n * 40;
    char *s = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!s) return TAPE_NOT_SAVED;
    size_t n = snprintf(s, size, "{\"version\":1,\"rate\":%d,\"bpm\":%.2f,\"loop\":%s,\"loop_in\":%u,\"loop_out\":%u,\n\"tracks\":[",
                        TAPE_RATE, t->bpm, t->loop ? "true" : "false", (unsigned)t->loop_in, (unsigned)t->loop_out);
    for (int k = 0; k < TAPE_TRACKS; k++)
    {
        n += snprintf(s + n, size - n, "%s\n{\"level\":%.4f,\"pan\":%.4f,\"mute\":%s,\"clips\":[", k ? "," : "",
                      t->track[k].level, t->track[k].pan, t->track[k].mute ? "true" : "false");
        bool first = true;
        for (int i = 0; i < l->n; i++)
        {
            const tape_clip_t *c = &l->clip[i];
            if (c->track != k) continue;
            n += snprintf(s + n, size - n, "%s[%u,%u,%u]", first ? "" : ",", (unsigned)c->at, (unsigned)c->from, (unsigned)c->len);
            first = false;
        }
        n += snprintf(s + n, size - n, "]}");
    }
    n += snprintf(s + n, size - n, "]}\n");
    const bool ok = n < size && writeJSONFile(VFS_PATH(t->name, "TAPE.JSN"), s);
    heap_caps_free(s);
    // (not saved: the card can have either list, the old one or, with only the last rename missing, this one)
    const uint32_t end = list_end(l);
    if (ok || end > t->saved_end) t->saved_end = end;
    return ok ? TAPE_OK : TAPE_NOT_SAVED;
}

static float number(const cJSON *o, const char *key, float def, float min, float max)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v) || !(v->valuedouble >= min && v->valuedouble <= max)) return def;
    return (float)v->valuedouble;
}

static bool sample(const cJSON *v, uint32_t max, uint32_t *out)
{
    if (!cJSON_IsNumber(v) || !(v->valuedouble >= 0 && v->valuedouble <= max)) return false;
    *out = (uint32_t)v->valuedouble;
    return true;
}

static bool load(tape_t *t)
{
    recoverJSONFile(VFS_PATH(t->name, "TAPE.JSN"));
    cJSON *j = readJSONFileAsCJSON(VFS_PATH(t->name, "TAPE.JSN"));
    const cJSON *tracks = cJSON_GetObjectItemCaseSensitive(j, "tracks"), *tr, *c;
    if (!cJSON_IsArray(tracks))
    {
        cJSON_Delete(j);
        return false;
    }
    t->bpm = number(j, "bpm", t->bpm, 1.0f, 999.0f);
    uint32_t in, out;
    if (sample(cJSON_GetObjectItemCaseSensitive(j, "loop_in"), TAPE_LEN, &in) &&
        sample(cJSON_GetObjectItemCaseSensitive(j, "loop_out"), TAPE_LEN, &out) && in < out)
    {
        t->loop_in = in;
        t->loop_out = out;
        t->loop = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "loop"));
    }
    tape_list_t *l = &t->list[0];
    int k = 0;
    cJSON_ArrayForEach(tr, tracks)
    {
        if (k >= TAPE_TRACKS) break;
        t->track[k].level = number(tr, "level", 1.0f, 0.0f, 1.0f);
        t->track[k].pan = number(tr, "pan", 0.0f, -1.0f, 1.0f);
        t->track[k].mute = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(tr, "mute"));
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(tr, "clips"))
        {
            tape_clip_t n = {.track = k};
            const cJSON *a = cJSON_IsArray(c) ? c->child : NULL, *b = a ? a->next : NULL, *d = b ? b->next : NULL;
            bool ok = l->n < TAPE_CLIPS && sample(a, TAPE_LEN, &n.at) && sample(b, t->pool_len, &n.from) &&
                      sample(d, TAPE_LEN, &n.len) && n.len > 0 && n.at + n.len <= TAPE_LEN && n.from + n.len <= t->pool_len;
            for (int i = 0; ok && i < l->n; i++)
                if (l->clip[i].track == k && l->clip[i].at < n.at + n.len && n.at < l->clip[i].at + l->clip[i].len) ok = false;
            if (ok) insert(l, n);
            else t->dropped++;
        }
        k++;
    }
    cJSON_Delete(j);
    if (t->dropped) ESP_LOGW(TAG, "%s: %d clips left out, not in the tape or its pool", t->name, t->dropped);
    t->saved_end = list_end(l);
    return true;
}

// ---- making and opening

tape_err_t tape_open(tape_t **out, const char *name)
{
    *out = NULL;
    if (!name_ok(name)) return TAPE_NAME;
    tape_t *t = new_tape(name);
    if (!t) return TAPE_MEMORY;
    const FRESULT fr = open_pool(t);
    if (fr != FR_OK)
    {
        free_tape(t);
        return fr == FR_NO_FILE || fr == FR_NO_PATH ? TAPE_NONE : TAPE_CARD;
    }
    if (!load(t))
    {
        ESP_LOGE(TAG, "%s: TAPE.JSN cannot be read", name);
        tape_close(t);
        return TAPE_DAMAGED;
    }
    *out = t;
    return TAPE_OK;
}

// The pool as POOL.NEW: it gets its name last, so one without it is a tape that was never finished
static tape_err_t make_pool(FIL *f, const char *path)
{
    FRESULT fr = f_open(f, path, FA_CREATE_ALWAYS | FA_WRITE);
    // (no room for its entry, or for the folder)
    if (fr != FR_OK) return fr == FR_DENIED || fr == FR_NO_PATH ? TAPE_NO_ROOM : TAPE_CARD;
    tape_err_t err = TAPE_NO_ROOM;
    for (int s = TAPE_POOL_MAX_S; err == TAPE_NO_ROOM && s >= TAPE_POOL_MIN_S; s -= TAPE_POOL_MIN_S)
    {
        const FSIZE_t bytes = ((FSIZE_t)s * TAPE_RATE + TAPE_ALIGN - 1) / TAPE_ALIGN * TAPE_ALIGN * 2;
        // (its search misses a piece that lies across where it starts, which is where the card was last
        // written: from the beginning then)
        f->obj.fs->last_clst = 0xFFFFFFFF;
        fr = f_expand(f, bytes, 1);
        if (fr == FR_DENIED) continue;      // not in one piece
        FATFS *fs;
        DWORD left = 0;
        if (fr == FR_OK) fr = f_getfree("", &left, &fs);
        if (fr != FR_OK) err = TAPE_CARD;
        else if ((uint64_t)left * fs->csize * 512 >= KEEP_FREE) err = TAPE_OK;
        else if (f_lseek(f, 0) != FR_OK || f_truncate(f) != FR_OK) err = TAPE_CARD;
    }
    if (f_close(f) != FR_OK && err == TAPE_OK) err = TAPE_CARD;
    return err;
}

tape_err_t tape_make(tape_t **out, const char *name)
{
    *out = NULL;
    if (!name_ok(name)) return TAPE_NAME;
    if (exists(PATH(name, "POOL.RAW"))) return TAPE_EXISTS;
    tape_t *t = new_tape(name);
    if (!t) return TAPE_MEMORY;
    f_mkdir(DIR_ALL);
    f_mkdir(PATH(name, ""));
    tape_err_t err = make_pool(&t->pool, PATH(name, "POOL.NEW"));
    if (err == TAPE_OK && tape_save(t) != TAPE_OK) err = TAPE_CARD;
    if (err == TAPE_OK && f_rename(PATH(name, "POOL.NEW"), PATH(name, "POOL.RAW")) != FR_OK) err = TAPE_CARD;
    if (err != TAPE_OK)
    {
        f_unlink(PATH(name, "POOL.NEW"));
        f_unlink(PATH(name, "TAPE.JSN"));
        f_unlink(PATH(name, ""));       // (if it is empty)
        free_tape(t);
        return err;
    }
    if (open_pool(t) != FR_OK)
    {
        free_tape(t);
        return TAPE_CARD;
    }
    ESP_LOGI(TAG, "%s made, room for %u s", name, (unsigned)(t->pool_len / TAPE_RATE));
    *out = t;
    return TAPE_OK;
}

// ---- takes

tape_err_t tape_take_room(const tape_t *t, uint32_t *from, uint32_t *max)
{
    if (t->list[t->now].n + 2 > TAPE_CLIPS) return TAPE_TOO_MANY;       // (a clip cut in two, and the new one)
    uint32_t end = t->saved_end;
    for (int i = 0; i <= t->now; i++)
    {
        const uint32_t e = list_end(&t->list[i]);
        if (e > end) end = e;
    }
    end = (end + TAPE_ALIGN - 1) / TAPE_ALIGN * TAPE_ALIGN;
    if (end >= t->pool_len) return TAPE_POOL_FULL;
    *from = end;
    *max = t->pool_len - end < TAPE_LEN ? t->pool_len - end : TAPE_LEN;
    return TAPE_OK;
}

tape_err_t tape_take_begin(tape_t *t, uint32_t *from, uint32_t *max)
{
    const tape_err_t err = tape_take_room(t, from, max);
    if (err == TAPE_OK) t->last = t->now;
    return err;
}

tape_err_t tape_take_end(tape_t *t, int track, uint32_t at, uint32_t from, uint32_t len)
{
    if (track < 0 || track >= TAPE_TRACKS || at >= TAPE_LEN || from >= t->pool_len) return TAPE_NOTHING;
    if (len > TAPE_LEN - at) len = TAPE_LEN - at;
    if (len > t->pool_len - from) len = t->pool_len - from;
    if (len == 0) return TAPE_NOTHING;
    if (t->list[t->now].n + 2 > TAPE_CLIPS) return TAPE_TOO_MANY;
    if (t->now == TAPE_UNDO)        // the oldest step goes
    {
        memmove(&t->list[0], &t->list[1], TAPE_UNDO * sizeof(t->list[0]));
        t->now--;
    }
    cut_out(&t->list[t->now + 1], &t->list[t->now], track, at, at + len);
    insert(&t->list[t->now + 1], (tape_clip_t){.at = at, .from = from, .len = len, .track = track});
    t->last = ++t->now;
    return tape_save(t);
}

tape_err_t tape_undo(tape_t *t)
{
    if (t->now == 0) return TAPE_NOTHING;
    t->now--;
    return tape_save(t);
}

tape_err_t tape_redo(tape_t *t)
{
    if (t->now == t->last) return TAPE_NOTHING;
    t->now++;
    return tape_save(t);
}
