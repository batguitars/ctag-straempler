#pragma once
#include "lfo.h"
#include "envelope.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "sampler_fifo.h"
#include "esp_vfs_fat.h"


#define MWN 16
#define SZ_TBL 256 // size of cluster map table for fat fs, needed for fastseek option

typedef enum {
    OFF = 0x00,
    A = 0x01,
    D = 0x02,
    S = 0x04,
    R = 0x08,
    LISTEN = 0x10
} eg_state_t;

//Changes on Rev
typedef enum{
    outer_left = 4,
    inner_left = 6,
    inner_right = 5,
    outer_right = 7
} poti_num_t;

typedef enum{
    SINGLE = 0x00,
    LOOP = 0x01,
    PIPO = 0x02,
    SLICE = 0x03,       // one slice of the sound's markers (its JSN "edit"), chosen per trigger
} voice_play_state_t;

typedef enum{
    MTX_NONE = 0x00,
    MTX_V0_VOLUME,
    MTX_V0_PAN,
    MTX_V0_PITCH,
    MTX_V0_PB_SPEED,
    MTX_V0_DIST_DRIVE,
    MTX_V0_DLY_SEND,
    MTX_V0_FILTER_BASE,
    MTX_V0_FILTER_WIDTH,
    MTX_V0_FILTER_Q,
    MTX_E0_ATTACK,     // envelope 1's (until 2026-12-26 voice 1's envelope)
    MTX_E0_DECAY,
    MTX_E0_SUSTAIN,
    MTX_E0_RELEASE,
    MTX_V0_MODE_START,
    MTX_V0_MODE_LSTART,
    MTX_V0_MODE_LEND, 
    MTX_V1_VOLUME,
    MTX_V1_PAN,
    MTX_V1_PITCH,
    MTX_V1_PB_SPEED,
    MTX_V1_DIST_DRIVE,
    MTX_V1_DLY_SEND,
    MTX_V1_FILTER_BASE,
    MTX_V1_FILTER_WIDTH,
    MTX_V1_FILTER_Q,
    MTX_E1_ATTACK,     // envelope 2's
    MTX_E1_DECAY,
    MTX_E1_SUSTAIN,
    MTX_E1_RELEASE,
    MTX_V1_MODE_START,
    MTX_V1_MODE_LSTART,
    MTX_V1_MODE_LEND, 
    MTX_DELAY_TIME,
    MTX_DELAY_PAN,
    MTX_DELAY_FB,
    MTX_DELAY_VOL,
    MTX_V0_SLICE,       // added at the end: presets store these numbers
    MTX_V1_SLICE,
    MTX_V0_MO_HARMONICS,    // the Macro Osc's: added to what the menu sets
    MTX_V0_MO_TIMBRE,
    MTX_V0_MO_MORPH,
    MTX_V0_MO_DECAY,
    MTX_V0_MO_MODEL,        // taken at each trigger
    MTX_V1_MO_HARMONICS,
    MTX_V1_MO_TIMBRE,
    MTX_V1_MO_MORPH,
    MTX_V1_MO_DECAY,
    MTX_V1_MO_MODEL,
    MTX_V0_FLT_MORPH,       // the filter's (2026-12): Morph's place, the cutoff at V/oct
    MTX_V0_FLT_VOCT,
    MTX_V1_FLT_MORPH,
    MTX_V1_FLT_VOCT,
    MTX_V0_WORM_MODE,        // the WORM's: as the Macro Osc's (the mode at each trigger)
    MTX_V0_WORM_X,
    MTX_V0_WORM_Y,
    MTX_V0_WORM_Z,
    MTX_V0_WORM_SPEED,
    MTX_V1_WORM_MODE,
    MTX_V1_WORM_X,
    MTX_V1_WORM_Y,
    MTX_V1_WORM_Z,
    MTX_V1_WORM_SPEED,
    MTX_CLOCK,              // the tempo's clock (Play > Tempo): the CV as it is, without the amount
    MTX_V0_TRIGGER,         // starts the voice as its trigger input does
    MTX_V1_TRIGGER,
    MTX_E0_TRIGGER,         // (the triggers one after the other: trigs_block)
    MTX_E1_TRIGGER,
    MTX_E2_TRIGGER,
    MTX_E3_TRIGGER,
    MTX_E2_ATTACK,
    MTX_E2_DECAY,
    MTX_E2_SUSTAIN,
    MTX_E2_RELEASE,
    MTX_E3_ATTACK,
    MTX_E3_DECAY,
    MTX_E3_SUSTAIN,
    MTX_E3_RELEASE,
    MTX_L0_LEVEL,           // the LFOs' settings: four for each, one LFO after the other
    MTX_L0_SPEED,
    MTX_L0_WIDTH,
    MTX_L0_CHANCE,
    MTX_LFOS_END = MTX_L0_LEVEL + 4 * LFOS - 1,
    MTX_TAPE_PLAY,          // the tape's: triggers, one after the other (trigs_block); then its tracks' levels
    MTX_TAPE_REC,
    MTX_TAPE_NEXT,
    MTX_TAPE_PREV,
    MTX_TAPE_L0,
    MTX_TAPE_L3 = MTX_TAPE_L0 + 3,
    MTX_COUNT
} matrix_param_t;

