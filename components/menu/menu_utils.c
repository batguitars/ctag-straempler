#include "vfilter.h"
#include "distortion.h"
#include "menu_utils.h"
#include "menu_config.h"
#include "macro_osc.h"
#include "worm.h"

#define ENC_FAST_US 45000       // clicks closer than this are turning fast (as Drive had it)
#define ENC_FASTER_CLICKS 10    // this many fast clicks in a row: the step doubles

// a fast click's step, in the value's single steps: about 1/50 to 1/100 of its range
static int encoderFastStep(int sid){
    switch(sid){
        case SID_PBSPEED: return 20;            // 2048 steps
        case SID_DELAY_TIME: return 10;         // 750
        case SID_BASE: return 8;                // 511
        case SID_WORM_MODE: return 2;           // 64
        case SID_WIDTH: return 2;               // 80
        case SID_START: case SID_LSTART: case SID_LEND: case SID_LPOSITION: return 8;  // 800
        case SID_ATTACK: case SID_DECAY: case SID_RELEASE: return 5;   // 255
        case SID_DIST: return 5;                // 410
        case SID_VOLUME: case SID_DELAY_VOLUME: case SID_EXTIN_VOLUME: return 4;   // 200
        case SID_PAN: case SID_EXTIN_PAN: return 4;     // 256
        case SID_MTX_AMOUNT: return 4;          // 200
        case SID_DELAY_PAN: return 2;           // 128
        case SID_TEMPO: return 4;               // 280
        case SID_LFO_HZ: return 4;              // 230
        case SID_TAPE_MOVE: case SID_TAPE_LEVEL: case SID_TAPE_PAN: return 4;  // (beats: a bar)
        case SID_LFO_PERCENT: return 3;         // 100
        case SID_LFO_PHASE: return 3;           // 72: 15 degrees
        case SID_SUSTAIN: case SID_DELAY_SEND: case SID_DELAY_FEEDBACK: case SID_EXTIN_DELAY_SEND:
        case SID_MO_HARMONICS: case SID_MO_TIMBRE: case SID_MO_MORPH: case SID_MO_DECAY:
        case SID_WORM_X: case SID_WORM_Y: case SID_WORM_Z: case SID_WORM_SPEED:
        case SID_MO_LPG_COLOUR: case SID_REVERB: case SID_REVERB_SEND: case SID_DELAY_SENDS: case SID_Q: case SID_FLT_MORPH: case SID_FLT_TRACK:
            return 3;                           // 100
        default: return 1;                      // switches, lists, Pitch (semitones)
    }
}

static uint32_t click_us;
void encoderClick(uint32_t at_us){ click_us = at_us; }

int encoderSteps(int sid){
    static uint32_t last_us = 0;
    static int last_sid = -1, run = 0;
    const uint32_t now = click_us;
    const int fast = sid == last_sid && now - last_us < ENC_FAST_US;
    last_us = now;
    last_sid = sid;
    run = fast ? run + 1 : 0;
    if(!fast) return 1;
    const int step = encoderFastStep(sid);
    return run >= ENC_FASTER_CLICKS ? 2 * step : step;
}

