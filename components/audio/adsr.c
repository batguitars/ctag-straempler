#include "adsr.h"
#include "esp_attr.h"

/* The envelope table, interpolated. A phase past the end of the table (an envelope stage
 * ends just after the last entry, and an idle fade keeps counting) reads the last entry,
 * 1.0, instead of memory behind the table. */
static inline float env_lut_interp(float phase)
{
    if (phase <= 0.0f) return env_lut_float[0];
    if (phase >= ENV_LUT_SIZE - 1) return env_lut_float[ENV_LUT_SIZE - 1];
    int32_t pos = (int32_t)phase;
    float alpha = phase - pos;
    return env_lut_float[pos] * (1.0f - alpha) + env_lut_float[pos + 1] * alpha;
}

void init_adsr(adsr_t* adsr){
    adsr->attack_time = 44100;
    adsr->adsr_state = OFF;
    adsr->decay_time = 44100;
    adsr->release_time = 88200;
    adsr->sustain_level = 0.7f;
    adsr->adsr_increment = ENV_LUT_SIZE / adsr->attack_time;
    adsr->last_val = 0.0f;
}

IRAM_ATTR void calculate_adsr_phase_increment(adsr_t* adsr){
    switch(adsr->adsr_state){
        case A:
            adsr->adsr_increment = ENV_LUT_SIZE / adsr->attack_time;
            break;
        case D:
            adsr->adsr_increment = ENV_LUT_SIZE / adsr->decay_time;
            break;
        case S:
            break;
        case R:
            adsr->adsr_increment = ENV_LUT_SIZE / adsr->release_time;
            break;
        case OFF:
            break;
    }
}

IRAM_ATTR void update_eg_state(adsr_t* adsr, int ev)
{
    switch (ev)
    {
    case 1:
        adsr->last_val = 0.0f;      // (a release before the attack's first sample: from 0)
        adsr->adsr_phase = 0;
        adsr->adsr_state = A;
        adsr->adsr_increment = ENV_LUT_SIZE / adsr->attack_time;
        break;
    case 2:
        if (adsr->adsr_state == OFF) break;
        adsr->adsr_phase = 0;
        adsr->adsr_state = R;
        adsr->adsr_increment = ENV_LUT_SIZE / adsr->release_time;
        break;
    default:
        break;
    }
}

// per sample, in IRAM (as the rest of the audio path's per-sample code: the flash cache is
// shared with the Macro Osc's code and tables)
static inline float eg_step(adsr_t* adsr)
{
    // the phase counts table positions, whatever the stage's time: a stage ends with the table
    // (compared with the time in samples, those under 512 samples, 11.6 ms, broke off early)
    const bool at_end = adsr->adsr_phase >= ENV_LUT_SIZE - 1;
    float eg_value = 0.0;
    float interpolated_eg = env_lut_interp(adsr->adsr_phase);
    
    switch(adsr->adsr_state)
    {
        case A:
            eg_value = interpolated_eg;
            adsr->last_val = eg_value;
            if(at_end || eg_value >= 1.0f)
            {
                adsr->last_val = 1.0f;
                eg_value = 1.0f;
                adsr->adsr_state = D;
                adsr->adsr_phase = 0;
                adsr->adsr_increment = ENV_LUT_SIZE / adsr->decay_time;
            }
            adsr->adsr_phase += adsr->adsr_increment;
            break;
        case D:
            eg_value = 1.0f - ((1.0f - adsr->sustain_level) * interpolated_eg);
            adsr->last_val = eg_value;
            if(at_end || eg_value <= adsr->sustain_level)
            {
                adsr->last_val = adsr->sustain_level;
                eg_value = adsr->sustain_level;
                adsr->adsr_state = S;
                adsr->adsr_phase = 0;
                adsr->adsr_increment = ENV_LUT_SIZE / adsr->release_time;
            }
            adsr->adsr_phase += adsr->adsr_increment;
            break;
        case S:
            eg_value = adsr->sustain_level;
            break;
        case R:
            eg_value = adsr->last_val * (1.0f - interpolated_eg);
            if(at_end || eg_value <= 0.0f)
            {
                adsr->adsr_state = OFF;
                eg_value = 0.0f;
            }
            adsr->adsr_phase += adsr->adsr_increment;
            break;
        case OFF:
            eg_value = 0;
            break;
        default:
            break;
    }
    
    return eg_value;
}

IRAM_ATTR void get_next_eg_val(adsr_t* adsr, float* sample_left, float* sample_right)
{
    const float eg_value = eg_step(adsr);
    *sample_left *= eg_value;
    *sample_right *= eg_value;
}

