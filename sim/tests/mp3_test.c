// Decoding MP3 files (components/util/mp3.c, helix) that are tagged, damaged or cut, or while
// the card is full: all of the sound that is there, in time, and no RAW file left when it
// failed. The firmware's source; the card is two buffers. Last, random damage (the address
// sanitizer watches). Arguments: the folder with 578526.MP3 (48 kHz) and 610124.MP3 (44.1 kHz)
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff.h"
#ifndef MP3_C
#define MP3_C "../../components/util/mp3.c"
#endif
#include MP3_C

static unsigned char *in;               // the MP3 file
static size_t in_size, in_pos;
static unsigned char *out;              // the RAW file
static size_t out_size, out_max;        // (out_max: the card is full there)
static size_t read_fails_at;            // 0: never
static int exists, marked, done_events, reads, no_task;
#define OUT_CAP (32u << 20)

FRESULT f_open(FIL *f, const TCHAR *path, BYTE mode)
{
    memset(f, 0, sizeof(*f));
    if (mode & FA_WRITE) { exists = 1; out_size = 0; }
    else { f->obj.objsize = in_size; in_pos = 0; }
    return FR_OK;
}
FRESULT f_close(FIL *f) { (void)f; return FR_OK; }
FRESULT f_unlink(const TCHAR *path) { (void)path; exists = 0; out_size = 0; return FR_OK; }
FRESULT f_lseek(FIL *f, FSIZE_t to) { (void)f; in_pos = to < in_size ? to : in_size; return FR_OK; }
FRESULT f_read(FIL *f, void *b, UINT n, UINT *got)
{
    (void)f;
    *got = 0;
    reads++;
    if (read_fails_at && in_pos + n > read_fails_at) return FR_DISK_ERR;
    if (n > in_size - in_pos) n = in_size - in_pos;
    memcpy(b, in + in_pos, n);
    in_pos += n;
    *got = n;
    return FR_OK;
}
FRESULT f_write(FIL *f, const void *b, UINT n, UINT *put)
{
    (void)f;
    if (n > out_max - out_size) n = out_max - out_size;
    memcpy(out + out_size, b, n);
    out_size += n;
    *put = n;
    return FR_OK;
}
BaseType_t xQueueSendToBack(QueueHandle_t q, const void *item, TickType_t ticks)
{
    (void)q; (void)ticks;
    if (((const ui_ev_ts_t *)item)->event == EV_DECODING_DONE) done_events++;
    return pdTRUE;
}
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                                   UBaseType_t prio, TaskHandle_t *h, BaseType_t core)
{
    if (no_task) return pdFAIL;
    fn(arg);
    return pdPASS;
}
void vTaskDelete(TaskHandle_t t) { (void)t; }
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t) { (void)t; return 0; }
cJSON *readJSONFileAsCJSON(const char *n) { (void)n; return cJSON_CreateObject(); }
bool writeJSONObject(const char *n, const cJSON *j) { (void)n; return marked = cJSON_GetObjectItem(j, "raw_rate") != NULL; }
static int verbose;
void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...)
{
    if (!verbose || level > ESP_LOG_WARN) return;
    va_list a;
    va_start(a, format);
    vprintf(format, a);
    va_end(a);
}

static int failed;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok   " : "FAIL ", what);
    if (!ok) failed++;
}

static int started;
static void decode_it(const unsigned char *mp3, size_t n)
{
    free(in);
    in = malloc(n + 1);
    memcpy(in, mp3, n);
    in_size = n;
    exists = marked = done_events = 0;
    out_size = 0;
    started = decodeMP3File("777");
}

static unsigned char *load(const char *dir, const char *name, size_t *n)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { printf("no %s\n", path); exit(2); }
    unsigned char *b = malloc(1 << 20);
    *n = fread(b, 1, 1 << 20, f);
    fclose(f);
    return b;
}

// the RAW file is ref's, but for at most `frames` stereo frames from `from` on
static int same_but(const unsigned char *ref, size_t ref_size, size_t from, size_t frames)
{
    if (out_size != ref_size || memcmp(out, ref, from * 4)) return 0;
    const size_t to = from + frames;
    return to * 4 >= ref_size || memcmp(out + to * 4, ref + to * 4, ref_size - to * 4) == 0;
}

static unsigned char buf[2 << 20];
static size_t tagged(const unsigned char *m, size_t n, unsigned char fill, size_t tag, int footer)
{
    const unsigned char h[10] = {'I', 'D', '3', footer ? 4 : 3, 0, footer ? 0x10 : 0,
                                 tag >> 21 & 127, tag >> 14 & 127, tag >> 7 & 127, tag & 127};
    size_t at = 0;
    memcpy(buf, h, 10); at = 10;
    // (pictures in tags hold bytes that look like a frame's start)
    for (size_t i = 0; i < tag; i++) buf[at++] = fill == 1 ? "\xff\xfb\x90\x64 picture"[i % 12] : fill;
    if (footer) { memcpy(buf + at, h, 10); buf[at] = '3'; buf[at + 2] = 'I'; at += 10; }
    memcpy(buf + at, m, n);
    return at + n;
}

