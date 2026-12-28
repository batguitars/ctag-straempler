#include "menu_items.h"
#include "audio_types.h"

const char *const toggle_items[] = {"Off", "On"};
const char *const pitch_cv_items[] = {"Off", "Semitones", "V/oct"};   // PITCH_CV_OFF, _SEMITONES, _VOCT
const char *const dist_items[] = {"Off", "Soft", "Warm", "Fold", "Crush"};   // DIST_OFF, ...
const int n_toggle_items = sizeof(toggle_items) / sizeof(toggle_items[0]);

const char *const trig_items[] = {"Hold", "On/off"};    // plays while the trigger is high; or one starts, the next stops
const int n_trig_items = sizeof(trig_items) / sizeof(trig_items[0]);

const char *const main_menus[] = {"Play", "Get", "Rec", "Tape", "Preset", "More"};
const int n_main_menus = sizeof(main_menus) / sizeof(main_menus[0]);

const char *const record_menus[] = {"Record", "Source", "Start", "Threshold", "Format", "Max length", "Then", "Monitor", "Edit"};
const int n_record_menus = sizeof(record_menus) / sizeof(record_menus[0]);

const char *const browse_menus[] = {"Tag", "ID", "Text", "Upload"};
const int n_browse_menus = sizeof(browse_menus) / sizeof(browse_menus[0]);

const char *const play_menus[] = {"Voice 1", "Voice 2", "Effects", "Tempo", "LFOs", "Envelopes", "CV Matrix"};
const int n_play_menus = sizeof(play_menus) / sizeof(play_menus[0]);

const char *const effect_menus[] = {"Delay", "External In", "Reverb", "Compressor", "Chorus"};
const int n_effect_menus = sizeof(effect_menus) / sizeof(effect_menus[0]);

const char *const voice_menus[] = {"Volume", "Pan", "Pitch", "Pitch CV", "Speed", "Delay Send", "Reverb Send", "Chorus Send", "Trigger", "Source", "Filter", "Envelope", "Distortion"};
const int n_voice_menus = sizeof(voice_menus) / sizeof(voice_menus[0]);

const char *const externel_in_menus[] = {"External In", "Volume", "Pan", "Delay Send", "Reverb Send", "Chorus Send"};
const int n_externel_in_menus = sizeof(externel_in_menus) / sizeof(externel_in_menus[0]);
const char *const reverb_menus[] = {"Reverb", "Level", "Time", "Damping", "Diffusion", "V1 Send", "V2 Send", "In Send"};
const int n_reverb_menus = sizeof(reverb_menus) / sizeof(reverb_menus[0]);

const char *const macro_menus[] = {"Source", "Model", "Harmonics", "Timbre", "Morph", "Decay", "Gate Colour", "Low-pass Gate", "Aux"};
const char *const aux_items[] = {"Off", "Right"};     // Aux: off (mono) or on the right channel
const int n_macro_menus = sizeof(macro_menus) / sizeof(macro_menus[0]);
const char *worm_menus[] = {"Source", "Mode", "X", "Y", "Z", "Speed", "Text", "Play"};    // the page with the WORM (X, Y, Z, Text: wormRows)
const char *const worm_play_items[] = {"Loop", "Once"};
const int n_worm_menus = sizeof(worm_menus) / sizeof(worm_menus[0]);
const char *const source_items[] = {"Sample", "Macro Osc", "WORM", "Link"};
const char *const link_menus[] = {"Source", "Sound from", "Delay"};     // the page with Link (menu_link.c)
const int n_link_menus = sizeof(link_menus) / sizeof(link_menus[0]);
const char *const distortion_menus[] = {"Type", "Drive", "Mix", "Keep Level", "Bits", "Snap"};
const int n_distortion_menus = sizeof(distortion_menus) / sizeof(distortion_menus[0]);
// row 4 is Slope, Width or Morph by the type (filter_shape_label)
const char *filter_menus[] = {"Filter", "Type", "Cutoff", "Resonance", "Slope", "Track"};
const char *const filter_type_items[] = {"Low-pass", "High-pass", "Band-pass", "Notch", "Morph"};   // VF_LP, ...
const int n_filter_menus = sizeof(filter_menus) / sizeof(filter_menus[0]);

const char *const adsr_menus[] = {"Attack", "Decay", "Sustain", "Release", "Trigger", "Moves"};
const int n_adsr_menus = sizeof(adsr_menus) / sizeof(adsr_menus[0]);

const char *const playmode_menus[] = {"Source", "Sound", "Mode", "Start", "Loop Start", "Loop End", "Loop Position"};
// (Voice > Source's rows with a sample)
const char *const playmode_modes[] = {"Single Shot", "Loop", "Ping Pong", "Slice"};   // audio_types.h order
const int n_playmode_menus = sizeof(playmode_menus) / sizeof(playmode_menus[0]);
const int n_play_modes = sizeof(playmode_modes) / sizeof(playmode_modes[0]);

const char *const delay_menus[] = {"Delay", "Mode", "Time", "Note", "Pan", "Feedback", "Level", "V1 Send", "V2 Send", "In Send"};
const int n_delay_menus = sizeof(delay_menus) / sizeof(delay_menus[0]);

