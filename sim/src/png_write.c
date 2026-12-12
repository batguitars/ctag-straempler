/* Simulator: writes the screen as a PNG (screenshots, scripted tests). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "png_write.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static int chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t hdr[8];
    put32(hdr, len);
    memcpy(hdr + 4, type, 4);
    uint32_t crc = crc32(0, hdr + 4, 4);
    if (len) crc = crc32(crc, data, len);
    uint8_t tail[4];
    put32(tail, crc);
    return fwrite(hdr, 1, 8, f) == 8 && (len == 0 || fwrite(data, 1, len, f) == len) && fwrite(tail, 1, 4, f) == 4;
}

int png_write_rgb(const char *path, const uint8_t *rgb, int w, int h)
{
    size_t raw_len = (size_t)(w * 3 + 1) * h;
    uint8_t *raw = malloc(raw_len);
    uLongf z_len = compressBound(raw_len);
    uint8_t *z = malloc(z_len);
    if (!raw || !z) { free(raw); free(z); return -1; }
    for (int y = 0; y < h; y++) {
        raw[y * (w * 3 + 1)] = 0;   /* filter: none */
        memcpy(raw + y * (w * 3 + 1) + 1, rgb + (size_t)y * w * 3, (size_t)w * 3);
    }
    int rc = -1;
    if (compress2(z, &z_len, raw, raw_len, 6) == Z_OK) {
        FILE *f = fopen(path, "wb");
        if (f) {
            static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
            uint8_t ihdr[13];
            put32(ihdr, (uint32_t)w);
            put32(ihdr + 4, (uint32_t)h);
            ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;   /* 8 bit RGB */
            if (fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) && chunk(f, "IDAT", z, (uint32_t)z_len) &&
                chunk(f, "IEND", NULL, 0))
                rc = 0;
            if (fclose(f) != 0) rc = -1;
        }
    }
    free(raw);
    free(z);
    return rc;
}
