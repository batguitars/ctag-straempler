// Effects > Reverb: the reverb of Mutable Instruments Clouds (clouds/dsp/fx/reverb.h, Emilie
// Gillet, 2014, MIT licence; its notice below), on the same FxEngine (Plaits' copy, already
// here for the Macro Osc). Its topology, coefficients and LFOs as in Clouds. It runs at half the
// sample rate, 22.05 kHz: at 44.1 kHz its 64 KB of delay lines in PSRAM cost the module 131 us a
// block (both voices playing: worst 742 of 725 us), mostly the PSRAM cache's misses. So the delay
// lengths and modulation depths are Clouds' (32 kHz) x 0.689, the room the same size; 16384
// 12-bit samples (32 KB, PSRAM). The send goes in as the mean of each two frames, the wet signal
// comes out linearly interpolated (one frame late). Here a send effect: the stereo send in, its
// wet signal added to the mix (Clouds mixes it in place of the dry signal by "amount").
//
// Copyright 2014 Emilie Gillet.
//
// Author: Emilie Gillet (emilie.o.gillet@gmail.com)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
//
// See http://creativecommons.org/licenses/MIT/ for more information.

#include "reverb.h"

#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "plaits/dsp/fx/fx_engine.h"

namespace {

typedef plaits::FxEngine<16384, plaits::FORMAT_12_BIT> E;
E engine;
uint16_t *buffer;
float lp_decay_1, lp_decay_2;
float last_l, last_r;       // the previous wet frame, for the interpolation
int to_clear;               // samples of the buffer that still hold an old tail

}  // namespace

extern "C" bool reverb_init(void)
{
    buffer = static_cast<uint16_t *>(heap_caps_calloc(16384, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    if (buffer == NULL) return false;
    engine.Init(buffer);
    engine.SetLFOFrequency(plaits::LFO_1, 0.5f / 22050.0f);
    engine.SetLFOFrequency(plaits::LFO_2, 0.3f / 22050.0f);
    return true;
}

extern "C" void reverb_clear(void)
{
    to_clear = 16384;       // (at once it took the audio task longer than a block)
    lp_decay_1 = lp_decay_2 = 0.0f;
    last_l = last_r = 0.0f;
}

extern "C" IRAM_ATTR void reverb_process(const float *send, float *out, int frames, const reverb_params_t *p)
{
    if (buffer == NULL) return;
    if (to_clear > 0) {         // turned on just now: silent for 16 blocks, 11.6 ms, a part cleared in each
        to_clear -= 1024;
        memset(buffer + to_clear, 0, 1024 * sizeof(uint16_t));
        return;
    }
    // This is the Griesinger topology described in the Dattorro paper
    // (4 AP diffusers on the input, then a loop of 2x 2AP+1Delay).
    // Modulation is applied in the loop of the first diffuser AP for additional
    // smearing; and to the two long delays for a slow shimmer/chorus effect.
    // (Clouds' lengths 113, 162, 241, 399, 1653, 2038, 3411, 1913, 1663, 4782 at 32 kHz.)
    typedef E::Reserve<78,
      E::Reserve<112,
      E::Reserve<166,
      E::Reserve<275,
      E::Reserve<1139,
      E::Reserve<1404,
      E::Reserve<2350,
      E::Reserve<1318,
      E::Reserve<1146,
      E::Reserve<3295> > > > > > > > > > Memory;
    E::DelayLine<Memory, 0> ap1;
    E::DelayLine<Memory, 1> ap2;
    E::DelayLine<Memory, 2> ap3;
    E::DelayLine<Memory, 3> ap4;
    E::DelayLine<Memory, 4> dap1a;
    E::DelayLine<Memory, 5> dap1b;
    E::DelayLine<Memory, 6> del1;
    E::DelayLine<Memory, 7> dap2a;
    E::DelayLine<Memory, 8> dap2b;
    E::DelayLine<Memory, 9> del2;
    E::Context c;

    const float kap = p->diffusion;
    const float klp = p->lp;
    const float krt = p->time;
    const float level = p->level;
    const float gain = p->input_gain;

    float lp_1 = lp_decay_1;
    float lp_2 = lp_decay_2;
    float prev_l = last_l, prev_r = last_r;

    for (int i = 0; i + 1 < frames; i += 2) {     // (frames is even: BUF_SZ / 2)
        float wet_l, wet_r;
        float wet;
        float apout = 0.0f;
        engine.Start(&c);

        // Smear AP1 inside the loop. (Clouds: 10, 60, 100)
        c.Interpolate(ap1, 6.9f, plaits::LFO_1, 41.3f, 1.0f);
        c.Write(ap1, 69, 0.0f);

        c.Read((send[2 * i] + send[2 * i + 1] + send[2 * i + 2] + send[2 * i + 3]) * 0.5f, gain);

        // Diffuse through 4 allpasses.
        c.Read(ap1 TAIL, kap);
        c.WriteAllPass(ap1, -kap);
        c.Read(ap2 TAIL, kap);
        c.WriteAllPass(ap2, -kap);
        c.Read(ap3 TAIL, kap);
        c.WriteAllPass(ap3, -kap);
        c.Read(ap4 TAIL, kap);
        c.WriteAllPass(ap4, -kap);
        c.Write(apout);

        // Main reverb loop. (Clouds: 4680, 100)
        c.Load(apout);
        c.Interpolate(del2, 3224.8f, plaits::LFO_2, 68.9f, krt);
        c.Lp(lp_1, klp);
        c.Read(dap1a TAIL, -kap);
        c.WriteAllPass(dap1a, kap);
        c.Read(dap1b TAIL, kap);
        c.WriteAllPass(dap1b, -kap);
        c.Write(del1, 2.0f);
        c.Write(wet, 0.0f);
        wet_l = wet * level;

        c.Load(apout);
        c.Read(del1 TAIL, krt);
        c.Lp(lp_2, klp);
        c.Read(dap2a TAIL, kap);
        c.WriteAllPass(dap2a, -kap);
        c.Read(dap2b TAIL, -kap);
        c.WriteAllPass(dap2b, kap);
        c.Write(del2, 2.0f);
        c.Write(wet, 0.0f);
        wet_r = wet * level;

        out[2 * i] += 0.5f * (prev_l + wet_l);
        out[2 * i + 1] += 0.5f * (prev_r + wet_r);
        out[2 * i + 2] += wet_l;
        out[2 * i + 3] += wet_r;
        prev_l = wet_l;
        prev_r = wet_r;
    }

    lp_decay_1 = lp_1;
    lp_decay_2 = lp_2;
    last_l = prev_l;
    last_r = prev_r;
}