// the matrix's sources: the 8 CVs, the LFOs, the envelopes
#define CV_JACKS 8
#define MTX_ENVS (CV_JACKS + LFOS)      // the first envelope
#define MTX_SOURCES (MTX_ENVS + ENVS)
// Its connections, a source on a destination each. The first MTX_SOURCES are the sources' own, in their
// order (0 and 1: Pitch CV's, only for show); then those a source has beside its own (one with
// destination MTX_NONE is free). So a source can move several things, and a thing have several sources
#define MTX_MORE 16
#define MTX_ROWS (MTX_SOURCES + MTX_MORE)

typedef struct{         // (no gaps: compared as bytes)
    uint8_t src;        // 0 to MTX_SOURCES - 1
    uint8_t dst;        // matrix_param_t
    int8_t amt;         // -100 to 100 %: negative turns the CV round (not CV 1 and 2)
} matrix_ui_row_t;

typedef struct{
    uint8_t row;
    matrix_ui_row_t set;
} matrix_event_t;

typedef struct
{
    uint32_t fpos;
    uint32_t fsize;
    char fname[96];     // FatFS path, e.g. "/USR/<name up to 64 chars>.RAW"
    FIL fil;
    DWORD clmt[SZ_TBL];
    // the last card read for the voice (the test harness's state): its result, the bytes it
    // returned, and how many reads so far
    int last_fr;
    unsigned last_n;
    uint32_t reads;
    uint32_t read_errors;   // reads that failed (FR_DISK_ERR ...)
    uint32_t reopens;       // of those, recovered by reopening the file
} audio_f_t;

typedef struct
{
    unsigned int rpos, len;
    void *buf;
    // a voice's first buffer: the part of the file it holds, ready for a trigger (held bytes
    // from held_at on or, backwards, up to it); held 0: nothing
    uint32_t held_at, held;
    bool held_backward;
} audio_b_t;

#define TURN_TAIL 64            // frames a ping-pong turn is judged by

typedef struct{
    void (*play_mode) (void*, void*, void*);
    bool is_playback_direction_forward;
    bool is_pipo_playback_forward;
    uint32_t sample_start, loop_start, loop_end;
    float pitch_increment, phase;
    int32_t last_cummulated_sample;
    voice_play_state_t mode;
    // ping-pong's turns (fill_buffer.c)
    int turn_fade;              // frames a turn is rounded over at most; 0: not
    int turn_at, turn_len;      // frames since the last turn, and its rounding's (at >= len: done)
    float turn_w[2], turn_amp[2];   // left and right: the wave that rounds it, radians a frame and level
    int16_t tail[TURN_TAIL][2]; // the last frames played before this buffer
    int tail_n;                 // how many of them there are
} voice_play_mode_t;

