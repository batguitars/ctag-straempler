#include "envelope.h"
#include "audio_luts.h"

void env_defaults(env_data_t *d, int k)
{
    // (fast: a drum keeps its hit)
    *d = (env_data_t){.attack = msLut[1], .decay = msLut[138], .release = msLut[192], .sustain = 100,
                      .trigger = k % 2 ? ENV_BY_V2 : ENV_BY_V1};
}

const char *env_trigger_name(int trigger)
{
    static const char *const names[ENV_TRIGGERS] = {"Voice 1", "Voice 2", "Either voice", "CV Matrix only"};
    return names[trigger >= 0 && trigger < ENV_TRIGGERS ? trigger : 0];
}

int env_ms_step(int ms, int steps)
{
    int i = 0;
    while (i < 255 && msLut[i] < ms) i++;       // (a time between two of the table: down is the lower one)
    if (steps > 0 && msLut[i] > ms) steps--;
    i += steps;
    return msLut[i < 0 ? 0 : i > 255 ? 255 : i];
}
