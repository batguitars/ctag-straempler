#pragma once


// has to start counting at 1, return id 0 from callback results in remaining in same menu
typedef enum{
    M_MAIN = 0x01,
    M_PLAY,
    M_SLOT_TYPESELECT,
    M_SLOT_FILEBROWSER,
    M_SLOT_DECODING,
    M_SLOT_USER,
    M_BROWSE,
    M_BROWSE_TAG,
    M_BROWSE_TAG_RESULTS,
    M_BROWSE_SEARCH,
    M_BROWSE_ID,
    M_BROWSE_ID_RESULT,
    M_BROWSE_USER,
    M_MORE,
    M_SETTINGS,
    M_SETTINGS_INPUT,
    M_ABOUT,
    M_VOICE,
    M_VOICE0,
    M_VOICE1,
    M_EXTERNAL_IN,
    M_EFFECTS,
    M_CV_MATRIX,
    M_DELAY,
    M_REVERB,
    M_FILTER,
    M_DISTORTION,
    M_ADSR,                 // one of the envelopes
    M_PRESET,
    M_PRESET_P,
    M_PRESET_B,
    M_PRESET_LOAD,
    M_PRESET_STORE,
    M_PRESET_NEW,
    M_PRESET_RESET,
    M_PRESET_DELETE,
    M_PRESET_BANK_LOAD,
    M_PRESET_BANK_NEW,
    M_PRESET_BANK_DELETE,
    M_RECORD,
    M_REC_FILES,
    M_REC_COPY,
    M_WAVE,
    M_REC_RENAME,
    M_REC_KIT,
    M_CV_CAL,
    M_MACRO_OSC,
    M_WORM_TEXT,
    M_WORM_VALUES,
    M_SETTINGS_WIFI,
    M_GAME,                 // the easter egg (components/game)
    M_LIVE,                 // the main screen, held: presets and the voices' main values
    M_TEMPO,                // Play > Tempo
    M_LFOS,                 // Play > LFOs: the list
    M_LFO,                  // one of them
    M_ENVS,                 // Play > Envelopes: the list
    M_TAPE,                 // the tape (menu_tape.c)
    M_TAPE_SETUP,
    M_TAPE_LIST,
    M_TAPE_NAME,
    M_LINK,                 // Play > Tempo > Link (menu_link.c)
    M_TAPE_MIXER,           // Tape > Set > Mixer
    M_COMPRESSOR,           // Play > Effects > Compressor
    M_CHORUS                // Play > Effects > Chorus
} menu_ids_t;

typedef enum{
    SID_TRIG_TYPE,
    SID_VOLUME,
    SID_PAN,
    SID_PITCH,
    SID_PITCH_CV_ACTIVE,
    SID_PBSPEED,
    SID_DIST_ACTIVE,
    SID_DIST,
    SID_DIST_LEVEL,
    SID_DELAY_SEND,
    SID_DELAY_ACTIVE, 
    SID_DELAY_MODE,
    SID_DELAY_TIME,
    SID_DELAY_PAN,
    SID_DELAY_FEEDBACK,
    SID_DELAY_VOLUME,
    SID_FILTER_ACTIVE,
    SID_BASE,               // the filter's Cutoff
    SID_WIDTH,
    SID_Q,                  // the filter's Resonance
    SID_FLT_TYPE,
    SID_FLT_SLOPE,
    SID_FLT_MORPH,
    SID_FLT_TRACK,
    SID_ATTACK,
    SID_DECAY,
    SID_SUSTAIN,
    SID_RELEASE,
    SID_MODE,
    SID_START,
    SID_LSTART,
    SID_LEND,
    SID_LPOSITION,
    SID_EXTIN_ACTIVE,
    SID_EXTIN_VOLUME,
    SID_EXTIN_PAN,
    SID_EXTIN_DELAY_SEND, 
    SID_WIFI_SSID,
    SID_WIFI_PASSWD,
    SID_APIKEY,
    SID_TIMEZONE,
    SID_SCREENSAVER,
    SID_LONG_PRESS,
    SID_SWAP_CV67,
    SID_VOICE_START,        // Settings > Voice Start
    SID_REVERB_SEND,        // a voice's or External In's (in effectData.reverb)
    SID_CHORUS_SEND,        // the same of effectData.chorus
    SID_DELAY_NOTE,         // Effects > Delay > Note
    SID_TEMPO,              // Play > Tempo > BPM
    SID_LFO_HZ,             // Play > LFOs > Speed
    SID_LFO_PHASE,
    SID_LFO_PERCENT,        // Width, Probability
    SID_DELAY_SENDS,        // Effects > Delay: V1, V2 and In Send
    SID_SOURCE,             // Voice > Source: its rows in order (the Macro Osc's)
    SID_MO_MODEL,
    SID_MO_HARMONICS,
    SID_MO_TIMBRE,
    SID_MO_MORPH,
    SID_MO_DECAY,
    SID_MO_LPG_COLOUR,
    SID_MO_LPG,
    SID_MO_AUX,
    SID_MTX_AMOUNT,         // CV Matrix: a row's amount (for encoderSteps)
    SID_PREVIEW,            // Settings > Preview: turning in Slot's sound lists plays the sound
    SID_DIST_BITS,          // Distortion > Bits (Crush)
    SID_DIST_SNAP,          // Distortion > Snap (Crush)
    SID_DIST_MIX,           // Distortion > Mix
    SID_REVERB,             // Effects > Reverb: its values (0 to 100, for encoderSteps)
    SID_WORM_MODE,          // Voice > Source with the WORM: its rows after Source, in order
    SID_WORM_X,
    SID_WORM_Y,
    SID_WORM_Z,
    SID_WORM_SPEED,
    SID_WORM_TEXT,          // (or its values: what the mode has)
    SID_WORM_ONCE,          // Play: Loop or Once
    SID_TAPE_MOVE,          // Tape (for encoderSteps)
    SID_TAPE_LEVEL,
    SID_TAPE_PAN
} submenu_ids_t;

typedef enum{
    PRINT_ALL = 0xFF,
    PRINT_FAST,
    PRINT_CLEAR,
    PRINT_UPPER,
    PRINT_NORM
} print_ids_t;

typedef struct{
    int x;
    int y; 
}p2d_t;
