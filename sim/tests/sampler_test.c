// The sampler's reading order (fill_buffer.c) and its envelope (adsr.c), from the firmware's
// sources. The sound is a ramp, frame i holding i, so what was read shows where from.
#include "fill_buffer.h"
#include "adsr.h"
#include <math.h>
#include <stdlib.h>

int32_t *card_data;
uint32_t card_size, card_reads;
static int failed;

#define FRAMES 100000
#define MAX_OUT (1 << 18)
static int32_t out[MAX_OUT];

static void check(int ok, const char *name, const char *what)
{
    printf("%s %s: %s\n", ok ? "ok   " : "FAIL ", name, what);
    if (!ok) failed++;
}

// The frame a voice should play as the i-th, from the definition of the modes: from start
// (forward) or the loop's end (backward), then round and round. first: the lead-in, before
// the loop repeats.
static int expected(int pipo, int fwd, int start, int ls, int le, int i)
{
    const int len = le - ls;
    if (fwd) {
        if (i < le - start) return start + i;
        i -= le - start;
        if (!pipo) return ls + i % len;
        i %= 2 * len;
        return i < len ? le - 1 - i : ls + i - len;
    }
    i %= pipo ? 2 * len : len;
    return i < len ? le - 1 - i : ls + i - len;
}

// a trigger (jump_to_start), then buffers in turn as the reader task fills them
static void run_loop(const char *name, int pipo, int fwd, int start, int ls, int le)
{
    voice_play_mode_t p;
    audio_f_t f;
    static uint8_t mem[2][SD_BUF_SZ];
    audio_b_t first = {.buf = mem[0]}, buf = {.buf = mem[1]};
    SemaphoreHandle_t m = NULL;
    char what[160];
    init_play_mode(&p);
    p.mode = pipo ? PIPO : LOOP;
    p.play_mode = pipo ? fill_buffer_pipo : fill_buffer_loop;
    p.is_playback_direction_forward = p.is_pipo_playback_forward = fwd;
    p.sample_start = start * 4;
    p.loop_start = ls * 4;
    p.loop_end = le * 4;
    memset(&f, 0, sizeof(f));
    f.fsize = card_size;
    refill_first_buf(&p, &first, &f, &m);

    int n = 0, bad = 0, short_bufs = 0;
    card_reads = 0;
    if (jump_to_start(&p, &first, &buf, &f, &m, false)) check(0, name, "the first buffer does not hold the start");
    memcpy(out, mem[0], first.len);
    n = first.len / 4;
    for (int b = 0; b < 60; b++) {
        if (buf.len != SD_BUF_SZ || buf.rpos != 0) short_bufs++;
        memcpy(out + n, mem[1], buf.len);
        n += buf.len / 4;
        p.play_mode(&p, &buf, &f);
    }
    what[0] = 0;
    for (int i = 0; i < n; i++)
        if (out[i] != expected(pipo, fwd, start, ls, le, i) && bad++ == 0)
            snprintf(what, sizeof(what), " (first: frame %d played %d, not %d)", i, (int)out[i], expected(pipo, fwd, start, ls, le, i));
    char msg[256];
    snprintf(msg, sizeof(msg), "%d of %d frames wrong%s, %d buffers not full", bad, n, what, short_bufs);
    check(bad == 0 && short_bufs == 0 && n > 60 * SD_BUF_SZ / 4 - 1, name, msg);
    snprintf(msg, sizeof(msg), "%u card reads for 61 buffers", (unsigned)card_reads);
    check(card_reads <= 61 * 4, name, msg);
}

