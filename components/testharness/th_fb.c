/*
 * Test harness: "shot" sends the display's contents (the copy in components/display, which
 * holds what the menus drew, also while the screensaver shows) over the console,
 * run-length encoded and in base64:
 *
 *   TH> shot W H
 *   TH> shotdata <base64>          (repeated)
 *   TH> shotend <bytes> <crc32>
 *
 * The data are records of 4 bytes, row by row from the top left: run length (1-255),
 * then the colour (r, g, b as the TFT library's color_t).
 */
#include <stdio.h>
#include <string.h>
#include "display.h"
#include "testharness.h"

/* ------------------------------------------------------------------ shot */

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
    }
    return ~crc;
}

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* collects RLE records and sends them as base64 lines of 192 characters (144 bytes) */
typedef struct {
    uint8_t buf[144];
    size_t n, total;
    uint32_t crc;
} shot_out_t;

static void out_flush(shot_out_t *o)
{
    if (o->n == 0) return;
    char line[200];
    size_t j = 0;
    for (size_t i = 0; i < o->n; i += 3) {
        uint32_t v = (uint32_t)o->buf[i] << 16;
        if (i + 1 < o->n) v |= (uint32_t)o->buf[i + 1] << 8;
        if (i + 2 < o->n) v |= o->buf[i + 2];
        line[j++] = b64[(v >> 18) & 63];
        line[j++] = b64[(v >> 12) & 63];
        line[j++] = i + 1 < o->n ? b64[(v >> 6) & 63] : '=';
        line[j++] = i + 2 < o->n ? b64[v & 63] : '=';
    }
    line[j] = '\0';
    printf("TH> shotdata %s\n", line);
    o->n = 0;
}

static void out_record(shot_out_t *o, uint8_t count, color_t c)
{
    uint8_t rec[4] = { count, c.r, c.g, c.b };
    o->crc = crc32_update(o->crc, rec, 4);
    o->total += 4;
    memcpy(o->buf + o->n, rec, 4);
    o->n += 4;
    if (o->n == sizeof(o->buf)) out_flush(o);
}

void th_fb_shot(void)
{
    int w, h;
    display_fb_size(&w, &h);
    shot_out_t o = { .crc = 0 };
    printf("TH> shot %d %d\n", w, h);
    color_t run = display_fb_get(0, 0);
    int count = 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            color_t c = display_fb_get(x, y);
            if (count > 0 && (count == 255 || memcmp(&c, &run, sizeof(c)) != 0)) {
                out_record(&o, (uint8_t)count, run);
                count = 0;
            }
            if (count == 0) run = c;
            count++;
        }
    }
    if (count > 0) out_record(&o, (uint8_t)count, run);
    out_flush(&o);
    printf("TH> shotend %u %08x\n", (unsigned)o.total, (unsigned)o.crc);
    fflush(stdout);
}
