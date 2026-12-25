#include "esp_attr.h"
#include "modulation.h"
#include "vfilter.h"
#include "adsr.h"
#include "audio_luts.h"

void init_ui_params(ui_param_holder_t* params){
    params->delay_send = 0.0f;
    params->dist_step = 0.0f;
    params->dist_level = false;
    params->dist_bits = 0;
    params->dist_snap = false;
    params->filter_type = VF_LP;
    params->filter_slope24 = false;
    params->filter_hz = 1000.0f;
    params->filter_res = 0.0f;
    params->filter_width = 1.0f;
    params->filter_morph = 0.0f;
    params->filter_track = 0.0f;
    params->pan = 0.0f;
    params->is_pitch_cv_active = false;
    params->is_pitch_cv_quantized = true;
    params->dist_type = 0;
    params->playback_speed = 1;
    params->forward = true;
    params->volume = 1.0f;
    params->pitch = 12;
    params->attack_time = 44100.0f;
    params->decay_time = 22050.0f;
    params->release_time = 88200.0f;
    params->sustain_level = 0.7f;
    params->sample_start = 0;
    params->loop_start = 0;
    params->loop_end = 0;
    params->mode = SINGLE;
}

// the menu's direction (update_direction in audio.c turns the voice round)
// (no loops of samples in these: for size, IRAM is nearly full)
#define OS __attribute__((optimize("Os")))
OS IRAM_ATTR void parse_play_direction(QueueHandle_t* queue, ui_param_holder_t* ui_params){
    bool dir;
    if(queue_poll(*queue, &dir)) ui_params->forward = dir;
}


OS IRAM_ATTR bool parse_voice_param_data(QueueHandle_t* queue, voice_t* voice, ui_param_holder_t* ui_params, param_data_t* params){
    if(!queue_poll(*queue, params)) return false;
    {
            
            //Scale fixed params appropriately
            ui_params->volume = params->volume * 0.01f;
            ui_params->is_pitch_cv_active = params->pitch_cv_active != PITCH_CV_OFF;
            ui_params->is_pitch_cv_quantized = params->pitch_cv_active != PITCH_CV_VOCT;
            ui_params->pitch = (int8_t)params->pitch;      // with Pitch CV: a transposition (12: none)
            if(!ui_params->is_pitch_cv_active){
                ui_params->playback_speed = params->pitch;
                voice->playback_engine.pitch_increment = pitch_lut_24[params->pitch];
                ui_params->playback_speed = fabsf(FixedToFloat_14(params->playback_speed));
                voice->playback_engine.pitch_increment *= ui_params->playback_speed;
            }
            ui_params->delay_send = params->delay_send*0.01f;

            // no envelope: full level at once, and a short release for what stops the sound
            const adsr_data_t *env = &params->adsr;
            ui_params->env_off = env->off;
            ui_params->attack_time = env->off ? 1 : env->attack;
            ui_params->decay_time = env->off ? 1 : env->decay;
            ui_params->sustain_level = env->off ? 100 : env->sustain;
            ui_params->release_time = env->off ? 5 : env->release;

            voice->adsr.attack_time = ui_params->attack_time * 44.1f;
            voice->adsr.decay_time = ui_params->decay_time * 44.1f;
            voice->adsr.sustain_level = ui_params->sustain_level * 0.01f;
            voice->adsr.release_time = ui_params->release_time * 44.1f;
            calculate_adsr_phase_increment(&voice->adsr);       // (heard at once, in the stage it is in)
            
            ui_params->dist_type = params->dist_type;
            ui_params->dist_step = params->dist_drive;
            ui_params->dist_level = params->dist_level;
            ui_params->dist_bits = params->dist_bits;
            ui_params->dist_snap = params->dist_snap;
            ui_params->pan = FixedToFloat_14(params->pan);



            voice->filter_on = params->filter.is_active;
            ui_params->filter_type = params->filter.type < VF_TYPES ? params->filter.type : VF_LP;
            ui_params->filter_slope24 = params->filter.slope24;
            ui_params->filter_hz = poti_vals[params->filter.cutoff < 512 ? params->filter.cutoff : 511];
            ui_params->filter_res = params->filter.res * 0.01f;
            ui_params->filter_width = params->filter.width * 0.1f;
            ui_params->filter_morph = params->filter.morph * 0.01f;
            ui_params->filter_track = params->filter.track * 0.01f;
     }
    return true;
}

OS IRAM_ATTR void parse_play_state_data(QueueHandle_t* queue, play_state_data_t* play_state_data, ui_param_holder_t* ui_params, TaskHandle_t* task_handle, voice_t* voice, audio_f_t* file, void (**play_modes)(void*,void*,void*), int vid){
    
    if(queue_poll(*queue, play_state_data))
    {
        
        uint32_t length = file->fsize;
        const uint32_t start_was = ui_params->sample_start, end_was = ui_params->loop_end;
                
        float tmp = (FixedToFloat_3(play_state_data->start) / (float) 100) * length;
        uint32_t temp_comp = tmp / 4;
        temp_comp *= 4;
        if(temp_comp != voice->playback_engine.sample_start || temp_comp != ui_params->sample_start)
        {

            ui_params->sample_start = temp_comp;
            voice->playback_engine.sample_start = temp_comp;
        }
                    
        tmp = (FixedToFloat_3(play_state_data->loop_start) / (float) 100) * length;
        temp_comp = tmp / 4;
        temp_comp *= 4;
        if(temp_comp != voice->playback_engine.loop_start || temp_comp != ui_params->loop_start)
        {
            ui_params->loop_start = temp_comp;
            voice->playback_engine.loop_start = temp_comp;
        }

        tmp = (FixedToFloat_3(play_state_data->loop_end) / (float) 100) * length;
        temp_comp = tmp / 4;
        temp_comp *= 4;
    
        if(temp_comp != voice->playback_engine.loop_end || temp_comp != ui_params->loop_end)
        {
            ui_params->loop_end = temp_comp;
            voice->playback_engine.loop_end = temp_comp;
        }
        // the sound's start (backwards: its end) moved: its first buffer again (BIT_VOICE_TRIG)
        if(ui_params->sample_start != start_was || ui_params->loop_end != end_was)
            xTaskNotify(*task_handle, 1 << vid, eSetBits);

        if((play_state_data->mode >= 0) && (play_state_data->mode <= SLICE)){
            voice->playback_engine.play_mode = play_modes[play_state_data->mode];
            ui_params->mode = play_state_data->mode;
            voice->playback_engine.mode = play_state_data->mode;
        }
        else
        {
            ESP_LOGE("Parse Playback Data", "Error, index of playmode data must be between 0 and 3");
        }

    }
}