// Start (or the end) moved: the first trigger after it, before the first buffer is loaded
// again, and the next one, after it: both play from the new start
static void run_moved(int mode, int fwd)
{
    static uint8_t mem[2][SD_BUF_SZ];
    audio_b_t first = {.buf = mem[0]}, buf = {.buf = mem[1]};
    voice_play_mode_t p;
    audio_f_t f;
    SemaphoreHandle_t m = NULL;
    char name[64], msg[160];
    snprintf(name, sizeof(name), "mode %d %s, Start and the end moved", mode, fwd ? "forward" : "backward");
    memset(&f, 0, sizeof(f));
    f.fsize = card_size;
    init_play_mode(&p);
    p.mode = mode;
    p.play_mode = mode == LOOP ? fill_buffer_loop : mode == PIPO ? fill_buffer_pipo : fill_buffer_one_shot;
    p.is_playback_direction_forward = fwd;
    p.loop_end = card_size;
    refill_first_buf(&p, &first, &f, &m);
    p.sample_start = p.loop_start = 40000 * 4;
    p.loop_end = 45000 * 4;
    int at_once[2];
    for (int t = 0; t < 2; t++) {
        p.is_pipo_playback_forward = fwd;
        f.fpos = 77 * 4;            // (wherever it was playing)
        const bool again = jump_to_start(&p, &first, &buf, &f, &m, false);
        at_once[t] = first.len > 0;
        memcpy(out, mem[0], first.len);
        memcpy((uint8_t *)out + first.len, mem[1], buf.len);
        int bad = 0;
        for (int i = 0; i < (int)(first.len + buf.len) / 4; i++)
            if (out[i] != (fwd ? 40000 + i : 44999 - i)) bad++;
        snprintf(msg, sizeof(msg), "trigger %d: %d of %u frames wrong", t + 1, bad, (first.len + buf.len) / 4);
        check(bad == 0 && buf.len > 0 && again == (t == 0), name, msg);
        const uint32_t pos = f.fpos;
        refill_first_buf(&p, &first, &f, &m);
        check(f.fpos == pos, name, "loading the first buffer leaves the play position");
    }
    check(!at_once[0] && at_once[1], name, "the second trigger plays at once");
}

static void run_envelope(float ms)
{
    adsr_t a;
    float g, prev = 0, step = 0;
    char name[32], msg[160];
    const float n = ms * 44.1f;
    snprintf(name, sizeof(name), "envelope %.0f ms", ms);
    init_adsr(&a);
    a.attack_time = a.decay_time = a.release_time = n;
    a.sustain_level = 0.5f;

    int count[3] = {0};
    float steps[3];
    for (int stage = 0; stage < 3; stage++) {       // attack, decay, release
        const int state = stage == 0 ? A : stage == 1 ? D : R;
        if (stage != 1) update_eg_state(&a, stage == 0 ? 1 : 2);
        step = 0;
        while (a.adsr_state == state && count[stage] < 200000) {
            adsr_block(&a, &g, 1);
            if (fabsf(g - prev) > step) step = fabsf(g - prev);
            prev = g;
            count[stage]++;
        }
        steps[stage] = step;
    }
    snprintf(msg, sizeof(msg), "attack %d, decay %d, release %d samples (%.0f each)", count[0], count[1], count[2], n);
    check(fabsf(count[0] - n) <= 2 + n * 0.01f && fabsf(count[1] - n) <= 2 + n * 0.01f && fabsf(count[2] - n) <= 2 + n * 0.01f, name, msg);
    // the table's steepest part is a few times steeper than a straight line
    snprintf(msg, sizeof(msg), "no step: at most %.3f, %.3f, %.3f", steps[0], steps[1], steps[2]);
    check(steps[0] < 8 / n + 0.01f && steps[1] < 8 / n + 0.01f && steps[2] < 8 / n + 0.01f, name, msg);
}

int main(void)
{
    card_size = FRAMES * 4;
    card_data = malloc(card_size);
    for (int i = 0; i < FRAMES; i++) card_data[i] = i;
    static const struct { const char *name; int start, ls, le; } loops[] = {
        {"long", 10000, 10000, 31000},
        {"whole buffers", 10240, 10240, 30720},
        {"with a lead-in", 3000, 10000, 31000},
        {"started inside", 20000, 10000, 31000},
        {"from the sound's first frame", 0, 0, 9000},
        {"to its last", 50000, 70001, FRAMES},
        {"one buffer", 5000, 5000, 5000 + SD_BUF_SZ / 4},
        {"23 ms", 10000, 10000, 11000},
        {"23 ms, a lead-in", 9000, 10000, 11000},
        {"at the start, 5 ms", 0, 0, 220},
        {"100 frames", 700, 700, 800},
        {"3 frames", 700, 700, 703},
        {"1 frame", 700, 700, 701},
    };
    for (size_t i = 0; i < sizeof(loops) / sizeof(loops[0]); i++)
        for (int k = 0; k < 4; k++) {
            char name[80];
            snprintf(name, sizeof(name), "%s %s, %s", k & 2 ? "ping-pong" : "loop", k & 1 ? "backward" : "forward", loops[i].name);
            run_loop(name, k >> 1, !(k & 1), loops[i].start, loops[i].ls, loops[i].le);
        }
    for (int mode = SINGLE; mode <= PIPO; mode++)
        for (int fwd = 0; fwd < 2; fwd++) run_moved(mode, fwd);
    static const float ms[] = {1, 2, 5, 10, 12, 50, 500};
    for (size_t i = 0; i < sizeof(ms) / sizeof(ms[0]); i++) run_envelope(ms[i]);
    free(card_data);
    printf("%d failed\n", failed);
    return failed != 0;
}
