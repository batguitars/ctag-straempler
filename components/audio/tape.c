#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fileio.h"
#include "close_file.h"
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
    t->list = heap_caps_calloc(TAPE_UNDO + 2, sizeof(*t->list), MALLOC_CAP_SPIRAM);
    if (!t->list)
    {
        heap_caps_free(t);
        return NULL;
    }
    t->held = &t->list[TAPE_UNDO + 1];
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
    close_file(&t->pool);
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

tape_err_t tape_delete(const char *name)
{
    if (!name_ok(name)) return TAPE_NAME;
    // (TAPE.JSN first: what is left of a tape half deleted is none)
    static const char *const files[] = {"TAPE.JSN", "TAPE.JSN.NEW", "POOL.NEW", "POOL.RAW"};
    tape_err_t err = TAPE_OK;
    for (int i = 0; i < 4; i++)
    {
        const FRESULT fr = f_unlink(PATH(name, files[i]));
        if (fr != FR_OK && fr != FR_NO_FILE && fr != FR_NO_PATH) err = TAPE_CARD;
    }
    char folder[64];
    snprintf(folder, sizeof(folder), DIR_ALL "/%s", name);
    if (err == TAPE_OK && f_unlink(folder) != FR_OK) err = TAPE_CARD;
    return err;
}