void incParamValue(param_data_t* data, int index, int vid, bool* pbs_state, matrix_ui_row_t* matrix, QueueHandle_t handle){
    switch (index)
    {
        case SID_TRIG_TYPE:
            data->trig_mode_latch ^= true;
            break;
        case SID_VOLUME:
            if((data->volume + 1) >= 200){
                data->volume = 200;
            }else{
                data->volume += 1;
            }
            //ESP_LOGI("UI","Incremented volume %u", data->volume);
            break;
        case SID_PAN:
            if((data->pan + 128) >= 16384){ // 16384 is +1.0
                data->pan = 16384;
            }else{
                data->pan += 128; 
            }
            //ESP_LOGI("UI","Incremented pan %d", data->pan);
            break;
        case SID_PITCH:
            if((data->pitch + 1) >= 24){
                data->pitch = 24;
            }else{
                data->pitch += 1;
            }
            //ESP_LOGI("UI","Incremented volupitchme %u", data->pitch);
            break;
        case SID_PITCH_CV_ACTIVE:
            // Off, Semitones, V/oct; the matrix row (CV 1/2 to the pitch) follows
            if(data->pitch_cv_active < PITCH_CV_VOCT) data->pitch_cv_active++;
            matrix[vid ? 1 : 0].amt = data->pitch_cv_active != PITCH_CV_OFF ? 100 : 0;
            break;
        case SID_PBSPEED:
            if((data->playback_speed + 16) >= 16384){
                data->playback_speed = 16384;
            }else{
                data->playback_speed += 16;
                if(data->playback_speed > 1 && ((*pbs_state) == 0)){
                    *pbs_state = 1;
                    xQueueOverwrite(handle, (void*) pbs_state);   // never wait on the audio task
                }
            }
            break;    
        case SID_DIST_ACTIVE:
            if(data->dist_type < DIST_TYPES - 1) data->dist_type++;
            break;
        case SID_DIST_LEVEL:
            data->dist_level = !data->dist_level;
            break;
        case SID_DIST_BITS:     // more bits: 1, 2 ... 16, then with Drive
            if(data->dist_bits >= DIST_BITS_MAX) data->dist_bits = 0;
            else if(data->dist_bits > 0) data->dist_bits++;
            break;
        case SID_DIST_SNAP:
            data->dist_snap = !data->dist_snap;
            break;
        case SID_DIST:
            if((data->dist_drive + 1) >= DIST_DRIVE_MAX){
                data->dist_drive = DIST_DRIVE_MAX;
            }else{
                data->dist_drive += 1;
            }
            //ESP_LOGI("UI","Incremented dist_drive %u", data->dist_drive);
            break;
        case SID_DELAY_SEND:
            if((data->delay_send + 1) >= 100){       
                data->delay_send = 100;
            }else{
                data->delay_send += 1;
            }
            break;
        default:
            break;
    }
}

void decParamValue(param_data_t* data, int index, int vid, bool* pbs_state, matrix_ui_row_t* matrix, QueueHandle_t handle){
    switch (index)
    {
        case SID_TRIG_TYPE:
            data->trig_mode_latch ^= true;
            break;
        case SID_VOLUME:
            if((data->volume - 1) <= 0){
                data->volume = 0;
            }else{
                data->volume -= 1;
            }
            //ESP_LOGI("UI","Decremented volume %u", data->volume);
            break;
        case SID_PAN:
            if((data->pan - 128) <= -16384){ // -16384 is -1.0
                data->pan = -16384;
            }else{
                data->pan -= 128;
            }
            //ESP_LOGI("UI","Decremented pan %d", data->pan);
            break;
        case SID_PITCH:
            if((data->pitch - 1) <= 0){
                data->pitch = 0;
            }else{
                data->pitch -= 1;
            }
            //ESP_LOGI("UI","Decremented pitch %u", data->pitch);
            break;
        case SID_PITCH_CV_ACTIVE:
            if(data->pitch_cv_active > PITCH_CV_OFF) data->pitch_cv_active--;
            matrix[vid ? 1 : 0].amt = data->pitch_cv_active != PITCH_CV_OFF ? 100 : 0;
            break;
        case SID_PBSPEED:
            if((data->playback_speed - 16) <= -16384){
                data->playback_speed = -16384;
            }else{
                data->playback_speed -= 16;
                if(data->playback_speed < 0 && ((*pbs_state) == 1)){
                    *pbs_state = 0;
                    xQueueOverwrite(handle, (void*) pbs_state);   // never wait on the audio task
                }
            }
            break;    
        case SID_DIST_ACTIVE:
            if(data->dist_type > DIST_OFF) data->dist_type--;
            break;
        case SID_DIST_LEVEL:
            data->dist_level = !data->dist_level;
            break;
        case SID_DIST_BITS:     // fewer: with Drive, 16, 15 ... 1
            if(data->dist_bits == 0) data->dist_bits = DIST_BITS_MAX;
            else if(data->dist_bits > 1) data->dist_bits--;
            break;
        case SID_DIST_SNAP:
            data->dist_snap = !data->dist_snap;
            break;
        case SID_DIST:
            if((data->dist_drive -1) <=  0){       
                data->dist_drive = 0;
            }else{
                data->dist_drive -= 1;
            }
            //ESP_LOGI("UI","Decremented distortion %u", data->dist_drive);
            break;
        case SID_DELAY_SEND:
            if((data->delay_send - 1) <= 0){
                data->delay_send = 0;
            }else{
                data->delay_send -= 1;
            }
            break;
        default:
            break;
    }
}

