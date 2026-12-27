// Effects > Chorus: a send effect, wet only. One delay line of 23 ms (2 KB of internal RAM) is read at two places that swing about 8 ms,
// the right one behind the left by Width (0: together, mono; 100 %: opposite)
#pragma once
#include <stdbool.h>
#include "audio_types.h"

bool chorus_init(void);             // false: no memory, it stays silent
// send: mono, frames of it (32); out: interleaved, the wet sound is added to out. Off: it fades out in 15 ms, then takes no time
void chorus_process(const chorus_data_t *d, const float *send, float *out, int frames);
// a send's gain for this block, 0: nothing to add. k: 0, 1 the voices, 2 External In. It glides, and goes on while the chorus fades out: the
// line keeps a jump for 8 ms and would play it as a click
float chorus_send(const chorus_data_t *d, int k);
float chorus_hz(int rate);          // Rate, 0 to 100: 0.05 to 6 Hz
