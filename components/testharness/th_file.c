/*
 * Test harness: files on the card, both ways.
 *
 * "get:/PATH" sends a file (path from the card's root):
 *   TH> file <bytes>
 *   TH> filedata <base64>          (repeated, 384 bytes a line)
 *   TH> fileend <bytes> <crc32>
 *
 * "put:/PATH=<bytes>:<crc32>" opens a transfer; th.py follows it with lines of
 * "putdata:<base64>" and ends it with "putend". The file is written as /PATH.part and
 * renamed to /PATH only when its length and CRC are right; otherwise it is deleted and
 * /PATH stays as it was. th.py makes these lines from its own put:/PATH[=LOCAL].
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include "testharness.h"

void releaseAudioFile(const char *file);    /* audio.h */

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
    }
    return ~crc;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_encode(const uint8_t *in, size_t n, char *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = B64[v >> 18 & 63];
        out[o++] = B64[v >> 12 & 63];
        out[o++] = i + 1 < n ? B64[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? B64[v & 63] : '=';
    }
    out[o] = '\0';
    return o;
}

/* decodes into out; the number of bytes, or -1 if it is not base64 */
static int b64_decode(const char *in, uint8_t *out, size_t out_sz)
{
    uint32_t v = 0;
    int bits = 0;
    size_t o = 0;
    for (; *in && *in != '='; in++) {
        const char *p = strchr(B64, *in);
        if (p == NULL || *in == '\0') return -1;
        v = v << 6 | (uint32_t)(p - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o == out_sz) return -1;
            out[o++] = (uint8_t)(v >> bits);
        }
    }
    return (int)o;
}

#define GET_CHUNK 384

void th_file_get(const char *path)
{
    char full[128];
    /* "=LOCAL" is for th.py (the name it saves the file under) */
    snprintf(full, sizeof(full), "/sdcard%.*s", (int)strcspn(path, "="), path);
    FILE *f = fopen(full, "rb");
    if (f == NULL) {
        th_reply("err get: cannot open %s", full);
        return;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t buf[GET_CHUNK];
    char line[GET_CHUNK / 3 * 4 + 1];
    uint32_t crc = 0;
    long total = 0;
    size_t n;
    printf("TH> file %ld\n", size);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        crc = crc32_update(crc, buf, n);
        total += n;
        b64_encode(buf, n, line);
        printf("TH> filedata %s\n", line);
    }
    fclose(f);
    printf("TH> fileend %ld %08x\n", total, (unsigned)crc);
    fflush(stdout);
}

static FILE *put_f;
static char put_path[128], put_part[136];
static long put_want, put_got;
static uint32_t put_crc_want, put_crc;
static int put_bad;

void th_file_put_begin(const char *val)
{
    /* /PATH=<bytes>:<crc32> */
    const char *eq = strrchr(val, '=');
    if (put_f) {
        fclose(put_f);
        remove(put_part);
        put_f = NULL;
    }
    if (val[0] != '/' || eq == NULL || strchr(eq, ':') == NULL || eq - val >= 100) {
        th_reply("err put: expects put:/PATH=<bytes>:<crc32>");
        return;
    }
    snprintf(put_path, sizeof(put_path), "/sdcard%.*s", (int)(eq - val), val);
    snprintf(put_part, sizeof(put_part), "%s.part", put_path);
    put_want = strtol(eq + 1, NULL, 10);
    put_crc_want = (uint32_t)strtoul(strchr(eq, ':') + 1, NULL, 16);
    put_got = 0;
    put_crc = 0;
    put_bad = 0;
    put_f = fopen(put_part, "wb");
    if (put_f == NULL) th_reply("err put: cannot create %s", put_part);
}

void th_file_put_data(const char *b64)
{
    uint8_t buf[512] = {0};
    if (put_f == NULL || put_bad) return;     /* the error was reported once */
    int n = b64_decode(b64, buf, sizeof(buf));
    if (n < 0 || fwrite(buf, 1, n, put_f) != (size_t)n) {
        put_bad = 1;
        th_reply("err put: %s", n < 0 ? "bad data line" : "write failed (card full?)");
        return;
    }
    put_crc = crc32_update(put_crc, buf, n);
    put_got += n;
}

void th_file_put_end(void)
{
    if (put_f == NULL) {
        th_reply("err put: no transfer open");
        return;
    }
    int ok = fclose(put_f) == 0 && !put_bad;
    put_f = NULL;
    if (ok && (put_got != put_want || put_crc != put_crc_want)) {
        th_reply("err put: %ld of %ld bytes, crc %08x (%08x expected)", put_got, put_want, (unsigned)put_crc,
                 (unsigned)put_crc_want);
        ok = 0;
    }
    if (ok) {
        struct stat st;
        releaseAudioFile(put_path + 7);         /* a voice playing it lets go of it */
        if (stat(put_path, &st) == 0) remove(put_path);   /* FatFS does not rename over a file */
        ok = rename(put_part, put_path) == 0;
        if (!ok) th_reply("err put: cannot rename %s to %s", put_part, put_path);
    }
    if (!ok) remove(put_part);
    else th_reply("put %s (%ld bytes)", put_path, put_got);
}
