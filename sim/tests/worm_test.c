// The WORM's cores (components/worm): a word struck again while it sounds is the word as struck
// from silence, without a burst of what the last sound left in the core's filters (found by the
// user, 2026-12-23), also while the other voice plays another mode of the same cores.
#include <math.h>
#include <stdio.h>
#include "worm.h"

#define BLOCKS 400
static float first[BLOCKS][32], again[BLOCKS][32], other[32];

int main(void)
{
    int bad = 0;
    worm_init();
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
    return bad != 0;
}
