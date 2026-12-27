// The WORM's cores (components/worm): a word struck again while it sounds is the word as struck
// from silence, without a burst of what the last sound left in the core's filters (found by the
// user, 2026-12-23), also while the other voice plays another mode of the same cores.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "worm.h"

#define BLOCKS 400
static float first[BLOCKS][32], again[BLOCKS][32], other[32];

static int struck_again(void)
{
    int bad = 0;
    for (int m = 0; m < WORM_MODES - 2; m++)            // (not Compost: it plays what was spoken)
    {
        if (m == 27 || m == 34) continue;               // (their trigger holds the values, no new start)
        const worm_params_t p = {.mode = m, .x = 0.5f, .y = 0.5f, .z = 0.5f, .speed = 1.0f};
        const worm_params_t q = {.mode = m ? m - 1 : 1, .x = 0.3f, .y = 0.2f, .z = 0.7f, .speed = 1.0f};
        for (int i = 0; i < BLOCKS; i++) worm_render(0, &p, false, first[i], 32);
        float burst = 0.0f, like = 1.0f;
        for (int cut = 30; cut < 330; cut += 60)
        {
            for (int i = 0; i < cut; i++) worm_render(0, &p, i == 0, again[0], 32);
            for (int i = 0; i < BLOCKS; i++)
            {
                worm_render(1, &q, i % 90 == 0, other, 32);
                worm_render(0, &p, i == 0, again[i], 32);
            }
            float a = 0.0f, b = 0.0f;
            for (int i = 1; i < 34; i++)                // the first 25 ms
                for (int j = 0; j < 32; j++)
                {
                    a = fmaxf(a, fabsf(first[i][j]));
                    b = fmaxf(b, fabsf(again[i][j]));
                }
            burst = fmaxf(burst, b - a);
            double both = 0.0, mean = 0.0;
            for (int i = 60; i < BLOCKS; i++)
            {
                double x = 0.0, y = 0.0;
                for (int j = 0; j < 32; j++)
                {
                    x += first[i][j] * first[i][j];
                    y += again[i][j] * again[i][j];
                }
                both += sqrt(x * y);
                mean += 0.5 * (x + y);
            }
            if (mean > 0.0) like = fminf(like, (float)(both / mean));
        }
        if (burst > 0.12f || like < 0.9f)
        {
            printf("FAIL mode %d (%s): a burst of %.2f, like the first %.2f\n", m + 1, worm_mode_name(m), burst, like);
            bad++;
        }
    }
    printf("%d modes with a burst or another word when struck again\n", bad);
    return bad;
}

static int once(void)
{
    // Play: Once: a phrase, then silence until a trigger; Loop goes on; the last value of Z too
    // (Digitalker's last words were silent for ever)
    int wrong = 0;
    for (int m = 0; m < WORM_MODES; m++)
        for (int k = 0; k < 2; k++)
        {
            worm_params_t p = {.mode = m, .x = 0.5f, .y = 0.5f, .z = k ? 1.0f : 0.45f, .speed = 1.0f, .once = true};
            float loud = 0.0f, after = 0.0f, again_loud = 0.0f;
            int end = -1;
            for (int i = 0; i < 24000 && end < 0; i++)
            {
                worm_render(0, &p, i == 0, other, 32);
                for (int j = 0; j < 32; j++) loud = fmaxf(loud, fabsf(other[j]));
                if (worm_silent(0)) end = i;
                if (i == 1000 && !worm_plays_once(m)) break;
            }
            if (!worm_plays_once(m))
            {
                if (end >= 0) wrong++;
                continue;
            }
            for (int i = 0; i < 200; i++)
            {
                worm_render(0, &p, false, other, 32);
                for (int j = 0; j < 32; j++) after = fmaxf(after, fabsf(other[j]));
            }
            for (int i = 0; i < (end > 0 ? end : 1); i++)
            {
                worm_render(0, &p, i == 0, other, 32);
                for (int j = 0; j < 32; j++) again_loud = fmaxf(again_loud, fabsf(other[j]));
            }
            p.once = false;                             // it goes on
            worm_render(0, &p, false, other, 32);
            const bool goes_on = !worm_silent(0);
            if (end < 0 || after != 0.0f || (loud > 0.05f && again_loud < 0.5f * loud) || !goes_on)
            {
                printf("FAIL once, mode %d (%s), Z %.2f: end %d, level %.2f, then %.4f, struck again %.2f, goes on %d\n",
                       m + 1, worm_mode_name(m), p.z, end, loud, after, again_loud, goes_on);
                wrong++;
            }
        }
    printf("%d faults with Play: Once\n", wrong);
    return wrong;
}

static float loudest(const worm_params_t *p, int blocks)
{
    float loud = 0.0f;
    for (int i = 0; i < blocks; i++)
    {
        worm_render(0, p, i == 0, other, 32);
        for (int j = 0; j < 32; j++) loud = fmaxf(loud, fabsf(other[j]));
    }
    return loud;
}

// every mode sounds when struck, in its middle settings, within 0.45 s
static int all_sound(void)
{
    int quiet = 0;
    for (int m = 0; m < WORM_MODES; m++)
    {
        const worm_params_t p = {.mode = m, .x = 0.5f, .y = 0.5f, .z = 0.5f, .speed = 1.0f};
        float loud = loudest(&p, 620);
        // (Compost replays 10 ms of what was spoken, which can be a pause between words)
        for (int k = 0; k < 8 && m >= 62 && loud < 0.01f; k++) loud = loudest(&p, 620);
        if (loud < 0.01f) printf("FAIL mode %d (%s) is silent: %.4f\n", m + 1, worm_mode_name(m), loud), quiet++;
    }
    printf("%d modes, %d silent\n", WORM_MODES, quiet);
    return quiet;
}

int main(int argc, char **argv)     // "once", "sound": that test, or else the first
{
    worm_init();
    if (argc > 1 && strcmp(argv[1], "sound") == 0) return all_sound() != 0;
    return (argc > 1 && strcmp(argv[1], "once") == 0 ? once() : struck_again()) != 0;
}