// Voice > Macro Osc: one step up (dir 1) or down (-1); the percentages 0-100
void stepMacroValue(macro_osc_data_t* data, int index, int dir){
    uint8_t *pct = NULL;
    switch (index)
    {
        case SID_SOURCE:
            if(dir > 0 && data->source + 1 < VOICE_SOURCES) data->source++;
            if(dir < 0 && data->source > 0) data->source--;
            return;
        case SID_MO_MODEL:
            if(dir > 0 && data->model + 1 < MACRO_OSC_MODELS) data->model++;
            if(dir < 0 && data->model > 0) data->model--;
            return;
        case SID_MO_LPG:
            data->lpg = !data->lpg;
            return;
        case SID_MO_AUX:
            data->aux = !data->aux;
            return;
        case SID_MO_HARMONICS: pct = &data->harmonics; break;
        case SID_MO_TIMBRE: pct = &data->timbre; break;
        case SID_MO_MORPH: pct = &data->morph; break;
        case SID_MO_DECAY: pct = &data->decay; break;
        case SID_MO_LPG_COLOUR: pct = &data->lpg_colour; break;
        default:
            return;
    }
    if(dir > 0 && *pct < 100) (*pct)++;
    if(dir < 0 && *pct > 0) (*pct)--;
}

void stepWormValue(worm_data_t* data, int index, int dir){
    if(index == SID_WORM_ONCE){
        data->once = !data->once;
        return;
    }
    uint8_t *v = index == SID_WORM_MODE ? &data->mode : index == SID_WORM_X ? &data->x : index == SID_WORM_Y ? &data->y :
                 index == SID_WORM_Z ? &data->z : index == SID_WORM_SPEED ? &data->speed : NULL;
    if(!v) return;
    const int top = index == SID_WORM_MODE ? WORM_MODES - 1 : 100, n = *v + dir;
    if(n >= 0 && n <= top) *v = n;
}

void incADSRValue(adsr_data_t* data, uint16_t* adsrIndex, int index){
    switch (index)
    {
        case SID_ATTACK:
            if(adsrIndex[0] >= 255){
                adsrIndex[0] = 255;
                data->attack = msLut[adsrIndex[0]];
            }else{
                adsrIndex[0] += 1;
                data->attack = msLut[adsrIndex[0]];
                
            }
            // ESP_LOGI("UI","Incremented attack %u", data->attack);       
            break;
        case SID_DECAY:
            if(adsrIndex[1] >= 255){
                adsrIndex[1] = 255;
                data->decay = msLut[adsrIndex[1]];
            }else{
                adsrIndex[1] += 1;
                data->decay = msLut[adsrIndex[1]];
            }
            // ESP_LOGI("UI","Incremented decay %u", data->decay);         
            break;
        case SID_SUSTAIN:
          if((data->sustain + 1) >= 100){       
                data->sustain = 100;
            }else{
                data->sustain += 1;
            }
            //ESP_LOGI("UI","Incremented sustain %u", data->sustain);
            break;    
        case SID_RELEASE:
            if(adsrIndex[2] >= 255){
                adsrIndex[2] = 255;
                data->release = msLut[adsrIndex[2]];
            }else{
                adsrIndex[2] += 1;
                data->release = msLut[adsrIndex[2]];
            }     
            
            break;    
        default:
            break;
    }
}

void decADSRValue(adsr_data_t* data, uint16_t* adsrIndex, int index){
    switch (index)
    {
        case SID_ATTACK:
            if(adsrIndex[0] <= 0){
                adsrIndex[0] = 0;
                data->attack = msLut[adsrIndex[0]];
            }else{
                adsrIndex[0]--;
                data->attack = msLut[adsrIndex[0]];
            }
            // ESP_LOGI("UI","Decremented attack %u", data->attack);
            break;
        case SID_DECAY:
            if(adsrIndex[1] <= 0){
                adsrIndex[1] = 0;
                data->decay = msLut[adsrIndex[1]];
            }else{
                adsrIndex[1]--;
                data->decay = msLut[adsrIndex[1]];
            }  
            // ESP_LOGI("UI","Decremented decay %u", data->decay);
            break;
        case SID_SUSTAIN:
            if((data->sustain - 1) <= 0){
                data->sustain = 0;
            }else{
                data->sustain -= 1;
            }
            // ESP_LOGI("UI","Decremented sustain %u", data->sustain);
            break;
        case SID_RELEASE:
            if(adsrIndex[2] <= 0){
                adsrIndex[2] = 0;
                data->release = msLut[adsrIndex[2]];
            }else{
                adsrIndex[2]--;
                data->release = msLut[adsrIndex[2]];
            }  
            break;    
        default:
            break;
    }
}

