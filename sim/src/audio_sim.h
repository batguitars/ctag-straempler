/* Simulator: sound output, CV inputs and pots, trigger inputs. */
#pragma once

#define SIM_CV_CHANNELS 8
#define SIM_CV_MAX 4095

/* Starts consuming the audio engine's output: to the sound card when sdl_audio is set and
 * one can be opened, otherwise at real-time pace into nothing. wav_path (may be NULL)
 * records the output as a 16 bit stereo WAV file. Call before the firmware starts. */
void sim_audio_start(int sdl_audio, const char *wav_path);
/* The codec's audio input (External In): a WAV file (PCM, 16/24/32 bit, mono or stereo,
 * 44.1 kHz), played in a loop from the start; without one the input is silence.
 * 0, or -1 with a message on stderr. Call before the firmware starts. */
int sim_audio_in_open(const char *path);
/* finishes the WAV file */
void sim_audio_stop(void);
/* frames played, the number of times the output ran dry, and the playback speed since the
 * engine started (1.0 = real time; lower: the sound output is too slow) */
void sim_audio_stats(unsigned long long *frames, unsigned *underruns, double *speed);

/* The ADC's 8 channels as the firmware sees them (12 bit, 2048 = centre / 0 V):
 * 0-3 the CV inputs, 4-7 the pots (4 outer left: voice 0 filter, 5 inner right: voice 1
 * filter, 6 inner left: voice 0 filter shift, 7 outer right: voice 1 filter shift).
 * The menus' CV matrix calls them CV 1-8. */
void sim_cv_set(int ch, int value);
int sim_cv_get(int ch);
int sim_cv_default(int ch);
const char *sim_cv_name(int ch);

/* trigger input n (0 or 1): pressed = gate high */
void sim_trig_set(int n, int pressed);
int sim_trig_get(int n);