tape_err_t tape_rename(tape_t *t, const char *name)
{
    char from[80], to[80];
    if (!name_ok(name)) return TAPE_NAME;
    if (!strcmp(name, t->name)) return TAPE_OK;
    snprintf(from, sizeof(from), DIR_ALL "/%s", t->name);
    snprintf(to, sizeof(to), DIR_ALL "/%s", name);
    if (strcasecmp(name, t->name) && exists(to)) return TAPE_EXISTS;    // (the card does not tell A from a)
    // (the pool stays open: only its folder's entry in /TAPE changes)
    if (f_rename(from, to) != FR_OK) return TAPE_CARD;
    strcpy(t->name, name);
    return TAPE_OK;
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

// to: from without what the tracks (a bit each) have in [at, end); a clip across it is cut in two: one more a track
static void cut_out(tape_list_t *to, const tape_list_t *from, unsigned tracks, uint32_t at, uint32_t end)
{
    to->n = 0;
    to->mixed = 0;
    for (int i = 0; i < from->n; i++)
    {
        const tape_clip_t c = from->clip[i];
        const uint32_t c_end = c.at + c.len;
        if (!(tracks >> c.track & 1) || c_end <= at || c.at >= end)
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
    const size_t size = 256 + TAPE_TRACKS * 190 + l->n * 40;
    char *s = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!s) return TAPE_NOT_SAVED;
    size_t n = snprintf(s, size, "{\"version\":1,\"rate\":%d,\"stereo\":%d,\"bpm\":%.2f,\"loop\":%s,\"loop_in\":%u,\"loop_out\":%u,\n\"tracks\":[",
                        TAPE_RATE, t->stereo, t->bpm, t->loop ? "true" : "false", (unsigned)t->loop_in, (unsigned)t->loop_out);
    for (int k = 0; k < TAPE_TRACKS; k++)
    {
        n += snprintf(s + n, size - n, "%s\n{\"level\":%.4f,\"pan\":%.4f,\"mute\":%s,\"delay_send\":%.4f,\"reverb_send\":%.4f,\"chorus_send\":%.4f,\"clips\":[", k ? "," : "",
                      t->track[k].level, t->track[k].pan, t->track[k].mute ? "true" : "false", t->track[k].send[TAPE_SEND_DELAY], t->track[k].send[TAPE_SEND_REVERB], t->track[k].send[TAPE_SEND_CHORUS]);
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
    t->saved = ok;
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
    t->stereo = (uint8_t)number(j, "stereo", 0.0f, 0.0f, 3.0f);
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
        t->track[k].send[TAPE_SEND_DELAY] = number(tr, "delay_send", 0.0f, 0.0f, 1.0f);
        t->track[k].send[TAPE_SEND_REVERB] = number(tr, "reverb_send", 0.0f, 0.0f, 1.0f);
        t->track[k].send[TAPE_SEND_CHORUS] = number(tr, "chorus_send", 0.0f, 0.0f, 1.0f);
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
    t->saved = true;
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
    if (close_file(f) != FR_OK && err == TAPE_OK) err = TAPE_CARD;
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

// ---- a copy

tape_err_t tape_copy(tape_t *t, const char *name, int16_t *buf, bool (*goes)(int percent))
{
    tape_t *c;
    if (!goes(0)) return TAPE_NOTHING;
    tape_err_t err = tape_make(&c, name);
    if (err != TAPE_OK) return err;
    // the parts of the pool that are played, in pieces of TAPE_ALIGN: where each goes, + 1
    const tape_list_t *l = &t->list[t->now];
    const uint32_t n = t->pool_len / TAPE_ALIGN;
    uint32_t *to = heap_caps_calloc(n + 1, sizeof(*to), MALLOC_CAP_SPIRAM), all = 0;
    if (!to) err = TAPE_MEMORY;
    for (int i = 0; to && i < l->n; i++)
        for (uint32_t x = l->clip[i].from / TAPE_ALIGN; x < n && x * TAPE_ALIGN < l->clip[i].from + l->clip[i].len; x++) to[x] = 1;
    for (uint32_t x = 0; to && x < n; x++) if (to[x]) to[x] = ++all;
    if (err == TAPE_OK && all > c->pool_len / TAPE_ALIGN) err = TAPE_NO_ROOM;
    for (uint32_t x = 0, done = 0; err == TAPE_OK && x < n; x++)
    {
        if (!to[x]) continue;
        const UINT size = TAPE_ALIGN * 2;
        err = TAPE_CARD;
        for (int tries = 0; tries < 3 && err != TAPE_OK; tries++)
        {
            UINT br = 0, bw = 0;
            if (tries && (!tape_reopen(t) || !tape_reopen(c))) continue;
            if (f_lseek(&t->pool, (FSIZE_t)x * size) == FR_OK && f_read(&t->pool, buf, size, &br) == FR_OK && br == size &&
                f_lseek(&c->pool, (FSIZE_t)(to[x] - 1) * size) == FR_OK && f_write(&c->pool, buf, size, &bw) == FR_OK && bw == size) err = TAPE_OK;
        }
        if (err == TAPE_OK && !goes((int)((uint64_t)++done * 100 / all))) err = TAPE_NOTHING;
    }
    if (err == TAPE_OK)
    {
        c->list[0] = *l;
        c->list[0].mixed = 0;
        for (int i = 0; i < l->n; i++) c->list[0].clip[i].from = (to[l->clip[i].from / TAPE_ALIGN] - 1) * TAPE_ALIGN + l->clip[i].from % TAPE_ALIGN;
        memcpy(c->track, t->track, sizeof(c->track));
        c->stereo = t->stereo;
        c->bpm = t->bpm;
        c->loop = t->loop;
        c->loop_in = t->loop_in;
        c->loop_out = t->loop_out;
        if (f_sync(&c->pool) != FR_OK || tape_save(c) != TAPE_OK) err = TAPE_CARD;
    }
    heap_caps_free(to);
    tape_close(c);
    if (err != TAPE_OK) tape_delete(name);
    return err;
}

// ---- takes

// the lists that play something of the pool: those up to now, and what is held
static const tape_list_t *in_use(const tape_t *t, int i) { return i <= t->now ? &t->list[i] : t->held; }

// the longest part of the pool that none of them plays, in one piece. What the card's TAPE.JSN plays must be one of them
static bool longest_gap(const tape_t *t, uint32_t *from, uint32_t *len)
{
    const uint32_t n = t->pool_len / TAPE_ALIGN;
    uint8_t *used = heap_caps_calloc(1, n + 1, MALLOC_CAP_SPIRAM);
    if (!used) return false;
    for (int i = 0; i <= t->now + 1; i++)
        for (int k = 0; k < in_use(t, i)->n; k++)
        {
            const tape_clip_t *c = &in_use(t, i)->clip[k];
            const uint32_t a = c->from / TAPE_ALIGN, b = (c->from + c->len + TAPE_ALIGN - 1) / TAPE_ALIGN;
            if (a < n) memset(used + a, 1, (b < n ? b : n) - a);
        }
    used[n] = 1;
    *len = 0;
    for (uint32_t x = 0, start = 0; x <= n; x++)
    {
        if (!used[x]) continue;
        if ((x - start) * TAPE_ALIGN > *len) *from = start * TAPE_ALIGN, *len = (x - start) * TAPE_ALIGN;
        start = x + 1;
    }
    heap_caps_free(used);
    return *len > 0;
}

tape_err_t tape_take_room(const tape_t *t, uint32_t *from, uint32_t *max)
{
    if (t->list[t->now].n + 2 > TAPE_CLIPS) return TAPE_TOO_MANY;       // (a clip cut in two, and the new one)
    uint32_t end = t->saved_end;
    for (int i = 0; i <= t->now + 1; i++)
    {
        const uint32_t e = list_end(in_use(t, i));
        if (e > end) end = e;
    }
    end = (end + TAPE_ALIGN - 1) / TAPE_ALIGN * TAPE_ALIGN;
    uint32_t gap, len;                  // (what no undo step plays any more is recorded over when that is longer)
    if (t->saved && longest_gap(t, &gap, &len) && (end >= t->pool_len || len > t->pool_len - end))
    {
        *from = gap;
        *max = len;
        return TAPE_OK;
    }
    if (end >= t->pool_len) return TAPE_POOL_FULL;
    *from = end;
    *max = t->pool_len - end;
    return TAPE_OK;
}

tape_err_t tape_take_begin(tape_t *t, uint32_t *from, uint32_t *max)
{
    const tape_err_t err = tape_take_room(t, from, max);
    if (err == TAPE_OK) t->last = t->now;
    return err;
}

// the list has: on the card now, or when tape_save is called
static tape_err_t changed(tape_t *t)
{
    if (!t->later) return tape_save(t);
    t->saved = false;
    return TAPE_OK;
}

// The next step's list, to be filled from the one that plays (list[now]); then step
static tape_list_t *next_list(tape_t *t)
{
    if (t->now == TAPE_UNDO)        // the oldest step goes
    {
        memmove(&t->list[0], &t->list[1], TAPE_UNDO * sizeof(t->list[0]));
        t->now--;
    }
    return &t->list[t->now + 1];
}
static tape_err_t step(tape_t *t)
{
    t->last = ++t->now;
    return changed(t);
}

// (the sends are not a step's)
static void set_mixer(tape_track_t *m, const tape_track_t *to)
{
    m->level = to->level;
    m->pan = to->pan;
    m->mute = to->mute;
}

// right: where the next track's is, or TAPE_SILENCE: this track alone
static tape_err_t put(tape_t *t, int track, unsigned tracks, uint32_t at, uint32_t from, uint32_t right, uint32_t len, const tape_track_t *mixer)
{
    const bool pair = right != TAPE_SILENCE;
    if (track < 0 || track + pair >= TAPE_TRACKS || at >= TAPE_LEN || from >= t->pool_len || (pair && right >= t->pool_len)) return TAPE_NOTHING;
    if (len > TAPE_LEN - at) len = TAPE_LEN - at;
    if (len > t->pool_len - from) len = t->pool_len - from;
    if (pair && len > t->pool_len - right) len = t->pool_len - right;
    if (len == 0) return TAPE_NOTHING;
    tracks |= (pair ? 3u : 1u) << track;
    if (t->list[t->now].n + 1 + pair + __builtin_popcount(tracks) > TAPE_CLIPS) return TAPE_TOO_MANY;
    tape_list_t *l = next_list(t);
    cut_out(l, &t->list[t->now], tracks, at, at + len);
    insert(l, (tape_clip_t){.at = at, .from = from, .len = len, .track = track});
    if (pair) insert(l, (tape_clip_t){.at = at, .from = right, .len = len, .track = track + 1});
    if (mixer)
    {
        l->mixed = track + 1;
        l->was = t->track[track];
        l->is = *mixer;
        set_mixer(&t->track[track], mixer);
    }
    return step(t);
}

tape_err_t tape_bounce(tape_t *t, int track, unsigned tracks, uint32_t at, uint32_t from, uint32_t len, const tape_track_t *mixer)
{
    return put(t, track, tracks, at, from, TAPE_SILENCE, len, mixer);
}

tape_err_t tape_take_end(tape_t *t, int track, uint32_t at, uint32_t from, uint32_t len)
{
    return put(t, track, 0, at, from, TAPE_SILENCE, len, NULL);
}

tape_err_t tape_put_pair(tape_t *t, int track, unsigned tracks, uint32_t at, uint32_t from, uint32_t right, uint32_t len, const tape_track_t *mixer)
{
    return track & 1 ? TAPE_NOTHING : put(t, track, tracks, at, from, right, len, mixer);
}

// ---- edits

// the tracks that `track` means, a bit each; 0: none there are
static unsigned mask(int track)
{
    if (track == TAPE_ALL) return (1u << TAPE_TRACKS) - 1;
    if (track >= 0 && track < TAPE_TRACKS) return 1u << track;
    const int k = track - TAPE_PAIR;
    return k >= 0 && k + 1 < TAPE_TRACKS && !(k & 1) ? 3u << k : 0;
}

static bool has(const tape_list_t *l, unsigned tracks, uint32_t at, uint32_t end)
{
    for (int i = 0; i < l->n; i++)
        if ((tracks >> l->clip[i].track & 1) && l->clip[i].at < end && l->clip[i].at + l->clip[i].len > at) return true;
    return false;
}

tape_err_t tape_lift(tape_t *t, int track, uint32_t at, uint32_t end, bool cut)
{
    const unsigned tracks = mask(track);
    const tape_list_t *l = &t->list[t->now];
    if (end > TAPE_LEN) end = TAPE_LEN;
    if (at >= end || !has(l, tracks, at, end)) return TAPE_NOTHING;
    if (cut && l->n + __builtin_popcount(tracks) > TAPE_CLIPS) return TAPE_TOO_MANY;
    t->held->n = 0;
    for (int i = 0; i < l->n; i++)
    {
        tape_clip_t c = l->clip[i];
        uint32_t c_end = c.at + c.len;
        if (!(tracks >> c.track & 1) || c.at >= end || c_end <= at) continue;
        if (c_end > end) c_end = end;
        if (c.at < at) c.from += at - c.at, c.at = at;
        c.len = c_end - c.at;
        c.at -= at;
        if (track != TAPE_ALL) c.track -= track % TAPE_PAIR;
        t->held->clip[t->held->n++] = c;
    }
    t->held_len = end - at;
    t->held_all = track == TAPE_ALL;
    t->held_pair = track >= TAPE_PAIR;
    if (!cut) return TAPE_OK;
    tape_list_t *to = next_list(t);
    cut_out(to, &t->list[t->now], tracks, at, end);
    return step(t);
}

tape_err_t tape_drop(tape_t *t, int track, uint32_t at)
{
    const bool pair = !t->held_all && track >= TAPE_PAIR, twice = pair && !t->held_pair;
    if (t->held_len == 0 || at >= TAPE_LEN || (!t->held_all && (track < 0 || mask(track) == 0 || (t->held_pair && !pair)))) return TAPE_NOTHING;
    const uint32_t end = t->held_len < TAPE_LEN - at ? at + t->held_len : TAPE_LEN;
    unsigned tracks = t->held_all ? 0 : mask(track);
    for (int i = 0; t->held_all && i < t->held->n; i++) tracks |= 1u << t->held->clip[i].track;
    if (t->list[t->now].n + __builtin_popcount(tracks) + (t->held->n << twice) > TAPE_CLIPS) return TAPE_TOO_MANY;
    tape_list_t *l = next_list(t);
    cut_out(l, &t->list[t->now], tracks, at, end);
    for (int i = 0; i < t->held->n; i++)
    {
        tape_clip_t c = t->held->clip[i];
        c.at += at;
        if (c.at >= end) continue;
        if (c.len > end - c.at) c.len = end - c.at;
        if (!t->held_all) c.track += track % TAPE_PAIR;
        insert(l, c);
        if (!twice) continue;
        c.track++;
        insert(l, c);
    }
    return step(t);
}

tape_err_t tape_split(tape_t *t, int track, uint32_t at)
{
    const unsigned tracks = track == TAPE_ALL ? 0 : mask(track);
    tape_clip_t part[2];
    int n = 0;
    for (int k = 0; k < TAPE_TRACKS; k++)
    {
        const tape_clip_t *there = tracks >> k & 1 ? tape_clip_at(t, k, at) : NULL;
        if (there && there->at != at) part[n++] = *there;
    }
    if (n == 0) return TAPE_NOTHING;
    if (t->list[t->now].n + n > TAPE_CLIPS) return TAPE_TOO_MANY;
    tape_list_t *l = next_list(t);
    *l = t->list[t->now];
    l->mixed = 0;
    for (int i = 0; i < n; i++)
    {
        tape_clip_t c = part[i];
        for (int j = 0; j < l->n; j++) if (l->clip[j].track == c.track && l->clip[j].at == c.at) l->clip[j].len = at - c.at;
        c.from += at - c.at;
        c.len -= at - c.at;
        c.at = at;
        insert(l, c);
    }
    return step(t);
}

// a step's mixer, there and back. (Turned since: it stays)
static bool same_mixer(const tape_track_t *a, const tape_track_t *b) { return a->level == b->level && a->pan == b->pan && a->mute == b->mute; }
static void mixer_step(tape_t *t, const tape_list_t *l, bool back)
{
    if (!l->mixed) return;
    tape_track_t *m = &t->track[l->mixed - 1];
    if (same_mixer(m, back ? &l->is : &l->was)) set_mixer(m, back ? &l->was : &l->is);
}

tape_err_t tape_undo(tape_t *t)
{
    if (t->now == 0) return TAPE_NOTHING;
    mixer_step(t, &t->list[t->now], true);
    t->now--;
    return changed(t);
}

tape_err_t tape_redo(tape_t *t)
{
    if (t->now == t->last) return TAPE_NOTHING;
    t->now++;
    mixer_step(t, &t->list[t->now], false);
    return changed(t);
}
