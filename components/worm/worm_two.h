#pragma once
// Which voice the cores work for (worm_two.c)
#include <stdbool.h>
#include <stdint.h>
#include "worm.h"

// voice: worm.c's own state; text: english2phoneme keeps nothing between two calls
#define WORM_FAMILY_LIST(X) X(voice) X(tms) X(sp0256) X(votrax) X(sam) X(digitalk) X(rsynth) X(klatt) X(raw) X(nvp)
#define WORM_FAMILY_ID(name) WORM_FAMILY_##name,
enum { WORM_FAMILY_LIST(WORM_FAMILY_ID) WORM_FAMILIES };

#define WORM_HEARD 32768
#ifdef __SANITIZE_ADDRESS__
#define WORM_STORE 4194304          // (it pads every variable)
#elif defined(__xtensa__)
#define WORM_STORE 8192             // bytes: 6.7 KB are used
#else
#define WORM_STORE 24576
#endif
extern worm_extras_t worm_extras[2];
extern int16_t worm_heard[2][WORM_HEARD];
extern uint32_t worm_swaps, worm_swapped_bytes;

void worm_each_init(void);          // before the cores' own set-up
void worm_two_init(void);           // after the cores' own: both voices start alike
void worm_be(int vid);              // 0, 1: from now on (not from within worm.c)
void worm_own(int family);          // before a core of that family runs
void worm_fresh(int family);        // that core as it was set up (worm_own first)
int worm_state_bytes(int family);
void worm_two_there_and_back(int mode);      // (the bench's: the exchanges of a turn of both)
