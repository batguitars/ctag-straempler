// Two WORM voices from cores that keep their state in statics. The linker puts each family of
// cores together (linker.lf; the simulator: sim/worm_state.ld); a voice that wants a family the
// other voice used last gets its own state there first, by exchanging the two.
#include "worm_two.h"
#include "third_party/worm_each.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "esp_attr.h"

// each file with a state of its own
#define FILES(X) \
    X(voice, worm) \
    X(tms, tms5200x) \
    X(sp0256, sp0256) X(sp0256, sp0256bend) \
    X(votrax, newvotrax) \
    X(sam, sam) X(sam, render) \
    X(digitalk, digitalker) \
    X(rsynth, elements_2005) X(rsynth, holmes_2005) X(rsynth, opsynth) \
    X(klatt, elements) X(klatt, holmes) X(klatt, nsynth) X(klatt, def_pars) \
    X(raw, parwave) X(raw, simpleklatt) \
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
static uint8_t ranges_from[WORM_FAMILIES + 1];     // a family's: they come one after the other
DRAM_ATTR int worm_now;
uint32_t worm_swaps, worm_swapped_bytes;

// What each voice has for itself, out of the exchange: it would be the most of it
worm_extras_t worm_extras[2];           // as the menu sent them
worm_each_t worm_each[2];
char worm_sam_input[512], worm_sam_spoken[257];
// what main.c starts with, spoken by two list modes
static const uint8_t elements[] = {44, 8, 0, 54, 16, 0, 20, 8, 0, 1, 6, 0, 1, 6, 0, 25, 12, 0, 2, 8, 0, 3, 1, 0, 4, 2, 0,
    53, 9, 0, 8, 8, 0, 9, 1, 0, 10, 4, 0, 46, 7, 0, 22, 8, 0, 1, 6, 0, 1, 6, 0};
static const uint8_t elements_2005[] = {30, 4, 72, 4, 1, 6, 41, 8, 75, 16, 21, 8, 1, 6, 41, 8, 82, 6, 32, 4, 1, 6, 27, 12, 82, 6, 26, 10, 1, 6, 72, 4, 1, 6, 38, 8, 82, 6, 23, 8, 1, 6, 8, 6, 9, 1, 10, 2, 47, 6, 45, 6, 21, 8, 1, 6, 11, 8, 12, 1, 13, 1, 45, 6, 32, 4, 47, 6, 45, 6, 25, 11, 72, 4, 31, 12, 1, 6, 8, 6, 9, 1, 10, 2, 62, 9, 1, 6, 31, 12, 2, 8, 3, 1, 4, 2, 57, 7, 14, 8, 15, 1, 16, 4, 1, 6, 1, 6};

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
    for (int r = ranges_from[f]; r < ranges_from[f + 1]; r++)
    {
        for (uint32_t *p = range[r].start; p < range[r].end; p++, s++)
        {
            const uint32_t x = *p;
            if (!copy) *p = *s;
            *s = x;
        }
    }
}

// before the cores' own set-up, some speak in it
void worm_each_init(void)
{
    memset(worm_each, 0, sizeof(worm_each));
    for (int v = 0; v < 2; v++)
    {
        for (int i = 0; i < 240; i++) worm_each[v].values[i] = 0.4f;
        memcpy(worm_each[v].elements, elements, sizeof(elements));
        memcpy(worm_each[v].elements_2005, elements_2005, sizeof(elements_2005));
        worm_extras[v] = (worm_extras_t){.text = WORM_TEXT_DEFAULT, .mode = WORM_NO_VALUES};
    }
    worm_now = 0;
}

void worm_two_init(void)
{
    int words = 0;
    for (int r = 0, f = 0; r < RANGES; r++)
    {
        assert(range[r].family == f || range[r].family == f + 1);       // (FILES in the order of the families)
        f = range[r].family;
        ranges_from[f + 1] = r + 1;
    }
    for (int f = 0; f < WORM_FAMILIES; f++)
    {
        at[f] = words;
        assert(worm_state_bytes(f) > 0);        // (a file that the linker script does not find)
        words += worm_state_bytes(f) / 4;
        owner[f] = 0;
    }
    _Static_assert(sizeof(elements) <= sizeof(worm_each[0].elements) && sizeof(elements_2005) <= sizeof(worm_each[0].elements_2005), "too long a list");
    assert(words <= (int)(sizeof(stored) / 4));     // (at every start: not to be missed)
    worm_now = 0;
    for (int f = 0; f < WORM_FAMILIES; f++) exchange(f, true);
    for (int i = 0; i < words; i++) clean[i] = stored[i];
    worm_each[1] = worm_each[0];
}

// the family (this voice has it) as it was set up
__attribute__((no_sanitize_address, no_sanitize_undefined, noinline)) void worm_fresh(int f)
{
    worm_each_t *e = &worm_each[worm_now];
    if (f == WORM_FAMILY_sam) memset(&e->sam, 0, sizeof(e->sam));
    if (f == WORM_FAMILY_tms || f == WORM_FAMILY_sp0256 || f == WORM_FAMILY_votrax) memset(e->spoken, 0, sizeof(e->spoken));
    const uint32_t *s = clean + at[f];
    for (int r = ranges_from[f]; r < ranges_from[f + 1]; r++)
        for (uint32_t *p = range[r].start; p < range[r].end;) *p++ = *s++;
}

void worm_own(int f)
{
    if (owner[f] == worm_now) return;
    owner[f] = worm_now;
    exchange(f, false);
    worm_swaps++;
    worm_swapped_bytes += worm_state_bytes(f);
}

void worm_be(int vid)
{
    worm_now = vid;
    worm_own(WORM_FAMILY_voice);
}
