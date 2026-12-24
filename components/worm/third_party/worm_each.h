#pragma once
// straempler: the cores' larger tables, for each voice its own: not to be exchanged at every turn (../worm_two.c).
// Included after a core's other headers: the names are macros.
#include <stdint.h>

typedef struct {
    float values[240];              // the bend values (../worm.c)
    unsigned char elements[52];     // two list modes'
    unsigned char elements_2005[108];
    unsigned char spoken[256];      // the text modes' phonemes; none after worm_fresh
    struct {                        // SAM's phrase; zeros after worm_fresh
        unsigned char stress[256], length[256], index[256];
        unsigned char pitches[256], frequency[3][256], amplitude[3][256], sampled[256];
    } sam;
} worm_each_t;
extern worm_each_t worm_each[2];
extern int worm_now;                // the voice the cores work for

#define exy (worm_each[worm_now].values)
#define test_elm (worm_each[worm_now].elements)
#define test_elm_rsynthy (worm_each[worm_now].elements_2005)