// one step of a filter setting (dir +1 or -1); the type and the switches go round
static void stepFilterValue(filter_data_t* data, int index, int dir){
#define STEP(v, lo, hi) do { int n = (int)(v) + dir; v = n < (lo) ? (lo) : n > (hi) ? (hi) : n; } while(0)
    switch (index)
    {
        case SID_FILTER_ACTIVE: data->is_active = !data->is_active; break;
        case SID_FLT_TYPE: data->type = (data->type + VF_TYPES + dir) % VF_TYPES; break;
        case SID_FLT_SLOPE: data->slope24 = !data->slope24; break;
        case SID_BASE: STEP(data->cutoff, 0, 511); break;
        case SID_Q: STEP(data->res, 0, 100); break;
        case SID_WIDTH: STEP(data->width, 1, FILTER_WIDTH_STEPS); break;
        case SID_FLT_MORPH: STEP(data->morph, 0, 100); break;
        case SID_FLT_TRACK: STEP(data->track, 0, 100); break;
        default: break;
    }
#undef STEP
}

void incFilterValue(filter_data_t* data, int index){ stepFilterValue(data, index, 1); }
void decFilterValue(filter_data_t* data, int index){ stepFilterValue(data, index, -1); }

void incPlaymodeValue(play_state_data_t* data, int index, QueueHandle_t mode_handle){
    switch (index)
    {
        case SID_MODE:
            switch(data->mode){
                case SINGLE:
                    data->mode = LOOP;
                    break;
                case LOOP:
                    data->mode = PIPO;
                    break;
                case PIPO:
                    data->mode = SLICE;
                    break;
                case SLICE:
                    data->mode = SINGLE;
                    data->loop_start = data->start;
                    data->loop_position = data->start;
                    break;
            }
            // ESP_LOGI("UI","Changed mode %d", data->mode);
            break;
        case SID_START:

            if(data->start < data->loop_end -8){
                if((data->start + 1) >= 800){
                    data->start = 800;
                }else{
                    data->start += 1;
                }

                if(data->mode == SINGLE){
                    //ESP_LOGI("UI", "DATA MODE SINGLE");
                    data->loop_start = data->start;
                    data->loop_position = data->start;
                }
            }

            // ESP_LOGI("UI","Incremented start %u", data->start);
            break;
        case SID_LSTART:
            if(data->loop_start < data->loop_end - 8){
                if((data->loop_start + 1) >= 800){
                    data->loop_start = 800;
                    data->loop_position = 800;
                }else{
                    data->loop_start += 1;
                    data->loop_position += 1;
                    data->loop_length--;
                }
                if(data->mode == SINGLE) data->start = data->loop_start;
            }
                
            // ESP_LOGI("UI","Incremented loop_start %u", data->loop_start);
            break;
        case SID_LEND:
            if((data->loop_end + 1) >= 800){
                data->loop_end = 800;
            }else{
                data->loop_end += 1;
                data->loop_length++;
            }
            
                
            
            // ESP_LOGI("UI","Incremented loop_end %u", data->loop_end);
            break;    
        case SID_LPOSITION:
            if(data->loop_end != 800){
                
                if((data->loop_position + 1) >= 800){
                    data->loop_position = 800;
                }else{
                    data->loop_position += 1;
                }
                data->loop_start = data->loop_position;
                if(data->mode == SINGLE){
                    data->start = data->loop_position;
                }

                if((data->loop_end + 1) >= 800){
                    data->loop_end = 800;
                    data->loop_length = data->loop_end - data->loop_start;
                }else{
                    data->loop_end += 1;
                }
            }
            break;
        default:
            break;
    }
    // xQueueSend(mode_handle, data, 0);
}