// Attack, Decay or Release up to its last sample, at most n of them: how many. As eg_step, to the bit,
// with what it looks up each time held for the run
static inline int eg_run(adsr_t* adsr, float* g, int n)
{
    const float inc = adsr->adsr_increment;
    float phase = adsr->adsr_phase;
    int i = 0;
    if (adsr->adsr_state == R) {
        const float from = adsr->last_val;
        for (; i < n && phase < ENV_LUT_SIZE - 1; i++, phase += inc) {
            const float v = from * (1.0f - env_lut_interp(phase));
            if (v <= 0.0f) break;
            g[i] = v;
        }
    } else {
        const bool attack = adsr->adsr_state == A;
        const float sustain = adsr->sustain_level, depth = 1.0f - sustain;
        for (; i < n && phase < ENV_LUT_SIZE - 1; i++, phase += inc) {
            float v = env_lut_interp(phase);
            if (attack) {
                if (v >= 1.0f) break;
            } else {
                v = 1.0f - depth * v;
                if (v <= sustain) break;
            }
            g[i] = v;
        }
        if (i) adsr->last_val = g[i - 1];
    }
    adsr->adsr_phase = phase;
    return i;
}

// the envelope's next n values into g, as get_next_eg_val sample by sample; Sustain and Off
// (the usual states) without a step per sample
IRAM_ATTR void adsr_block(adsr_t* adsr, float* g, int n)
{
    int i = 0;
    while (i < n) {
        if (adsr->adsr_state == S) {
            // Sustain moved during the note (the menu, the matrix, the envelope switched off): there
            // through the block, at 128 samples from 0 to 1 at the fastest; a release begins where it is
            const float was = adsr->last_val, most = (n - i) * (1.0f / 128.0f);
            float by = adsr->sustain_level - was;
            by = by > most ? most : by < -most ? -most : by;
            const float step = by / (n - i);
            for (int k = 1; i < n; i++, k++) g[i] = was + step * k;
            adsr->last_val = was + by;
        } else if (adsr->adsr_state == OFF) {
            for (; i < n; i++) g[i] = 0.0f;
        } else {
            i += eg_run(adsr, g + i, n - i);
            if (i < n) g[i++] = eg_step(adsr);      // the stage's last sample, and what comes after it
        }
    }
}

void process_fade(voice_t* voice, float* buffer, int buffer_size){
    
    for(int i = 0; i < buffer_size / 2; i++){
        buffer[2 * i] *= fade(&voice->fade[0]);
        buffer[2 * i + 1] *= fade(&voice->fade[1]);
    }
    
}

IRAM_ATTR float fade(fade_t* fade){
    float interpolated_eg = env_lut_interp(fade->phase);
    float eg_value = 1.0f;

    switch(fade->state)
    {
        case R:
            eg_value = (1.0f - interpolated_eg);
            
            if(fade->phase >= fade->fade_time || eg_value <= 0.0f)
            {
                fade->state = OFF;
                eg_value = 0.0f;
            }
            
            break;
        case OFF:
            eg_value = 0.0f;
            break;
        case LISTEN:
            eg_value = 1.0f;
        default:
            break;
    }
    
    fade->phase += fade->increment;
    return eg_value;

}

// the fade's next values into g, as fade() sample by sample, up to and including the sample at
// which it reaches OFF: returns how many (n if it does not)
IRAM_ATTR int fade_block(fade_t* f, float* g, int n)
{
    int i = 0;
    if (f->state != R && f->state != OFF) {         // LISTEN: 1
        for (; i < n; i++) g[i] = 1.0f;
        f->phase += f->increment * n;
        return n;
    }
    for (; i < n; i++) {
        g[i] = fade(f);
        if (f->state == OFF) return i + 1;
    }
    return n;
}

void process_fade_state(voice_t* voice, int ev){
    for(size_t i = 0; i < 2; i++)
    {
        update_fade_state(&voice->fade[i], ev);
    }
}

void update_fade_state(fade_t* fade, int ev)
{
    switch (ev)
    {
    case 1:
        fade->phase = 0;
        fade->state = R;
        fade->increment = ENV_LUT_SIZE / fade->fade_time;
        break;
    default:
        break;
    }
}

void init_fade(voice_t* voice){
    for(int i = 0; i < 2; i++){
        voice->fade[i].fade_time = 512;
        voice->fade[i].increment = ENV_LUT_SIZE / voice->fade[i].fade_time;
        voice->fade[i].phase = 0;
        voice->fade[i].start_val = 0.0f;
        voice->fade[i].state = LISTEN;
    }
}