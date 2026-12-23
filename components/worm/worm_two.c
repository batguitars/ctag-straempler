// Two WORM voices from cores that keep their state in statics. The linker puts each family of
// cores together (linker.lf; the simulator: sim/worm_state.ld); a voice that wants a family the
// other voice used last gets its own state there first, by exchanging the two.
#include "worm_two.h"

#include <assert.h>
#include <stdint.h>

// each file with a state of its own (elements, holmes: both Rsynths' together)
#define FILES(X) \
    X(voice, worm) \
    X(tms, tms5200x) \
    X(sp0256, sp0256) X(sp0256, sp0256bend) \
    X(votrax, newvotrax) \
    X(sam, sam) X(sam, render) \
    X(digitalk, digitalker) \
    X(klatt, elements) X(klatt, holmes) X(klatt, opsynth) X(klatt, nsynth) X(klatt, def_pars) X(klatt, parwave) X(klatt, simpleklatt) \
    X(nvp, nvp)
#define SYMBOLS(f, file) extern uint32_t _worm_##file##_bss_start[], _worm_##file##_bss_end[], \
    _worm_##file##_common_start[], _worm_##file##_common_end[], _worm_##file##_data_start[], _worm_##file##_data_end[];
FILES(SYMBOLS)
typedef struct { uint8_t family; uint32_t *start, *end; } range_t;
#define ENTRY(f, file) {WORM_FAMILY_##f, _worm_##file##_bss_start, _worm_##file##_bss_end}, \
    {WORM_FAMILY_##f, _worm_##file##_common_start, _worm_##file##_common_end}, \
    {WORM_FAMILY_##f, _worm_##file##_data_start, _worm_##file##_data_end},
static const range_t range[] = {FILES(ENTRY)};      // (whole words: the linker aligns both ends)
#define RANGES (int)(sizeof(range) / sizeof(range[0]))

int16_t worm_heard[2][WORM_HEARD];
static uint32_t stored[WORM_STORE / 4];         // of the voice that does not have it, all families
static uint32_t clean[WORM_STORE / 4];          // as they were set up
static uint32_t at[WORM_FAMILIES];              // where in it, in words
static uint8_t owner[WORM_FAMILIES];
static int now;
uint32_t worm_swaps, worm_swapped_bytes;

int worm_state_bytes(int f)
{
    int n = 0;
    for (int r = 0; r < RANGES; r++)
        if (range[r].family == f) n += (range[r].end - range[r].start) * 4;
    return n;
}

// (the gaps between variables too: not for the sanitizers)
__attribute__((no_sanitize_address, no_sanitize_undefined, noinline)) static void exchange(int f, bool copy)
{
    uint32_t *s = stored + at[f];
    for (int r = 0; r < RANGES; r++)
    {
        if (range[r].family != f) continue;
        for (uint32_t *p = range[r].start; p < range[r].end; p++, s++)
        {
            const uint32_t x = *p;
            if (!copy) *p = *s;
            *s = x;
        }
    }
}

void worm_two_init(void)
{
    int words = 0;
    for (int f = 0; f < WORM_FAMILIES; f++)
    {
        at[f] = words;
        assert(worm_state_bytes(f) > 0);        // (a file that the linker script does not find)
        words += worm_state_bytes(f) / 4;
        owner[f] = 0;
    }
    assert(words <= (int)(sizeof(stored) / 4));     // (at every start: not to be missed)
    now = 0;
    for (int f = 0; f < WORM_FAMILIES; f++) exchange(f, true);
    for (int i = 0; i < words; i++) clean[i] = stored[i];
}

// the family (this voice has it) as it was set up
__attribute__((no_sanitize_address, no_sanitize_undefined, noinline)) void worm_fresh(int f)
{
    const uint32_t *s = clean + at[f];
    for (int r = 0; r < RANGES; r++)
        if (range[r].family == f)
            for (uint32_t *p = range[r].start; p < range[r].end;) *p++ = *s++;
}

void worm_own(int f)
{
    if (owner[f] == now) return;
    owner[f] = now;
    exchange(f, false);
    worm_swaps++;
    worm_swapped_bytes += worm_state_bytes(f);
}

void worm_be(int vid)
{
    now = vid;
    worm_own(WORM_FAMILY_voice);
}
