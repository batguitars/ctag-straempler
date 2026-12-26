// The sampler's reading order (fill_buffer.c) and its envelope (adsr.c), from the firmware's
// sources. The sound is a ramp, frame i holding i, so what was read shows where from.
#include "fill_buffer.h"
#include "read_ahead.h"
#include "adsr.h"
#include "envelope.h"
#include "modulation.h"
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

// the sound's start in the first buffer: one card read of it, and up to most bytes
static uint32_t most = SD_BUF_SZ;
static void load_start(voice_play_mode_t *p, audio_b_t *b, audio_f_t *f, SemaphoreHandle_t *m)
{
    refill_first_buf(p, b, f, m);
    const uint32_t pos = f->fpos;
    int reads = 0;
    while (extend_first_buf(p, b, f, m, most) && reads < 100) reads++;
    if (reads > (int)(most / SD_BUF_SZ) || b->held > FIRST_BUFS * SD_BUF_SZ || f->fpos != pos)
        check(0, "the start", "too many reads, too long, or the play position moved");
}

// a trigger (jump_to_start), then buffers in turn as the reader task fills them
static void run_loop(const char *name, int pipo, int fwd, int start, int ls, int le)
{
    voice_play_mode_t p;
    audio_f_t f;
    static uint8_t mem[2][FIRST_BUFS * SD_BUF_SZ];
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
    p.turn_fade = 0;            // (the order alone; the turns: run_turns)
    memset(&f, 0, sizeof(f));
    f.fsize = card_size;
    load_start(&p, &first, &f, &m);

    int n = 0, bad = 0, short_bufs = 0;
    card_reads = 0;
    if (jump_to_start(&p, &first, &buf, &f, &m, false, most)) check(0, name, "the first buffer does not hold the start");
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
    check(bad == 0 && short_bufs == 0 && n > 60 * (int)SD_BUF_SZ / 4 - 1, name, msg);
    snprintf(msg, sizeof(msg), "%u card reads for 61 buffers", (unsigned)card_reads);
    check(card_reads <= 61 * 4, name, msg);
}

// Start (or the end) moved: the first trigger after it, before the first buffer is loaded
// again, and the next one, after it: both play from the new start
static void run_moved(int mode, int fwd)
{
    static uint8_t mem[2][FIRST_BUFS * SD_BUF_SZ];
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
    p.turn_fade = 0;
    load_start(&p, &first, &f, &m);
    p.sample_start = p.loop_start = 40000 * 4;
    enum { END = 40000 + (FIRST_BUFS + 2) * SD_BUF_SZ / 4 };      // more than the first buffer and one more
    _Static_assert(END < FRAMES, "the sound is too short");
    p.loop_end = END * 4;
    int at_once[2];
    for (int t = 0; t < 2; t++) {
        p.is_pipo_playback_forward = fwd;
        f.fpos = 77 * 4;            // (wherever it was playing)
        const bool again = jump_to_start(&p, &first, &buf, &f, &m, false, most);
        at_once[t] = first.len > 0;
        memcpy(out, mem[0], first.len);
        memcpy((uint8_t *)out + first.len, mem[1], buf.len);
        int bad = 0;
        for (int i = 0; i < (int)(first.len + buf.len) / 4; i++)
            if (out[i] != (fwd ? 40000 + i : END - 1 - i)) bad++;
        snprintf(msg, sizeof(msg), "trigger %d: %d of %u frames wrong", t + 1, bad, (first.len + buf.len) / 4);
        check(bad == 0 && buf.len > 0 && again == (t == 0), name, msg);
        const uint32_t pos = f.fpos;
        load_start(&p, &first, &f, &m);
        check(f.fpos == pos, name, "loading the first buffer leaves the play position");
    }
    check(!at_once[0] && at_once[1], name, "the second trigger plays at once");
}