void decPlaymodeValue(play_state_data_t* data, int index, QueueHandle_t mode_handle){
    switch (index)
    {
        case SID_MODE:
            switch(data->mode){
                case SINGLE:
                    data->mode = SLICE;
                    break;
                case SLICE:
                    data->mode = PIPO;
                    break;
                case LOOP:
                    data->mode = SINGLE;
                    data->loop_start = data->start;
                    data->loop_position = data->start;
                    break;
                case PIPO:
                    data->mode = LOOP;
                    break;
            }
            
            // ESP_LOGI("UI","Changed mode %d", data->mode);
            break;
        case SID_START:
            if((data->start - 1) <= 0){
                data->start = 0;
            }else{
                data->start -= 1;
            }
            if(data->mode == SINGLE){
                data->loop_start = data->start;
                data->loop_position = data->start;
            }
            // ESP_LOGI("UI","Decremented start %u", data->start);
            break;
        case SID_LSTART:
            if((data->loop_start - 1) <= 0){
                data->loop_start = 0;
                data->loop_position = 0;
            }else{
                data->loop_start -= 1;
                data->loop_position -= 1;
                data->loop_length++;
            }
            if(data->mode == SINGLE){
                data->start = data->loop_start;
                data->loop_position = data->loop_start;
            }
            //ESP_LOGI("UI","Looplength %u", data->loop_length);
            break;
        case SID_LEND:
            if(data->loop_end > data->loop_start + 8 && data->loop_end > data->start + 8){
                if((data->loop_end - 1) <= 0){
                    data->loop_end = 0;
                }else{
                    data->loop_end -= 1;
                    data->loop_length--;
                }
            }
            
            // ESP_LOGI("UI","Decremented loop_end %u", data->loop_end);
            break;    
        case SID_LPOSITION:
            //Loop Position
            if(data->loop_start != 0 && data->loop_position != 0 && data->loop_end > data->start+ 8){
                if((data->loop_position - 1) <= 0){
                    data->loop_position = 0;
                }else{
                    data->loop_position -= 1;
                }

                data->loop_start = data->loop_position;
                if(data->mode == SINGLE){
                    data->start = data->loop_position;
                }
                if((data->loop_end - 1) <= 0){
                    data->loop_end = 0;
                }else{
                    data->loop_end -= 1;
                }
            }

            break;
        default:
            break;
    }
    // xQueueSend(mode_handle, data, 0);
}

// one step (dir 1 or -1) of a row's amount. Negative: the CV turned round; not for CV 1 and
// 2, which are Pitch CV's.
void stepItemAmount(matrix_ui_row_t* matrix, int source, int dir){
    if(matrix[source].dst == MTX_NONE || matrix[source].dst == MTX_CLOCK) return;     // (a clock has no amount)
    const int low = source < 2 ? 0 : -100, v = matrix[source].amt + dir;
    matrix[source].amt = v > 100 ? 100 : v < low ? low : v;
}

void incDelayValue(delay_data_t* delay, int index){
    switch(index){
        case SID_DELAY_ACTIVE:
            delay->is_active = !(delay->is_active);
            // ESP_LOGI("UI","Changed is_active %d", delay->is_active);
            break;
        case SID_DELAY_MODE:
            delay->mode = !(delay->mode);
            break;
        case SID_DELAY_TIME:
            if((delay->time + 2) >= 1500){
                delay->time = 1500;
            }else{
                delay->time += 2;
            }
            // ESP_LOGI("UI","Incremented delay_time_left %u", delay->delay_time_left);
            break;
        case SID_DELAY_PAN:
            if((delay->pan + 1) >= 128){   //Q1.7 128 = 1.0
                delay->pan = 128;
            }else{
                delay->pan += 1;
            }
            // ESP_LOGI("UI","Incremented delay_time_right %u", delay->delay_time_right);
            break;
        case SID_DELAY_FEEDBACK:
            if((delay->feedback + 1) >= 100){   
                delay->feedback = 100;
            }else{
                delay->feedback += 1;
            }
            // ESP_LOGI("UI","Incremented feedback %u", delay->feedback);
            break;
        case SID_DELAY_VOLUME:
            if((delay->volume + 1) >= 200){   //Q2.6 128 = 2.0
                delay->volume = 200;
            }else{
                delay->volume += 1;
            }
            // ESP_LOGI("UI","Incremented delay_volume %u", delay->delay_volume);
            break;
    }
}

