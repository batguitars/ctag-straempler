// The editor's slice player (components/audio/preview.c): this test is the audio task; the card is an image
// with the firmware's FatFS that can be slow or fail. What is heard is compared with the file, sample by sample.
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/prctl.h>
#include "ff.h"
#include "diskio.h"
#include "sdcard_sim.h"
#include "preview.h"

bool initBank(char *fileName) { (void)fileName; return true; }
int validateConfig() { return 0; }
void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...) { (void)level; (void)tag; (void)format; }
int64_t esp_timer_get_time(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
size_t heap_caps_get_free_size(uint32_t caps) { (void)caps; return 0; }

static int failed;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok   " : "FAIL ", what);
    if (!ok) failed++;
}

static atomic_int slow_us, bad_after = -1;      // the reads fail after as many more
DRESULT __real_ff_disk_read(BYTE d, BYTE *b, LBA_t at, UINT n);
DRESULT __wrap_ff_disk_read(BYTE d, BYTE *b, LBA_t at, UINT n)
{
    if (atomic_load(&slow_us)) usleep(atomic_load(&slow_us));
    if (atomic_load(&bad_after) >= 0 && atomic_fetch_sub(&bad_after, 1) <= 0) { atomic_store(&bad_after, 0); return RES_ERROR; }
    return __real_ff_disk_read(d, b, at, n);
}

#define N 32                                    // frames
#define FRAMES (44100 * 9)
static int16_t *sound;
static float out[2 * N];
static uint32_t heard, wrong, silent;           // frames of the part heard, not as in the file, silent ones between

// plays blocks until it ends (or as many frames were heard); at most 60 times as fast as the module
static void listen(uint32_t start, uint32_t most, int pace_us)
{
    static const float zero[2 * N];
    heard = wrong = silent = 0;
    uint32_t p, was;
    while (preview_status(&was) && heard < most) {
        memset(out, 0, sizeof(out));
        preview_mix(out, 2 * N);
        preview_status(&p);
        const uint32_t n = p - was;
        for (uint32_t i = 0; i < n * 2; i++) wrong += out[i] != sound[(start + heard) * 2 + i] / 32768.0f;
        wrong += memcmp(out + n * 2, zero, (N - n) * 8) != 0;
        heard += n;
        silent += N - n;
        usleep(pace_us);
    }
}
static bool gone(const char *path) { return f_unlink(path) == FR_OK; }

int main(void)
{
    static FATFS fs;
    setvbuf(stdout, NULL, _IOLBF, 0);
    prctl(PR_SET_TIMERSLACK, 1000);
    char img[] = "/dev/shm/preview-test-XXXXXX";
    const int fd = mkstemp(img);
    if (fd < 0) { perror(img); return 1; }
    close(fd);
    unlink(img);
    if (sim_sd_open(img, 512) != 0) return 1;
    unlink(img);
    if (f_mount(&fs, "", 1) != FR_OK) { printf("FAIL  mounting\n"); return 1; }

    sound = malloc(FRAMES * 4);
    for (uint32_t i = 0, x = 1; i < FRAMES * 2; i++) sound[i] = (int16_t)((x = x * 1103515245u + 12345u) >> 16 | 1);     // (never 0)
    static FIL f;
    UINT bw;
    f_mkdir("/USR");
    check(f_open(&f, "/USR/A.RAW", FA_WRITE | FA_CREATE_NEW) == FR_OK && f_write(&f, sound, FRAMES * 4, &bw) == FR_OK
          && bw == FRAMES * 4 && f_close(&f) == FR_OK, "a sound of 9 s");

    check(preview_play("NONE", 0, 1000) != 0 && !preview_status(NULL), "a sound that is not there");
    check(preview_play("A", FRAMES, 1000) != 0 && !preview_status(NULL), "nor after its end");

    static const struct { uint32_t start, n; const char *what; } parts[] = {
        {0, FRAMES, "all of it, 9 s: every sample"}, {12345, 88200, "2 s from the middle"}, {128 * 77 + 1, 40961, "a part from beside a sector's start"},
        {5000, 100, "100 frames"}, {5000, 1, "one frame"}, {777, 32768, "as long as the ring"}, {777, 6144, "as long as what is read first"},
        {777, 6145, "a frame longer"}};
    for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        const bool ok = preview_play("A", parts[i].start, parts[i].n) == 0;
        listen(parts[i].start, -1, 100);
        if (wrong || heard != parts[i].n) printf("      heard %u of %u, wrong %u, silent %u\n", (unsigned)heard, (unsigned)parts[i].n, (unsigned)wrong, (unsigned)silent);
        check(ok && heard == parts[i].n && wrong == 0 && preview_gaps() == 0, parts[i].what);
    }
    preview_play("A", FRAMES - 1000, 5000);
    listen(FRAMES - 1000, -1, 100);
    check(heard == 1000 && wrong == 0, "a part longer than the sound ends with it");

    // stopped while it plays: the file is free at once
    bool ok = true;
    f_mkdir("/T");
    for (int i = 0; i < 40; i++) {
        ok = ok && f_open(&f, "/T/B.RAW", FA_WRITE | FA_CREATE_NEW) == FR_OK && f_write(&f, sound, 44100 * 4 * 2, &bw) == FR_OK && f_close(&f) == FR_OK;
        ok = ok && preview_play_file("/T/B.RAW", i * 100, 80000) == 0;
        listen(i * 100, i * 2000, 20);
        ok = ok && wrong == 0;
        if (i & 1) preview_stop(); else preview_release();
        ok = ok && !preview_status(NULL) && gone("/T/B.RAW");
    }
    check(ok, "stopped 40 times on the way: the sound can be deleted at once");
    ok = true;
    for (int i = 0; i < 40; i++) {
        ok = ok && preview_play("A", i * 5000, 60000) == 0;
        listen(i * 5000, 3000 * (i % 5), 20);
        ok = ok && wrong == 0;
    }
    check(ok, "another part begun 40 times while one plays: the new one alone");

    // each read 25 ms (46 ms of sound are read at once): at the module's speed no gap
    atomic_store(&slow_us, 25000);
    ok = preview_play("A", 1000, 66150) == 0;
    listen(1000, -1, 660);
    printf("      heard %u, wrong %u, gaps %u\n", (unsigned)heard, (unsigned)wrong, (unsigned)preview_gaps());
    check(ok && heard == 66150 && wrong == 0 && preview_gaps() == 0, "a slow card, 1.5 s: no gap");
    // far too slow: gaps, but nothing of the sound is lost or wrong
    atomic_store(&slow_us, 60000);
    ok = preview_play("A", 1000, 30000) == 0;
    listen(1000, -1, 400);
    check(ok && heard == 30000 && wrong == 0 && preview_gaps() > 0 && silent >= preview_gaps(), "a card that is too slow: silence between, then on where it was");
    atomic_store(&slow_us, 0);

    preview_play("A", 0, FRAMES);
    atomic_store(&bad_after, 5);
    listen(0, -1, 100);
    check(heard > 0 && heard < FRAMES && wrong == 0 && !preview_status(NULL), "the card fails on the way: it ends there");
    check(preview_play("A", 0, 1000) != 0, "and nothing is played while it does");
    atomic_store(&bad_after, -1);
    f_mount(&fs, "", 1);
    preview_play("A", 0, 20000);
    listen(0, -1, 100);
    check(heard == 20000 && wrong == 0, "afterwards all is well");
    preview_release();
    free(sound);
    printf("%d failed\n", failed);
    return failed != 0;
}