// Ping-pong's turns in a sine (left; right: another one): no corner, whatever the loop and
// wherever a buffer ends; away from a turn the sound is untouched. fade 0: as it was
static void run_turns(int start, int ls, int le, int fwd, float period)
{
    static uint8_t mem[2][FIRST_BUFS * SD_BUF_SZ];
    static int16_t y[MAX_OUT / 4][2];
    audio_f_t f;
    SemaphoreHandle_t m = NULL;
    int16_t (*card)[2] = (int16_t (*)[2])card_data;
    char name[96], msg[200];
    float worst[2] = {0, 0};
    int turned = 0, touched = 0, loudest = 0;
    snprintf(name, sizeof(name), "turns, loop %d to %d from %d %s, period %.0f", ls, le, start, fwd ? "forward" : "backward", period);
    for (int i = 0; i < FRAMES; i++) {
        card[i][0] = (int16_t)lrintf(9000 * sin(6.283185307179586 * i / period));
        card[i][1] = (int16_t)lrintf(9000 * cos(6.283185307179586 * i / period));
    }
    for (int rounded = 0; rounded < 2; rounded++) {
        audio_b_t first = {.buf = mem[0]}, buf = {.buf = mem[1]};
        voice_play_mode_t p;
        init_play_mode(&p);
        if (!rounded) p.turn_fade = 0;
        p.mode = PIPO;
        p.play_mode = fill_buffer_pipo;
        p.is_playback_direction_forward = p.is_pipo_playback_forward = fwd;
        p.sample_start = start * 4;
        p.loop_start = ls * 4;
        p.loop_end = le * 4;
        memset(&f, 0, sizeof(f));
        f.fsize = card_size;
        load_start(&p, &first, &f, &m);
        jump_to_start(&p, &first, &buf, &f, &m, false, most);
        memcpy(y, mem[0], first.len);
        int n = first.len / 4;
        while (n < 60000) {
            memcpy(y + n, mem[1], buf.len);
            n += buf.len / 4;
            p.play_mode(&p, &buf, &f);
        }
        for (int i = 1; i < n - 1; i++)
            for (int c = 0; c < 2; c++) {
                const float d = fabsf((float)y[i + 1][c] - 2 * y[i][c] + y[i - 1][c]);
                if (d > worst[rounded]) worst[rounded] = d;
            }
        if (!rounded) continue;
        int since = 1 << 20;
        for (int i = 1; i < n; i++) {
            const int e = expected(1, fwd, start, ls, le, i);
            for (int c = 0; c < 2; c++) if (abs(y[i][c]) > loudest) loudest = abs(y[i][c]);
            if (e == expected(1, fwd, start, ls, le, i - 1)) { since = 0; turned++; }     // (the end's frame twice)
            if (since++ >= 128 && (y[i][0] != card[e][0] || y[i][1] != card[e][1])) touched++;
        }
    }
    const float bend = 9000 * powf(6.2831853f / period, 2);     // the sine's own sharpest
    snprintf(msg, sizeof(msg), "%d turns, sharpest bend %.0f (not rounded %.0f, the sine's own %.0f), level %d of 9000, %d frames changed elsewhere",
             turned, worst[1], worst[0], bend, loudest, touched);
    check(turned > 0 && worst[1] < 3 * bend + 7 /* (whole numbers) */ && loudest < 9900 && touched == 0, name, msg);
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

// Slice mode: the first buffer's pointer is on the slice's cache (its start, forwards), while held
// still says what the voice's own buffer has. own: that is the slice's end, backwards
static void run_slice(int fwd, int own)
{
    static uint8_t mem[3][FIRST_BUFS * SD_BUF_SZ];
    audio_b_t first = {.buf = mem[0]}, buf = {.buf = mem[1]};
    voice_play_mode_t p;
    audio_f_t f;
    SemaphoreHandle_t m = NULL;
    char msg[160];
    memset(&f, 0, sizeof(f));
    f.fsize = card_size;
    init_play_mode(&p);
    p.mode = SLICE;
    p.is_playback_direction_forward = fwd;
    p.sample_start = p.loop_start = 20000 * 4;
    p.loop_end = 30000 * 4;
    if (own) load_start(&p, &first, &f, &m);
    memcpy(mem[2], card_data + 20000, SD_BUF_SZ);
    first.buf = mem[2];
    jump_to_start(&p, &first, &buf, &f, &m, true, most);
    memcpy(out, first.buf, first.len);
    memcpy((uint8_t *)out + first.len, mem[1], buf.len);
    const int n = (first.len + buf.len) / 4;
    int bad = 0;
    for (int i = 0; i < n; i++)
        if (out[i] != (fwd ? 20000 + i : 29999 - i)) bad++;
    snprintf(msg, sizeof(msg), "%d of %d frames wrong", bad, n);
    check(bad == 0 && n > 0, fwd ? (own ? "slice forward, own buffer loaded" : "slice forward")
                                 : (own ? "slice backward, own buffer loaded" : "slice backward"), msg);
}

// the menu's settings (modulation.c): a stage already running goes on at its new time
static param_data_t sent;
static int waiting;
int uxQueueMessagesWaitingFromISR(QueueHandle_t q) { (void)q; return waiting; }
int xQueueReceive(QueueHandle_t q, void *item, int ticks)
{
    (void)q; (void)ticks;
    waiting = 0;
    memcpy(item, &sent, sizeof(sent));
    return pdTRUE;
}

static void run_moved_envelope(void)
{
    static voice_t v;
    char msg[160];
    init_adsr(&v.adsr);
    v.adsr.sustain_level = 0.5f;
    int took[3] = {0};
    float step = 0;
    for (int stage = 0; stage < 3; stage++) {
        const int state = stage == 0 ? A : stage == 1 ? D : R;
        v.adsr.attack_time = v.adsr.decay_time = v.adsr.release_time = 10000 * 44.1f;
        if (stage != 1) update_eg_state(&v.adsr, stage == 0 ? 1 : 2);
        else { update_eg_state(&v.adsr, 1); v.adsr.adsr_state = D; calculate_adsr_phase_increment(&v.adsr); }
        float g, prev = 0;
        for (int i = 0; i < 44100; i++) adsr_block(&v.adsr, &prev, 1);      // a second of the ten
        v.adsr.attack_time = v.adsr.decay_time = v.adsr.release_time = 100 * 44.1f;
        calculate_adsr_phase_increment(&v.adsr);
        while (v.adsr.adsr_state == state && took[stage] < 1000000) {
            adsr_block(&v.adsr, &g, 1);
            if (fabsf(g - prev) > step) step = fabsf(g - prev);
            prev = g;
            took[stage]++;
        }
        if (stage == 1) v.adsr.last_val = 0.5f;
    }
    snprintf(msg, sizeof(msg), "from 10 s to 100 ms after 1 s: the rest of the attack %d, decay %d, release %d samples, steps to %.4f",
             took[0], took[1], took[2], step);
    check(took[0] < 4500 && took[1] < 4500 && took[2] < 4500 && took[0] > 3000 && step < 0.01f, "envelope times moved during a stage", msg);
}

// blocks of any length give what sample by sample gives, through all the stages and strikes in any of them
static void run_env_blocks(void)
{
    char msg[160];
    adsr_t a, b;
    float g[64], far = 0;
    long n = 0;
    int ends = 0, states = 0;
    srand(5);
    for (int run = 0; run < 3000; run++) {
        init_adsr(&a);
        a.attack_time = 44.1f * (1 + rand() % (run % 3 ? 20 : 3000));
        a.decay_time = 44.1f * (1 + rand() % (run % 3 ? 20 : 3000));
        a.release_time = 44.1f * (1 + rand() % (run % 3 ? 20 : 3000));
        a.sustain_level = run % 5 ? (rand() % 101) * 0.01f : run % 2;
        b = a;
        for (int k = 0; k < 200; k++) {
            if (k == 0 || rand() % 50 == 0) {
                const int ev = k == 0 || rand() % 2 ? 1 : 2;
                update_eg_state(&a, ev);
                update_eg_state(&b, ev);
            }
            const int len = 1 + rand() % 64;
            adsr_block(&a, g, len);
            for (int i = 0; i < len; i++, n++) {
                float l = 1, r = 1;
                get_next_eg_val(&b, &l, &r);
                if (fabsf(l - g[i]) > far) far = fabsf(l - g[i]);
            }
            if (a.adsr_state != b.adsr_state || fabsf(a.adsr_phase - b.adsr_phase) > 1e-3f) ends++;
            states |= 1 << a.adsr_state;
        }
    }
    snprintf(msg, sizeof(msg), "%ld samples, at most %.9f apart, %d blocks end in another state, states seen %x", n, far, ends, states);
    check(far < 1e-6f && ends == 0 && states == (1 << OFF | 1 << A | 1 << D | 1 << S | 1 << R), "envelopes in blocks as sample by sample", msg);
}

// the times' steps: up and down again, from a time between two of the table, at its ends
static void run_env_steps(void)
{
    char msg[160];
    int ms = 1, back = 1;
    for (int i = 0; i < 300; i++) ms = env_ms_step(ms, 1);
    const int top = ms;
    for (int i = 0; i < 255; i++) ms = env_ms_step(ms, -1);
    for (int i = 0; i < 256; i++) if (env_ms_step(env_ms_step(msLut[i], -1), 1) != msLut[i ? i : 1]) back = 0;
    snprintf(msg, sizeof(msg), "to %d ms and back to %d; from 505 up %d, down %d; five from 1 ms: %d", top, ms, env_ms_step(505, 1), env_ms_step(505, -1), env_ms_step(1, 5));
    check(top == 10000 && ms == 1 && back && env_ms_step(505, 1) > 505 && env_ms_step(505, -1) < 505 && env_ms_step(1, 5) == 6, "the envelopes' times by the encoder", msg);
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
    static const int starts[] = {1, 2, FIRST_BUFS};     // card reads of the sound's start kept
    for (int l = 0; l < 3; l++) {
    most = starts[l] * SD_BUF_SZ;
    printf("-- %d of the start kept\n", starts[l]);
    for (size_t i = 0; i < sizeof(loops) / sizeof(loops[0]); i++)
        for (int k = 0; k < 4; k++) {
            char name[80];
            snprintf(name, sizeof(name), "%s %s, %s", k & 2 ? "ping-pong" : "loop", k & 1 ? "backward" : "forward", loops[i].name);
            run_loop(name, k >> 1, !(k & 1), loops[i].start, loops[i].ls, loops[i].le);
        }
    for (int mode = SINGLE; mode <= PIPO; mode++)
        for (int fwd = 0; fwd < 2; fwd++) run_moved(mode, fwd);
    for (int k = 0; k < 4; k++) run_slice(k >> 1, k & 1);
    }
    for (int l = 0; l < 3; l++) {
    most = starts[l] * SD_BUF_SZ;
    for (int fwd = 0; fwd < 2; fwd++) {
        run_turns(0, 0, 22000, fwd, 100);
        run_turns(3000, 10010, 31000, fwd, 100);
        run_turns(5000, 5000, 5000 + SD_BUF_SZ / 4, fwd, 147);         // each turn between two buffers
        run_turns(5000, 5000, 5001 + SD_BUF_SZ / 4, fwd, 147);         // one frame before
        run_turns(5000, 5001, 5000 + SD_BUF_SZ / 4, fwd, 147);         // and after
        run_turns(10010, 10010, 11010, fwd, 100);
        for (int at = 0; at < 100; at += 5) run_turns(10000, 10000, 11000 + at, fwd, 100);     // anywhere in the wave
        run_turns(10000, 10000, 21130, fwd, 800);       // low
        run_turns(10000, 10000, 21003, fwd, 12);        // and high
        run_turns(10010, 10010, 10310, fwd, 200);
    }
    }
    static const float ms[] = {1, 2, 5, 10, 12, 50, 500};
    for (size_t i = 0; i < sizeof(ms) / sizeof(ms[0]); i++) run_envelope(ms[i]);
    run_moved_envelope();
    run_env_blocks();
    run_env_steps();
    free(card_data);
    printf("%d failed\n", failed);
    return failed != 0;
}