typedef struct{
    float attack_time, decay_time, sustain_level, release_time, last_val;
    float adsr_phase, adsr_increment;
    int adsr_state;
} adsr_t;

typedef struct{
    float phase, increment, fade_time;
    int state;
    float start_val;
} fade_t;

typedef struct
{
    audio_b_t *voice_buffer;
    adsr_t adsr;                // whether it sounds, and its level where no envelope opens and closes it
    bool filter_on;             // Filter > Active
    voice_play_mode_t playback_engine;
    fade_t fade[2];
} voice_t;

typedef struct{
    uint8_t dist_type;
    bool dist_level;
    float dist_step;
    uint8_t dist_bits;      // Crush: 0 with Drive, else 1 to DIST_BITS_MAX
    bool dist_snap;         // Crush: the rate a whole fraction of 44.1 kHz, held hard
    float dist_mix;         // 0 clean to 1 all distorted
    bool is_pitch_cv_active;
    bool is_pitch_cv_quantized;     // Pitch CV: Semitones (true) or V/oct (false)
    float delay_send;
    float playback_speed;       // without its sign, which is:
    bool forward;               // the menu's direction (a CV on Speed may turn it round)
    // the filter (vfilter.h): its settings from the menu
    uint8_t filter_type;
    bool filter_slope24;
    float filter_hz, filter_res, filter_width, filter_morph, filter_track;
    float volume, pan;
    int8_t pitch;
    uint32_t sample_start, loop_start, loop_end, mode;
} ui_param_holder_t;

typedef struct
{
    int ctrl[8];
} ctrl_t;
typedef struct 
{
    voice_play_state_t mode;
    uint16_t start;         //Q13.3 - 0.00 - 100.00
    uint16_t loop_start;    //Q13.3 - 0.00 - 100.00
    uint16_t loop_end;      //Q13.3 - 0.00 - 100.00
    uint16_t loop_position; //Q13.3 - 0.00 - 100.00
    uint16_t loop_length;   //Q13.3 - 0.00 - 100.00
} play_state_data_t;

// the filter's menu settings (since 2026-12; before: base, width and q, as table indexes)
#define FILTER_WIDTH_STEPS 80   // Width: 0.1 to 8 octaves
typedef struct
{
    bool is_active;
    uint8_t type;       // VF_LP, VF_HP, VF_BP, VF_NOTCH, VF_MORPH (vfilter.h)
    bool slope24;       // Low-pass, High-pass: 24 dB/oct
    uint16_t cutoff;    // 0..511: poti_vals, 20 Hz to 18 kHz
    uint8_t res;        // 0..100 %
    uint8_t width;      // Band-pass, Notch: tenths of an octave, 1..80
    uint8_t morph;      // 0..100: Low-pass, Band-pass (50), High-pass
    uint8_t track;      // 0..100 %: the cutoff follows the voice's pitch
} filter_data_t;


typedef struct{
    bool is_active;
    uint16_t time;
    uint8_t feedback;           //Q1.7 
    uint8_t volume;       
    uint8_t pan;          
    uint8_t mode;         //enum
    uint8_t note;         // 0: time in ms, else a note value (tempo.h)
} delay_data_t;

typedef struct{
    bool is_active;
    uint8_t volume;       
    int16_t pan;
    uint8_t delay_send;
} ext_in_data_t;

typedef struct{
    float volume;
    float pan;
    float delay_send;
} ext_in_cfg_t;

// Effects > Reverb (Clouds' reverb, a send effect); all 0 to 100 but is_active
typedef struct{
    bool is_active;
    uint8_t level;          // the wet signal into the mix
    uint8_t time;
    uint8_t damping;
    uint8_t diffusion;
    uint8_t send[2];        // the voices' sends (after their pan, as Delay Send)
    uint8_t in_send;        // External In's
} reverb_data_t;

