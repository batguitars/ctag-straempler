// Macro Osc: the voice engine around Plaits' Voice (third_party/plaits, MIT licence).

#include <new>
#include <cstring>
#include <cmath>

#include "esp_heap_caps.h"
#include "esp_log.h"

#include "plaits/dsp/voice.h"
#include "macro_osc.h"

namespace {

// Plaits' shared buffer: the module's 16 KB, and room for the renders of 32 (each model in
// turn takes it whole, so only the largest matters)
const size_t kWorkBuffer = 20480;
const int kRender = plaits::kMaxBlockSize;   // frames per Plaits render: our block, 32
const int kStrikeLowRenders = 1;    // renders the gate is held low at a strike: a rising edge

// Plaits' order (its Voice::Init); the menu's names
const char *const kModelNames[MACRO_OSC_MODELS] = {
    "VA VCF", "Phase Dist", "6-Op FM 1", "6-Op FM 2", "6-Op FM 3", "Wave Terrain",
    "String Machine", "Chiptune", "Virtual Analog", "Waveshaping", "2-Op FM", "Granular",
    "Additive", "Wavetable", "Chords", "Speech", "Swarm", "Noise", "Particles",
    "String", "Modal", "Bass Drum", "Snare Drum", "Hi-Hat"};

struct MacroOsc {
    plaits::Voice voice;
    plaits::Patch patch;
    plaits::Modulations mod;
    int low;                        // renders left with the gate held low (a strike)
    char work[kWorkBuffer];
};

MacroOsc *osc[2];

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

}  // namespace

extern "C" bool macro_osc_init(int vid)
{
    if (vid < 0 || vid > 1) return false;
    if (osc[vid]) return true;
    void *m = heap_caps_malloc(sizeof(MacroOsc), MALLOC_CAP_SPIRAM);   // as fast as internal RAM (benchmark)
    if (!m) m = heap_caps_malloc(sizeof(MacroOsc), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!m) {
        ESP_LOGE("MacroOsc", "voice %d: no memory (%u bytes)", vid, (unsigned)sizeof(MacroOsc));
        return false;
    }
    MacroOsc *o = new (m) MacroOsc();
    stmlib::BufferAllocator allocator(o->work, kWorkBuffer);
    o->voice.Init(&allocator);
    memset(&o->patch, 0, sizeof(o->patch));
    memset(&o->mod, 0, sizeof(o->mod));
    o->patch.engine = MACRO_OSC_DEFAULT_MODEL;
    o->patch.harmonics = 0.5f;
    o->patch.timbre = 0.5f;
    o->patch.morph = 0.5f;
    o->patch.decay = 0.5f;
    o->patch.lpg_colour = 0.5f;
    o->patch.note = 60.0f;
    o->mod.trigger_patched = true;   // struck by the voice's trigger
    o->low = 0;
    osc[vid] = o;
    return true;
}

extern "C" void macro_osc_set(int vid, const macro_osc_params_t *p)
{
    MacroOsc *o = osc[vid];
    if (!o) return;
    int model = p->model;
    if (model < 0 || model >= MACRO_OSC_MODELS) model = MACRO_OSC_DEFAULT_MODEL;
    o->patch.engine = model;
    o->patch.harmonics = clamp01(p->harmonics);
    o->patch.timbre = clamp01(p->timbre);
    o->patch.morph = clamp01(p->morph);
    o->patch.decay = clamp01(p->decay);
    o->patch.lpg_colour = clamp01(p->lpg_colour);
    // the low-pass gate off: a constant level patched in holds it open (the models that
    // envelope themselves, the drums, strings and 6-op FM, are struck either way)
    o->mod.level_patched = !p->lpg;
    o->mod.level = p->lpg ? 0.0f : 1.0f;
    o->patch.aux = p->aux;
}

extern "C" void macro_osc_trigger(int vid)
{
    if (osc[vid]) osc[vid]->low = kStrikeLowRenders;
}

extern "C" void macro_osc_render(int vid, float note, bool gate, float *out, float *aux, int frames)
{
    MacroOsc *o = osc[vid];
    if (!o) {
        memset(out, 0, sizeof(float) * frames);
        if (aux) memset(aux, 0, sizeof(float) * frames);
        return;
    }
    if (!(note > -60.0f)) note = -60.0f;     // also NaN
    if (note > 127.0f) note = 127.0f;
    o->patch.note = note;
    plaits::Voice::Frame frame[kRender];
    const float scale = 1.0f / 32768.0f;
    while (frames > 0) {
        const int n = frames < kRender ? frames : kRender;
        // Plaits' trigger input is a gate: the struck models (drums, ...) start on its
        // rising edge, the held ones (6-op FM, strings, ...) sound while it is high
        o->mod.trigger = gate && o->low == 0 ? 1.0f : 0.0f;
        if (o->low > 0) o->low--;
        o->voice.Render(o->patch, o->mod, frame, n);
        for (int i = 0; i < n; i++) out[i] = frame[i].out * scale;
        if (aux) {
            if (o->patch.aux)
                for (int i = 0; i < n; i++) aux[i] = frame[i].aux * scale;
            else
                memset(aux, 0, sizeof(float) * n);
            aux += n;
        }
        out += n;
        frames -= n;
    }
}

extern "C" const char *macro_osc_model_name(int model)
{
    return model >= 0 && model < MACRO_OSC_MODELS ? kModelNames[model] : "?";
}
