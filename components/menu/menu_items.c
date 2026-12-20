#include "menu_items.h"
#include "audio_types.h"

const char* toggle_items[] = {"OFF", "ON"};
const char* pitch_cv_items[] = {"OFF", "Semitones", "V/oct"};   // PITCH_CV_OFF, _SEMITONES, _VOCT
const int n_toggle_items = sizeof(toggle_items) / sizeof(toggle_items[0]);

const char* trig_items[] = {"Gate", "Latch"};
const int n_trig_items = sizeof(trig_items) / sizeof(trig_items[0]);

const char* main_menus[] = {"Play", "Slot", "Sample", "Rec", "Preset", "More"};
const int n_main_menus = sizeof(main_menus) / sizeof(main_menus[0]);

const char* record_menus[] = {"Record", "Source", "Start", "Threshold", "Format", "Max length", "Monitor", "Edit"};
const int n_record_menus = sizeof(record_menus) / sizeof(record_menus[0]);

const char* browse_menus[] = {"Tag", "ID", "Text", "User"};
const int n_browse_menus = sizeof(browse_menus) / sizeof(browse_menus[0]);

const char* play_menus[] = {"Voice 0", "Voice 1", "Effects", "CV Matrix"};
const int n_play_menus = sizeof(play_menus) / sizeof(play_menus[0]);

const char* effect_menus[] = {"Delay", "External In"};
const int n_effect_menus = sizeof(effect_menus) / sizeof(effect_menus[0]);

const char* voice_menus[] = {"Trig Type", "Volume", "Pan", "Pitch", "Pitch CV", "Playback Speed", "Distortion", "Drive", "Delay Send", "Filter", "ADSR", "Playmodes", "Macro Osc"};
const int n_voice_menus = sizeof(voice_menus) / sizeof(voice_menus[0]);

const char* externel_in_menus[] = {"EXTIN Active", "Volume", "Pan", "Delay Send"};
const int n_externel_in_menus = sizeof(externel_in_menus) / sizeof(externel_in_menus[0]);

const char* macro_menus[] = {"Source", "Model", "Harmonics", "Timbre", "Morph", "Decay", "LPG Colour", "LPG", "Aux"};
const char* aux_items[] = {"OFF", "Right"};     // Aux: off (mono) or on the right channel
const int n_macro_menus = sizeof(macro_menus) / sizeof(macro_menus[0]);
const char* source_items[] = {"Sample", "Macro Osc"};
const char* filter_menus[] = {"Filter Active", "Base" , "Width", "Q"};
const int n_filter_menus = sizeof(filter_menus) / sizeof(filter_menus[0]);

const char* adsr_menus[] = {"Attack", "Decay", "Sustain", "Release"};
const int n_adsr_menus = sizeof(adsr_menus) / sizeof(adsr_menus[0]);

const char* playmode_menus[] = {"Mode", "Start", "Loop Start", "Loop End", "Loop Position"};
const char* playmode_modes[] = {"Single Shot", "Loop", "Ping Pong", "Slice"};   // audio_types.h order
const int n_playmode_menus = sizeof(playmode_menus) / sizeof(playmode_menus[0]);
const int n_play_modes = sizeof(playmode_modes) / sizeof(playmode_modes[0]);

const char* delay_menus[] = {"Delay Active", "Delay Mode", "Delay Time", "Delay Pan", "Delay Feedback", "Delay Volume"};
const int n_delay_menus = sizeof(delay_menus) / sizeof(delay_menus[0]);

const char* delay_mode_items[] = {"Stereo", "Ping Pong"};
const int n_delay_mode_items = sizeof(toggle_items) / sizeof(toggle_items[0]);

const char* cv_matrix_items[] = {"SOURCE", "AMOUNT", "DESTINATION"};
const int n_cv_matrix_items = sizeof(cv_matrix_items) / sizeof(cv_matrix_items[0]);

const char* matrix_parameter_items[] = {"None","V0 Volume", "V0 Pan", "V0 Pitch", "V0 PB Speed", "V0 Dist Drive", "V0 Dly Send", "V0 F. Base", "V0 F. Width", "V0 F. Q", "V0 Attack", 
                                                "V0 Decay", "V0 Sustain", "V0 Release", "V0 Start", "V0 Loop Start", "V0 Loop End", "V1 Volume", "V1 Pan", "V1 Pitch", "V1 PB Speed",
                                                "V1 Dist Drive", "V1 Dly Send", "V1 F. Base", "V1 F. Width", "V1 F. Q", "V1 Attack", "V1 Decay", "V1 Sustain", "V1 Release", "V1 Start",
                                                "V1 Loop Start", "V1 Loop End", "Dly Time", "Dly Pan", "Dly Feedback", "Dly Volume",
                                                "V0 Slice", "V1 Slice",
                                                "V0 Harmonics", "V0 Timbre", "V0 Morph", "V0 MO Decay", "V0 Model",
                                                "V1 Harmonics", "V1 Timbre", "V1 Morph", "V1 MO Decay", "V1 Model"};   // matrix_param_t order
_Static_assert(sizeof(matrix_parameter_items) / sizeof(matrix_parameter_items[0]) == MTX_COUNT, "a name for every matrix destination");
const int n_matrix_parameters = sizeof(matrix_parameter_items) / sizeof(matrix_parameter_items[0]);

const char* preset_menus[] = {"Presets", "Banks"};
const int n_preset_menus = sizeof(preset_menus) / sizeof(preset_menus[0]);

const char* preset_choices[] = {"Load", "Save", "New", "Delete", "Reset"};
const int n_preset_choices = sizeof(preset_choices) / sizeof(preset_choices[0]);

const char* bank_choices[] = {"Load", "New", "Delete"};
const int n_bank_choices = sizeof(bank_choices) / sizeof(bank_choices[0]);

const char* choices[] = {"Actually No:(", "Totally Sure!"};
const int n_choices = sizeof(choices) / sizeof(choices[0]);

const char* more_menus[] = {"Settings", "Calibrate CV", "About"};
const int n_more_menus = sizeof(more_menus) / sizeof(more_menus[0]);

const char* slot_menus[] = {"Freesound", "User"};
const int n_slot_menus = sizeof(slot_menus) / sizeof(slot_menus[0]);

const char* settings_menus[] = {"SSID", "Password", "Api Key", "Timezone", "Screensaver"};
const int n_settings_menus = sizeof(settings_menus) / sizeof(settings_menus[0]);