void decDelayValue(delay_data_t* delay, int index){
        switch(index){
        case SID_DELAY_ACTIVE:
            delay->is_active = !(delay->is_active);
            // ESP_LOGI("UI","Changed is_active %d", delay->is_active);
            break;
        case SID_DELAY_MODE:
            delay->mode = !(delay->mode);
            break;
        case SID_DELAY_TIME:
            if((delay->time - 2) < 2){
                delay->time = 2;
            }else{
                delay->time -= 2;
            }
            // ESP_LOGI("UI","Decremented delay_time_left %u", delay->delay_time_left);
            break;
        case SID_DELAY_PAN:
            if((delay->pan - 1) < 0){
                delay->pan = 0;
            }else{
                delay->pan -= 1;   
            }
            // ESP_LOGI("UI","Decremented delay_time_right %u", delay->delay_time_right);
            break; 
        case SID_DELAY_FEEDBACK:
            if((delay->feedback - 1) < 0){
                delay->feedback = 0;
            }else{
                delay->feedback -= 1;   
            }
            // ESP_LOGI("UI","Decremented feedback %u", delay->feedback);
            break;
        case SID_DELAY_VOLUME:
            if((delay->volume - 1) < 0){
                delay->volume = 0;
            }else{
                delay->volume -= 1;
            }
            // ESP_LOGI("UI","Decremented delay_volume %u", delay->delay_volume);
            break;
    }
}

void incExtInValue(ext_in_data_t* extin, int index){
    switch(index){
        case SID_EXTIN_ACTIVE:
            extin->is_active = !(extin->is_active);
            break;
        case SID_EXTIN_PAN:
            if((extin->pan + 128) >= 16384){ // 16384 is +1.0
                extin->pan = 16384;
            }else{
                extin->pan += 128; 
            }
            break;
        case SID_EXTIN_DELAY_SEND:
            if((extin->delay_send + 1) >= 100){   
                extin->delay_send = 100;
            }else{
                extin->delay_send += 1;
            }
            break;
        case SID_EXTIN_VOLUME:
            if((extin->volume + 1) >= 200){   //Q2.6 128 = 2.0
                extin->volume = 200;
            }else{
                extin->volume += 1;
            }
            break;
    }
}


void decExtInValue(ext_in_data_t* extin, int index){
        switch(index){
        case SID_EXTIN_ACTIVE:
            extin->is_active = !(extin->is_active);
            break;
        case SID_EXTIN_PAN:
            if((extin->pan - 128) <= -16384){ // -16384 is -1.0
                extin->pan = -16384;
            }else{
                extin->pan -= 128;
            }
            break; 
        case SID_EXTIN_DELAY_SEND:
            if((extin->delay_send - 1) < 0){
                extin->delay_send = 0;
            }else{
                extin->delay_send -= 1;   
            }
            break;
        case SID_EXTIN_VOLUME:
            if((extin->volume - 1) < 0){
                extin->volume = 0;
            }else{
                extin->volume -= 1;
            }
            break;
    }
}

void incSettingsItem(int *value, int index){
    switch (index)
    {
        case SID_TIMEZONE:
            *value = (*value + 1) % timezoneCount();
            applyTimezone(*value);
            break;
        case SID_SCREENSAVER:
            *value = (*value + 1) % screensaverOptionCount();
            applyScreensaver(*value);
            break;
        case SID_LONG_PRESS:
            *value = (*value + 1) % longPressOptionCount();
            applyLongPress(*value);
            break;
        default:
            break;
    }
}

void decSettingsItem(int *value, int index){
    switch (index)
    {
        case SID_TIMEZONE:
            *value = (*value + timezoneCount() - 1) % timezoneCount();
            applyTimezone(*value);
            break;
        case SID_SCREENSAVER:
            *value = (*value + screensaverOptionCount() - 1) % screensaverOptionCount();
            applyScreensaver(*value);
            break;
        case SID_LONG_PRESS:
            *value = (*value + longPressOptionCount() - 1) % longPressOptionCount();
            applyLongPress(*value);
            break;
        default:
            break;
    }
}