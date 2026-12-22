// game_sound.h: the easter egg's sounds (components/game), made as they play: no files.
// The UI task starts them; the audio task renders them while the module's own sound is muted
// (audioGame).
#pragma once
#include <stdbool.h>

typedef enum { GS_FIRE, GS_ROCK_SMALL, GS_ROCK_MEDIUM, GS_ROCK_LARGE, GS_SHIP, GS_HYPERSPACE,
               GS_EXTRA_SHIP, GS_BEAT_LOW, GS_BEAT_HIGH, GS_SAUCER, GS_SAUCER_FIRE, GS_COUNT } game_sound_t;

void gameSoundPlay(game_sound_t s);     // from its start, also when it sounds already
void gameSoundThrust(bool on);          // the engine, while on
typedef enum { GS_NO_SAUCER, GS_LARGE_SAUCER, GS_SMALL_SAUCER } game_saucer_t;
void gameSoundSaucer(game_saucer_t s);  // its siren, while there is one

// audio task: adds the sounds to buf (full scale 1.0, interleaved stereo). on false: fades
// them out (6 ms) and ends them.
void game_sound_render(float *buf, int n_words, bool on);
void game_sound_reset(void);            // nothing sounds, what was started before is forgotten
