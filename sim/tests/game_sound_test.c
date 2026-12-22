/* The easter egg's sounds (components/audio/game_sound.c): each is heard, ends, keeps its
 * level and does not click. With a file name: writes them all, one after the other, as WAV. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "game_sound.h"

static int failed;
#define CHECK(c) do { if (!(c)) { failed++; printf("FAIL line %d (%s): %s\n", __LINE__, name, #c); } } while (0)

static FILE *wav;
static uint32_t wav_frames;
static float peak, jump, prev;

static void run(float seconds, bool on)
{
    peak = jump = 0;
    for (int b = 0; b < seconds * 44100 / 32; b++) {
        float buf[64] = {0};
        game_sound_render(buf, 64, on);
        for (int i = 0; i < 64; i += 2) {
            if (!isfinite(buf[i]) || buf[i] != buf[i + 1]) peak = 99;
            peak = fmaxf(peak, fabsf(buf[i]));
            jump = fmaxf(jump, fabsf(buf[i] - prev));
            prev = buf[i];
            const int16_t s[2] = {(int16_t)(buf[i] * 32767), (int16_t)(buf[i] * 32767)};
            if (wav) fwrite(s, 4, 1, wav);
        }
        wav_frames += 32;
    }
}

static void header(void)
{
    const uint32_t data = wav_frames * 4, h[11] = {0x46464952, 36 + data, 0x45564157, 0x20746d66, 16, 0x00020001,
                                                   44100, 44100 * 4, 0x00100004, 0x61746164, data};
    rewind(wav);
    fwrite(h, 4, 11, wav);
}

int main(int argc, char **argv)
{
    static const char *const names[GS_COUNT] = {"fire", "small rock", "medium rock", "large rock", "ship",
                                                "hyperspace", "extra ship", "low beat", "high beat", "saucer hit",
                                                "saucer shot"};
    if (argc > 1 && (wav = fopen(argv[1], "wb"))) header();
    const char *name = "start";
    gameSoundPlay(GS_SHIP);
    game_sound_reset();
    run(0.2f, true);
    CHECK(peak == 0);                   /* what was started before is forgotten */
    for (int s = 0; s < GS_COUNT; s++) {
        name = names[s];
        gameSoundPlay(s);
        run(0.1f, true);
        const float p = peak, j = jump;
        CHECK(p > 0.05f && p < 0.9f);
        run(1.5f, true);
        run(0.1f, true);
        CHECK(peak < 1e-4f);            /* over */
        printf("%-12s peak %5.1f dBFS, largest step %.3f\n", name, 20 * log10f(p), j);
        if (s == GS_HYPERSPACE || s == GS_BEAT_LOW || s == GS_BEAT_HIGH) CHECK(j < 0.06f);
    }
    name = "low beat again";            /* started again while it sounds: no jump */
    gameSoundPlay(GS_BEAT_LOW);
    run(0.03f, true);
    gameSoundPlay(GS_BEAT_LOW);
    run(0.3f, true);
    CHECK(jump < 0.02f);
    name = "thrust";
    gameSoundThrust(true);
    run(1, true);
    printf("%-12s peak %5.1f dBFS\n", name, 20 * log10f(peak));
    CHECK(peak > 0.1f && peak < 0.9f);
    gameSoundThrust(false);
    run(0.5f, true);
    for (int k = GS_LARGE_SAUCER; k <= GS_SMALL_SAUCER; k++) {      /* the siren: no clicks, ends */
        name = k == GS_LARGE_SAUCER ? "large saucer" : "small saucer";
        gameSoundSaucer(k);
        run(1, true);
        const float p = peak, j = jump;
        gameSoundSaucer(GS_NO_SAUCER);
        run(0.2f, true);
        CHECK(p > 0.05f && p < 0.2f && j < 0.03f && jump < 0.03f);
        run(0.1f, true);
        CHECK(peak < 1e-4f);
        printf("%-12s peak %5.1f dBFS, largest step %.3f\n", name, 20 * log10f(p), j);
    }
    gameSoundThrust(true);
    gameSoundSaucer(GS_SMALL_SAUCER);
    name = "all at once";
    for (int s = 0; s < GS_COUNT; s++) gameSoundPlay(s);
    run(0.3f, true);
    printf("%-12s peak %5.1f dBFS\n", name, 20 * log10f(peak));
    CHECK(peak < 0.95f);
    name = "leaving";                   /* with everything sounding */
    run(0.01f, false);
    run(0.1f, false);
    CHECK(peak == 0);
    if (wav) {
        header();
        fclose(wav);
    }
    printf("game sounds: %d failed\n", failed);
    return failed != 0;
}