const char *const tempo_menus[] = {"BPM", "Tap", "Clock", "Pulses a Beat", "Link"};
const int n_tempo_menus = sizeof(tempo_menus) / sizeof(tempo_menus[0]);
const char *const lfo_menus[] = {"Shape", "Width", "Range", "Speed by", "Speed", "Phase", "Probability", "Restart", "Level", "Moves"};
const int n_lfo_menus = sizeof(lfo_menus) / sizeof(lfo_menus[0]);
const char *const delay_mode_items[] = {"Stereo", "Ping Pong"};
const int n_delay_mode_items = sizeof(toggle_items) / sizeof(toggle_items[0]);

const char *const cv_matrix_items[] = {"SOURCE", "AMOUNT", "DESTINATION"};
const int n_cv_matrix_items = sizeof(cv_matrix_items) / sizeof(cv_matrix_items[0]);

// matrix_param_t's order. Voices are 1 and 2 on the screen, 0 and 1 in the code and the files.
const char *const matrix_parameter_items[] = {
    "None",
    "V1 Volume", "V1 Pan", "V1 Pitch", "V1 Speed", "V1 Drive", "V1 Delay Send", "V1 Cutoff", "V1 Flt Width",
    "V1 Resonance", "Env 1 Attack", "Env 1 Decay", "Env 1 Sustain", "Env 1 Release", "V1 Start", "V1 Loop Start", "V1 Loop End",
    "V2 Volume", "V2 Pan", "V2 Pitch", "V2 Speed", "V2 Drive", "V2 Delay Send", "V2 Cutoff", "V2 Flt Width",
    "V2 Resonance", "Env 2 Attack", "Env 2 Decay", "Env 2 Sustain", "Env 2 Release", "V2 Start", "V2 Loop Start", "V2 Loop End",
    "Delay Time", "Delay Pan", "Dly Feedback", "Delay Level",
    "V1 Slice", "V2 Slice",
    "V1 Harmonics", "V1 Timbre", "V1 Morph", "V1 Osc Decay", "V1 Model",
    "V2 Harmonics", "V2 Timbre", "V2 Morph", "V2 Osc Decay", "V2 Model",
    "V1 Flt Morph", "V1 Flt V/oct", "V2 Flt Morph", "V2 Flt V/oct",
    "V1 WORM Mode", "V1 WORM X", "V1 WORM Y", "V1 WORM Z", "V1 WORM Speed",
    "V2 WORM Mode", "V2 WORM X", "V2 WORM Y", "V2 WORM Z", "V2 WORM Speed",
    "Tempo Clock",
    "V1 Trigger", "V2 Trigger",
    "Env 1 Trigger", "Env 2 Trigger", "Env 3 Trigger", "Env 4 Trigger",
    "Env 3 Attack", "Env 3 Decay", "Env 3 Sustain", "Env 3 Release",
    "Env 4 Attack", "Env 4 Decay", "Env 4 Sustain", "Env 4 Release",
    "LFO 1 Level", "LFO 1 Speed", "LFO 1 Width", "LFO 1 Probab.",
    "LFO 2 Level", "LFO 2 Speed", "LFO 2 Width", "LFO 2 Probab.",
    "LFO 3 Level", "LFO 3 Speed", "LFO 3 Width", "LFO 3 Probab.",
    "LFO 4 Level", "LFO 4 Speed", "LFO 4 Width", "LFO 4 Probab.",
    "LFO 5 Level", "LFO 5 Speed", "LFO 5 Width", "LFO 5 Probab.",
    "LFO 6 Level", "LFO 6 Speed", "LFO 6 Width", "LFO 6 Probab.",
    "LFO 7 Level", "LFO 7 Speed", "LFO 7 Width", "LFO 7 Probab.",
    "LFO 8 Level", "LFO 8 Speed", "LFO 8 Width", "LFO 8 Probab.",
    "Tape Play", "Tape Rec", "Tape Next", "Tape Previous", "Track 1 Level", "Track 2 Level", "Track 3 Level", "Track 4 Level",
};
_Static_assert(sizeof(matrix_parameter_items) / sizeof(matrix_parameter_items[0]) == MTX_COUNT, "a name for every matrix destination");
const int n_matrix_parameters = sizeof(matrix_parameter_items) / sizeof(matrix_parameter_items[0]);

const char *const preset_menus[] = {"Presets", "Banks"};
const int n_preset_menus = sizeof(preset_menus) / sizeof(preset_menus[0]);

const char *const preset_choices[] = {"Load", "Save", "New", "Delete", "Reset"};
const int n_preset_choices = sizeof(preset_choices) / sizeof(preset_choices[0]);

const char *const bank_choices[] = {"Load", "New", "Delete"};
const int n_bank_choices = sizeof(bank_choices) / sizeof(bank_choices[0]);

const char *const choices[] = {"Actually No:(", "Totally Sure!"};
const int n_choices = sizeof(choices) / sizeof(choices[0]);

const char *const more_menus[] = {"Settings", "Calibrate CV", "About"};
const int n_more_menus = sizeof(more_menus) / sizeof(more_menus[0]);

const char *const slot_menus[] = {"Freesound", "My sounds"};
const int n_slot_menus = sizeof(slot_menus) / sizeof(slot_menus[0]);

const char *const settings_menus[] = {"WiFi name", "WiFi password", "API Key", "Timezone", "Screensaver", "Long Press", "Preview", "Swap CV 6/7", "Voice Start"};
const int n_settings_menus = sizeof(settings_menus) / sizeof(settings_menus[0]);