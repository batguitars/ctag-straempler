// Macro Osc: the voice engine around Plaits' Voice (third_party/plaits, MIT licence).

#include "esp_attr.h"
#include <new>
#include <atomic>
#include <cstring>
#include <cmath>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "plaits/dsp/voice.h"
#include "macro_osc.h"

namespace {

// Plaits' shared buffer: the module's 16 KB, and room for the renders of 32 (each model in
// turn takes it whole, so only the largest matters)
const size_t kWorkBuffer = 20480;
const int kRender = plaits::kMaxBlockSize;   // frames per Plaits render: our block, 32
const int kStrikeLowRenders = 1;    // renders the gate is held low at a strike: a rising edge
const int kLateWaitUs = 100;        // how long the audio task waits for a render not ready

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

// ---- rendering on the other core (macro_osc_start_task): kAhead blocks ahead
// Per voice a ring of slots, each FREE -> REQUESTED -> DONE. The audio task (core 1), once
// a block, takes the oldest slot if DONE (its sound) and posts requests (the note, the
// gate, a strike, changed settings) until kAhead are out. The render task (core 0) renders
// the REQUESTED slots in order and marks them DONE. Only the render task touches Plaits
// once it runs. One block ahead was not enough: the audio task's blocks are not evenly
// spaced (after a stall it catches up, blocks back to back), and a render then had a few
// hundred us. The oldest slot still REQUESTED: late, that block silent, the slot kept for
// the next block (the sound one block later; latency the same).
enum { kFree, kRequested, kDone };
const int kAhead = MACRO_OSC_AHEAD;
const int kSlots = kAhead + 1;

struct Request {
    float note;
    bool gate;
    bool strike;
    bool set;                       // params below are new
    macro_osc_params_t params;
};

struct Slot {
    std::atomic<int> state{kFree};
    Request req;
    float out[kRender], aux[kRender];   // its block (internal RAM)
    int64_t posted_at;              // when the audio task asked for it
};

struct Async {
    Slot slot[kSlots];
    int head, tail;                 // the audio task's: the oldest slot out, the next to post
    int next;                       // the render task's: the next slot to render
    // pending until the next request: the audio task's latest
    bool strike_pending;
    bool set_pending;
    macro_osc_params_t params_pending;
    // statistics (the render task writes the times, the audio task the counts)
    uint32_t renders, lates, late_run, waits;
    uint32_t late_run_max;          // the longest run of late blocks (the audio task)
    uint32_t start_max_us;          // the longest from a request to its render's start
    uint32_t sum_us, max_us;
};

Async async[2];
volatile uint32_t total_us;         // both voices'
TaskHandle_t render_task;           // NULL: rendering in the caller (the simulator, before start)

#if CONFIG_STRAEMPLER_TEST_HARNESS
}  // namespace
extern "C" const char *volatile th_stage;       // testharness.h
extern "C" void th_reply(const char *fmt, ...);
namespace {
// what held the renders up: the last kSlowN late starts and silent blocks
const uint32_t kSlowStartUs = 1500;
const int kSlowN = 48;
struct Slow {
    int64_t at;
    uint32_t wait_us;               // since the request
    int8_t vid;
    bool silent;                    // the audio task found no sound (else: a late start)
    const char *stage;
    char task[12];                  // silent: the task on core 0 at that moment
};
EXT_RAM_BSS_ATTR Slow slow_log[kSlowN];
std::atomic<uint32_t> slow_n{0};

void note_slow(int vid, uint32_t wait_us, bool silent)
{
    Slow &s = slow_log[slow_n.fetch_add(1) % kSlowN];
    s.at = esp_timer_get_time();
    s.wait_us = wait_us;
    s.vid = (int8_t)vid;
    s.silent = silent;
    s.stage = th_stage;
    s.task[0] = 0;
    if (silent) strlcpy(s.task, pcTaskGetName(xTaskGetCurrentTaskHandleForCore(0)), sizeof(s.task));
}
#define NOTE_START(vid, us) do { if ((us) > kSlowStartUs) note_slow((vid), (us), false); } while (0)
#define NOTE_SILENT(vid, us) note_slow((vid), (us), true)
#else
#define NOTE_START(vid, us) ((void)0)
#define NOTE_SILENT(vid, us) ((void)0)
#endif

IRAM_ATTR void apply_params(MacroOsc *o, const macro_osc_params_t *p)
{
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

void render_now(MacroOsc *o, float note, bool gate, float *out, float *aux, int frames)
{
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

void render_task_main(void *)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        bool more = true;
        while (more) {                  // the voices' requests in turn, oldest first
            more = false;
            for (int v = 0; v < 2; v++) {
                Async &a = async[v];
                Slot &sl = a.slot[a.next];
                if (sl.state.load(std::memory_order_acquire) != kRequested) continue;
                MacroOsc *o = osc[v];
                const int64_t t0 = esp_timer_get_time();
                const uint32_t wait_us = (uint32_t)(t0 - sl.posted_at);
                if (wait_us > a.start_max_us) a.start_max_us = wait_us;
                NOTE_START(v, wait_us);
                if (sl.req.set) apply_params(o, &sl.req.params);
                if (sl.req.strike) o->low = kStrikeLowRenders;
                render_now(o, sl.req.note, sl.req.gate, sl.out, sl.aux, kRender);
                const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
                a.sum_us += us;
                total_us = total_us + us;
                if (us > a.max_us) a.max_us = us;
                sl.state.store(kDone, std::memory_order_release);
                a.next = (a.next + 1) % kSlots;
                more = true;
            }
        }
    }
}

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

extern "C" bool macro_osc_start_task(int core, int priority)
{
    if (render_task) return true;
    TaskHandle_t h = NULL;
    if (xTaskCreatePinnedToCore(render_task_main, "macro_osc", 6144, NULL, priority, &h, core) != pdPASS) {
        ESP_LOGE("MacroOsc", "no render task: rendering in the audio task");
        return false;
    }
    render_task = h;
    return true;
}

extern "C" IRAM_ATTR void macro_osc_set(int vid, const macro_osc_params_t *p)
{
    MacroOsc *o = osc[vid];
    if (!o) return;
    if (!render_task) {
        apply_params(o, p);
        return;
    }
    async[vid].params_pending = *p;     // goes with the next request
    async[vid].set_pending = true;
}

extern "C" void macro_osc_trigger(int vid)
{
    if (!osc[vid]) return;
    if (!render_task) osc[vid]->low = kStrikeLowRenders;
    else async[vid].strike_pending = true;
}

extern "C" bool macro_osc_render(int vid, float note, bool gate, float *out, float *aux, int frames)
{
    MacroOsc *o = osc[vid];
    if (!o) {
        memset(out, 0, sizeof(float) * frames);
        if (aux) memset(aux, 0, sizeof(float) * frames);
        return true;
    }
    if (!render_task) {
        render_now(o, note, gate, out, aux, frames);
        return true;
    }
    if (frames != kRender) {
        // the rest of a block after a retrigger's fade: silent, the strike goes with the next
        // request (rendering it here would run Plaits on both cores at once)
        memset(out, 0, sizeof(float) * frames);
        if (aux) memset(aux, 0, sizeof(float) * frames);
        return true;
    }
    Async &a = async[vid];
    bool on_time = true;
    const int out_n = (a.tail - a.head + kSlots) % kSlots;     // requests out
    if (out_n >= kAhead) {              // primed: the oldest one's sound is due
        Slot &sl = a.slot[a.head];
        int st = sl.state.load(std::memory_order_acquire);
        if (st == kRequested) {         // not ready: wait a little (this core has the time)
            const int64_t until = esp_timer_get_time() + kLateWaitUs;
            while ((st = sl.state.load(std::memory_order_acquire)) == kRequested
                   && esp_timer_get_time() < until) {
            }
            if (st == kDone) a.waits++;
        }
        if (st == kDone) {
            memcpy(out, sl.out, sizeof(float) * frames);
            if (aux) memcpy(aux, sl.aux, sizeof(float) * frames);
            sl.state.store(kFree, std::memory_order_relaxed);
            a.head = (a.head + 1) % kSlots;
            a.late_run = 0;
        } else {                        // late: silent, the slot kept for the next block
            memset(out, 0, sizeof(float) * frames);
            if (aux) memset(aux, 0, sizeof(float) * frames);
            a.lates++;
            NOTE_SILENT(vid, (uint32_t)(esp_timer_get_time() - sl.posted_at));
            a.late_run++;
            if (a.late_run > a.late_run_max) a.late_run_max = a.late_run;
            on_time = false;
        }
    } else {                            // priming (the first blocks): silent
        memset(out, 0, sizeof(float) * frames);
        if (aux) memset(aux, 0, sizeof(float) * frames);
    }
    // requests until kAhead are out (one a block once primed)
    bool posted = false;
    while ((a.tail - a.head + kSlots) % kSlots < kAhead) {
        Slot &sl = a.slot[a.tail];
        sl.req.note = note;
        sl.req.gate = gate;
        sl.req.strike = a.strike_pending;
        sl.posted_at = esp_timer_get_time();
        sl.req.set = a.set_pending;
        if (a.set_pending) sl.req.params = a.params_pending;
        a.strike_pending = a.set_pending = false;
        a.renders++;
        sl.state.store(kRequested, std::memory_order_release);
        a.tail = (a.tail + 1) % kSlots;
        posted = true;
    }
    if (posted) xTaskNotifyGive(render_task);
    return on_time;
}

extern "C" IRAM_ATTR int macro_osc_late_run(int vid)
{
    return vid >= 0 && vid < 2 ? (int)async[vid].late_run : 0;
}

extern "C" const volatile uint32_t *macro_osc_total_us(void) { return &total_us; }

extern "C" void macro_osc_stats(int vid, macro_osc_stats_t *s, bool reset)
{
    Async &a = async[vid];
    s->async = render_task != NULL;
    s->renders = a.renders;
    s->lates = a.lates;
    s->waits = a.waits;
    s->avg_us = a.renders ? (float)a.sum_us / a.renders : 0.0f;
    s->max_us = a.max_us;
    s->late_run_max = a.late_run_max;
    s->start_max_us = a.start_max_us;
    if (reset) a.renders = a.lates = a.waits = a.sum_us = a.max_us = a.late_run_max = a.start_max_us = 0;
}

#if CONFIG_STRAEMPLER_TEST_HARNESS
extern "C" void macro_osc_slow_report(bool reset)
{
    const uint32_t n = slow_n.load();
    for (uint32_t i = n > (uint32_t)kSlowN ? n - kSlowN : 0; i < n; i++) {
        const Slow s = slow_log[i % kSlowN];
        th_reply("moslow %.1f ms v%d %s %u us after the request, stage '%s'%s%s", s.at / 1000.0, s.vid,
                 s.silent ? "SILENT" : "start", (unsigned)s.wait_us, s.stage ? s.stage : "",
                 s.silent ? ", core 0 on " : "", s.task);
    }
    th_reply("moslow total=%u", (unsigned)n);
    if (reset) slow_n.store(0);
}
#endif

extern "C" const char *macro_osc_model_name(int model)
{
    return model >= 0 && model < MACRO_OSC_MODELS ? kModelNames[model] : "?";
}
