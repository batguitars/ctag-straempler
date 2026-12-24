#pragma once
#include "math.h"
#include "stdint.h"
#include "stdlib.h"
#include <assert.h>
#include <string.h>
#include "audio_types.h"
#include "audio_luts.h"
#include "sampler_fifo.h"
#include "fixed.h"


#define M_PI 3.14159265358979323846

#define PIOVR_2  (M_PI * 0.5)
#define ROOT_2_OVR_2  (sqrt(2.0) * 0.5)
#define FOUR_OVER_PI    1.2732395447351626861510701069801f
#define PI_2    1.5707963267948966192313216916398f
#define PI_4    0.78539816339744830961566084581988f


int32_t round_float_int(float in);
int32_t hard_limit(int32_t val);
float modulate_unipolar(float center, float max_min, float src, float amt);
