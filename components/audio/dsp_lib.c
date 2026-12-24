#include "dsp_lib.h"
#include "esp_attr.h"

IRAM_ATTR int32_t round_float_int(float in){
    if(in >= 0.5)
        return (int32_t) in + 1;
    else
        return (int32_t) in;
}

IRAM_ATTR int32_t hard_limit(int32_t val)
{
        if (val > 8388607)
            val = 8388607;
        if (val < -8388608)
            val = -8388608;

        return  val;
}

IRAM_ATTR float modulate_unipolar(float center, float max_min, float src, float amt){
    float limit = (max_min - center) * amt;

    float add = (limit) * src;

    float output = center + add;

    if(max_min > 0.0f){
        if(output > max_min) return max_min;
    }
    else{
        if(output < max_min) return max_min;
    }

    return output;
}
