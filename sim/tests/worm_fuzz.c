// random settings, triggers, texts, both voices: for the sanitizers
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "worm.h"
static float r(void) { return rand() % 12 == 0 ? 0.0f : rand() % 12 == 0 ? 1.0f : rand() / (float)RAND_MAX; }
int main(int argc, char **argv)
{
    const int seed = argc > 1 ? atoi(argv[1]) : 1, n = argc > 2 ? atoi(argv[2]) : 20000;
    srand(seed);
    worm_init();
    worm_params_t p[2] = {{.speed = 1}, {.speed = 1}};
    worm_extras_t e[2] = {{.text = WORM_TEXT_DEFAULT, .mode = 255}, {.text = WORM_TEXT_DEFAULT, .mode = 255}};
    float out[32];
    int bad = 0;
    for (int i = 0; i < n; i++) {
        const int v = rand() & 1;
        bool trig = rand() % 20 == 0;
        if (rand() % 60 == 0) p[v].mode = rand() % WORM_MODES;
        if (rand() % 6 == 0) p[v].x = r();
        if (rand() % 6 == 0) p[v].y = r();
        if (rand() % 6 == 0) p[v].z = r();
        if (rand() % 40 == 0) p[v].speed = 0.125f * powf(2.0f, 5.0f * r());
        if (rand() % 100 == 0) p[v].once = rand() & 1;
        if (rand() % 80 == 0) {
            memset(&e[v], 0, sizeof(e[v]));
            const int len = rand() % (WORM_TEXT + 1);
            for (int k = 0; k < len; k++) e[v].text[k] = rand() % 3 ? 'a' + rand() % 26 : 32 + rand() % 95;
            e[v].mode = rand() & 1 ? p[v].mode : 255;
            e[v].load = rand();
            if (e[v].mode != 255) for (int k = 0; k < worm_values(p[v].mode); k++) e[v].value[k] = rand() % 101;
            worm_take(v, &e[v]);
        }
        for (int b = 1 + rand() % 40; b > 0; b--, trig = false) {
            worm_render(v, &p[v], trig, out, 32);
            for (int k = 0; k < 32; k++) if (!(fabsf(out[k]) <= 1.0f)) {
                if (bad++ < 5) printf("seed %d step %d mode %d: %f\n", seed, i, p[v].mode + 1, out[k]);
                break;
            }
        }
    }
    printf("seed %d done, %d bad blocks\n", seed, bad);
    return bad != 0;
}