// Effects > Compressor (compressor.h); 0 to 100
enum { COMP_DUCK_VOICE1 = 0, COMP_DUCK_BEAT, COMP_DUCK_VOICE2, COMP_DUCK_BYS };        // (as in the presets)
typedef struct{
    bool is_active;
    uint8_t amount;
    uint8_t mix;
    uint8_t duck;
    uint8_t duck_by;        // COMP_DUCK_*: what pushes it down
    uint8_t voice_amount[2], voice_mix[2];      // the voices' own; amount 0: off
} comp_data_t;

// Effects > Chorus (chorus.h), a send effect; 0 to 100
typedef struct{
    bool is_active;
    uint8_t rate;
    uint8_t depth;
    uint8_t width;
    uint8_t send[2];        // the voices' sends (after their pan, as the others)
    uint8_t in_send;        // External In's
} chorus_data_t;

typedef struct{
    delay_data_t delay;
    ext_in_data_t extInData;
    reverb_data_t reverb;
    comp_data_t comp;
    chorus_data_t chorus;
    uint16_t tempo_bpm;     // Play > Tempo; a clock at a CV jack goes before it
    lfo_data_t lfo[LFOS];   // Play > LFOs
    env_data_t env[ENVS];   // Play > Envelopes
} effect_data_t;

// Voice > Pitch CV (saved as "0", "1", "2": the old "On" is Semitones)
enum { PITCH_CV_OFF = 0, PITCH_CV_SEMITONES = 1, PITCH_CV_VOCT = 2, PITCH_CV_MODES };

// Voice > Macro Osc > Source: what the voice plays (synth plan, 2026-12)
enum { VOICE_SOURCE_SAMPLE = 0, VOICE_SOURCE_MACRO_OSC = 1, VOICE_SOURCE_WORM = 2, VOICE_SOURCE_LINK = 3, VOICE_SOURCES };

// Voice > Macro Osc: its source and the Macro Osc's settings (percentages 0..100)
typedef struct
{
    uint8_t source;         // VOICE_SOURCE_SAMPLE, _MACRO_OSC, _WORM, _LINK
    uint8_t model;          // 0 .. MACRO_OSC_MODELS-1 (macro_osc.h)
    uint8_t harmonics;
    uint8_t timbre;
    uint8_t morph;
    uint8_t decay;
    uint8_t lpg_colour;
    bool lpg;               // its low-pass gate struck by each trigger
    bool aux;               // its AUX output on the right (OUT on the left); off: mono, cheaper
} macro_osc_data_t;

// Voice > Source: the WORM's settings.
#define WORM_SPEED_NORMAL 60    // speed: 20 steps an octave, from 1/8 (0) to 4 times (100)
typedef struct
{
    uint8_t mode;           // 0 .. WORM_MODES-1 (worm.h)
    uint8_t x, y, z;        // 0..100: what they do depends on the mode
    uint8_t speed;          // 0..100
    uint8_t once;           // the phrase one time a trigger, 0: again and again
    uint32_t extras;        // its text and values (worm_extras_set)
} worm_data_t;

typedef struct 
{
    uint8_t pitch_cv_active;    // PITCH_CV_OFF, _SEMITONES, _VOCT
    bool trig_mode_latch;
    uint8_t volume;         
    uint8_t pitch;          
    int16_t pan;             //Range -100/100
    uint16_t dist_drive;    // 0 to DIST_DRIVE_MAX (dist_gain)
    uint8_t dist_type;      // DIST_OFF, _SOFT, ... (distortion.h)
    bool dist_level;        // Keep Level: the drive changes the tone, not the loudness
    uint8_t dist_bits;      // Crush's Bits: 0 with Drive, else 1 to DIST_BITS_MAX
    bool dist_snap;         // Crush's Snap
    uint8_t dist_mix;       // Mix: 0 clean to 100 all distorted
    int16_t playback_speed;  //Range -100/100
    uint8_t delay_send;
    filter_data_t filter;
    play_state_data_t play_state;
    macro_osc_data_t macro;     // (and the voice's source)
    worm_data_t worm;
} param_data_t;