int main(int argc, char **argv)
{
    char msg[240];
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *dir = argc > 1 ? argv[1] : ".";
    const int fuzz = argc > 2 ? atoi(argv[2]) : 400;
    verbose = argc > 3;
    out = malloc(OUT_CAP);
    out_max = OUT_CAP;
    static const char *names[2] = {"610124.MP3", "578526.MP3"};
    for (int k = 0; k < 2; k++) {
        size_t n, ref_size;
        unsigned char *m = load(dir, names[k], &n);
        decode_it(m, n);
        ref_size = out_size;
        unsigned char *ref = malloc(ref_size);
        memcpy(ref, out, ref_size);
        snprintf(msg, sizeof(msg), "%s: decoded, %zu frames, marked", names[k], ref_size / 4);
        check(ref_size > 4 * 5 * 1152 && exists && marked && done_events == 1, msg);

        static const struct { const char *what; size_t tag; unsigned char fill; int footer; } tags[] = {
            {"a tag of 100 bytes", 100, 0, 0}, {"5000 bytes", 5000, 0, 0},
            {"300 KB with a picture", 300000, 1, 0}, {"a footer", 5000, 0, 1}};
        for (int i = 0; i < 4; i++) {
            decode_it(buf, tagged(m, n, tags[i].fill, tags[i].tag, tags[i].footer));
            snprintf(msg, sizeof(msg), "  ID3, %s: the same sound (%zu)", tags[i].what, out_size / 4);
            check(same_but(ref, ref_size, 0, 0) && marked, msg);
        }
        // something before the first frame that is no tag, with false frame starts
        memset(buf, 0xff, 20000);
        memcpy(buf + 20000, m, n);
        decode_it(buf, n + 20000);
        snprintf(msg, sizeof(msg), "  20000 bytes of FF before it: the same sound (%zu)", out_size / 4);
        check(same_but(ref, ref_size, 0, 0), msg);
        // a tag at the end (ID3v1)
        memcpy(buf, m, n);
        memset(buf + n, 0, 128);
        memcpy(buf + n, "TAG", 3);
        decode_it(buf, n + 128);
        check(same_but(ref, ref_size, 0, 0), "  a tag at the end: the same sound");

        // damage: the sound goes on after it. In time while the frames' starts are all there
        // (a lost start is a lost frame, 1152 samples)
        for (int len = 20; len <= 200; len += 180) {
            int whole = 0, tail = 0, tries = 0;
            for (size_t at = n / 4; at < n / 4 + 400; at += 37, tries++) {
                memcpy(buf, m, n);
                memset(buf + at, 0x55, len);
                decode_it(buf, n);
                const size_t lost = ref_size > out_size ? (ref_size - out_size) / 4 : 0;
                if (out_size <= ref_size && lost < 2 * 1152 && marked) whole++;
                if (out_size >= ref_size / 2 && memcmp(out + out_size - 4000, ref + ref_size - 4000, 4000) == 0) tail++;
            }
            snprintf(msg, sizeof(msg), "  %d damaged bytes at %d places: the sound goes on to its end %d times%s",
                     len, tries, whole, k ? "" : ", its last 1000 samples unchanged");
            check(whole == tries && (k || tail == tries), msg);      // (converted: shifted by part of a sample)
        }
        // cut off in the middle of a frame
        decode_it(m, n / 2);
        snprintf(msg, sizeof(msg), "  half the file: its whole frames, unchanged (%zu)", out_size / 4);
        check(out_size > ref_size * 0.3 && out_size < ref_size * 0.55 && exists
              && memcmp(out, ref, out_size - 400) == 0, msg);      // (converted: the end fades out)

        // it failed: no RAW file that looks decoded
        out_max = ref_size / 2;
        decode_it(m, n);
        check(!exists && !marked && done_events == 1, "  the card full half-way: no RAW file, not marked");
        out_max = OUT_CAP;
        read_fails_at = n / 2;
        decode_it(m, n);
        check(!exists && !marked && done_events == 1, "  the card cannot be read half-way: the same");
        read_fails_at = 0;
        memset(buf, 0x55, 9000);
        decode_it(buf, 9000);
        check(!exists && !marked && done_events == 1, "  no MP3 at all: the same");
        decode_it(buf, 0);
        check(!exists && !marked && done_events == 1, "  an empty file: the same");

        // random damage, every other time with free-format frame starts among it
        srand(k + 1);
        reads = 0;
        for (int i = 0; i < fuzz; i++) {
            memcpy(buf, m, n);
            for (int e = 1 + rand() % 40; e > 0; e--) buf[rand() % n] = rand();
            if (i & 1)
                for (size_t j = 0; j + 4 < n; j++)
                    if (buf[j] == 0xff && (buf[j + 1] & 0xe0) == 0xe0 && rand() % 3) buf[j + 2] &= 0x0f;
            decode_it(buf, n);
            if (out_size > ref_size + 2 * 4608 || done_events != 1) { failed++; printf("FAIL  damage %d: %zu frames\n", i, out_size / 4); break; }
        }
        snprintf(msg, sizeof(msg), "  %d times random damage: no fault, never longer than the sound", fuzz);
        check(1, msg);
        free(ref);
        free(m);
    }
    no_task = 1;
    decode_it((const unsigned char *)"x", 1);
    no_task = 0;
    check(!started && done_events == 0, "no memory for the decoder: the caller is told, no event to wait for");
    free(in);
    free(out);
    printf("%d failed\n", failed);
    return failed != 0;
}
