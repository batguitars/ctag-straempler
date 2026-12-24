// The pieces of a voice's buffers in internal RAM (read_stage.h): only the very piece asked for is given, and
// the voice's FIFO (sampler_fifo.c) takes them over its end.
#include <stdio.h>
#include <stdlib.h>
#include "read_stage.h"
#include "sampler_fifo.h"

static int failed;
static void check(int ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    failed += !ok;
}

int main(void)
{
    static uint8_t data[STAGE_N * STAGE_SZ], from[STAGE_SZ];
    static read_stage_t s = {.data = data};
    memset(from, 7, sizeof(from));
    check(!stage_get(&s, 0, 0, 0), "nothing there at first");
    stage_put(&s, 1, 2, 3, from, STAGE_SZ);
    const uint8_t *p = stage_get(&s, 1, 2, 3);
    check(p && !memcmp(p, from, STAGE_SZ), "the piece put there");
    check(!stage_get(&s, 2, 2, 3), "not after a restart");
    check(!stage_get(&s, 1, 3, 3), "not another buffer's");
    check(!stage_get(&s, 1, 2, 3 + STAGE_N), "not another piece in the same place");
    stage_put(&s, 1, 2, 3 + STAGE_N, from, 100);
    check(!stage_get(&s, 1, 2, 3) && stage_get(&s, 1, 2, 3 + STAGE_N), "the later one took its place");

    // the FIFO against a plain count, sizes and places at random
    static int32_t ring[129], in[200];
    fifo_t f;
    fifo_init(&f, ring, 129);
    int32_t put = 0, got = 0;
    int bad = 0;
    srand(1);
    for (int k = 0; k < 20000; k++)
    {
        const int n = rand() % 200, room = f.free_slots;
        for (int i = 0; i < n; i++) in[i] = put + i;
        const int w = fifo_write(&f, in, n);
        bad += w != (n < room ? n : room);
        put += w;
        for (int i = rand() % 130; i > 0; i--)
        {
            int32_t v;
            if (!fifo_pop_element(&f, &v)) { bad += got != put; break; }
            bad += v != got++;
        }
    }
    bad += fifo_write(&f, in, 0) != 0 || fifo_write(&f, in, -1) != 0;
    check(!bad, "the FIFO, 20000 writes and reads");
    printf("%d failed\n", failed);
    return failed != 0;
}
