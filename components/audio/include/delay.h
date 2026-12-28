#pragma once
#include <stdint.h>

enum delay_mode{
    DELAY_STEREO = 0x00,
    DELAY_PINGPONG = 0x01
};

typedef struct{
    float msLength;
    float feedback;
    float volume;       
    float pan;  
    uint8_t mode;    
}delay_cfg_t;

typedef struct{
    uint32_t *buf;          // bufLen frames, left in the low half, each side 16 bits (delay.c: pack)
    uint32_t bufLen;
    uint32_t pos;
    uint32_t filled;        // frames written since delay_restart, up to bufLen or a little more
    uint32_t empty;         // frames of nothing written last, up to bufLen or a little more
    float sampleRate;
    delay_cfg_t cfg;        // what it goes to
    uint32_t at, target;    // the time in frames / 32768: now, and to be
    float step;             // frames a frame it changes by
    float feedback, pan, volume;    // now
}delay_t;

// param description
// sampleRate -> sample rate of system
// msMaxLength -> maximum delay length in ms
// feedback -> delay feedback, 0.0 = no feedback, 1.0 = total feedback, >1.0 build up, < 0.0 inverted phase
// mode -> either stereo or pingpong
// pan -> 0.0 hard left, 0.5 center, 1.0 hard right
// volume -> 0.0 silent, 1.0 max volume, >1.0 amplification
void delay_create(delay_t *delay, float sampleRate, float msMaxLength, delay_cfg_t cfg);
void delay_set(delay_t *delay, const delay_cfg_t *cfg);     // gone to smoothly, the time as a tape does; at once if nothing sounds
void delay_free(delay_t *delay);
void delay_restart(delay_t *delay);     // empty again; takes no time
void delay_process(delay_t *delay, const float* bufIn, float* bufOut, uint32_t bufLen);