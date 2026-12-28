// The envelopes (Play > Envelopes), what they do to the voices' volume, and with it when a voice begins and
// ends. What it shares with the audio engine's other files: audio_priv.h
#include "audio_priv.h"
#include <string.h>
#include "adsr.h"
#include "envelope.h"
#include "vfilter.h"

// ---- the envelopes (Play > Envelopes, envelope.h): the matrix's sources after the LFOs. Those in use are
// worked out once a block, sample by sample (env_buf): a voice's volume is multiplied with them so, the
// rest of the matrix takes where they are at the block's end.
// A voice's trigger strikes them when its note begins: after a retrigger's fade, and once a sample's sound is there
static struct {
    adsr_t a;
    env_data_t set;         // the menu's
    uint8_t held;           // who holds it: bit 0, 1 the voices, 2 the matrix
    uint8_t by;             // who struck it last: 0, 1, 2 as those
    bool used, moved;       // moves something; its times are moved by the matrix
} env[ENVS];
static float env_buf[ENVS][BUF_SZ / 2];

// what envelopes do to a voice's volume: times least + by * envelope, for each of them
#define VCA_XF 128          // frames (3 ms) a jump of it is faded over: another connection, an envelope struck anew
static struct {
    uint8_t n;
    bool closes;            // one of them (100 %) shuts it: the voice ends with it
    struct { uint8_t env; float least, by; } on[ENVS];
    float last;             // at the last block's end
    float from;             // where it was before the jump
    int xf;                 // frames of the fade left
} vca[2] = {{.last = 1.0f}, {.last = 1.0f}};

bool let_go[2];                         // the voice's trigger ended, and its envelope with it
static bool struck_now[2];              // the voice began in this or the last block
static bool plays_shut[2];              // it began with another's envelope shut: it goes on unheard
bool rec_held[2];                // its trigger was Rec > Start: Play's
static bool stopped[2];                 // stopped by hand (Trigger: On/off): it does not start by itself
static uint16_t start_wait[2];          // blocks it could have started by itself
static volatile bool self_start = true; // Settings > Voice Start
static volatile bool voices_anew;       // a preset was loaded
#define START_WAIT 276                  // 0.2 s: a preset's settings are all there

void audioSelfStart(bool on) { self_start = on; }
void audioVoicesAnew(void) { voices_anew = true; }

static inline bool env_shut(int k) { return env[k].a.adsr_state == OFF; }
// struck, and not begun: its note's sound is still to come
static inline bool env_waits(int k) { return env[k].by < 2 && env[k].a.adsr_state == A && env[k].a.adsr_phase == 0.0f && note_waits(env[k].by); }

static bool vca_shut(int vid)
{
    for (int i = 0; i < vca[vid].n; i++) if (vca[vid].on[i].least <= 0.0f && env_shut(vca[vid].on[i].env)) return true;
    return false;
}

static void vca_jump(int vid, int at)
{
    vca[vid].from = vca[vid].last;
    vca[vid].xf = VCA_XF + at;
}

// after a change of the matrix: which are in use, and what they do to the volumes
__attribute__((noinline)) void envs_route(void)
{
    for (int k = 0; k < ENVS; k++) env[k].used = env[k].moved = false;
    typeof(vca[0]) was[2];
    memcpy(was, vca, sizeof(vca));
    for (int v = 0; v < 2; v++) vca[v].n = 0, vca[v].closes = false, memset(vca[v].on, 0, sizeof(vca[v].on));
    for (int i = 0; i < n_matrix_used; i++)
    {
        const int row = matrix_used[i], dst = mtx_rows[row].dst, src = mtx_rows[row].src;
        for (int k = 0; k < ENVS; k++) if (dst >= env_dst[k] && dst < env_dst[k] + 4) env[k].moved = true;
        if (src < MTX_ENVS) continue;
        env[src - MTX_ENVS].used = true;
        if (dst != MTX_V0_VOLUME && dst != MTX_V1_VOLUME) continue;
        const int v = dst != MTX_V0_VOLUME, n = vca[v].n;
        if (n == ENVS) continue;
        const float amt = mtx_rows[row].amt;
        vca[v].on[n].env = src - MTX_ENVS;
        vca[v].on[n].least = mtx_rows[row].inverted ? 1.0f : 1.0f - amt;     // (turned round it ducks: down from the setting)
        vca[v].on[n].by = mtx_rows[row].inverted ? -amt : amt;
        if (vca[v].on[n].least <= 0.0f) vca[v].closes = true;
        vca[v].n = n + 1;
    }
    for (int v = 0; v < 2; v++)
        if (was[v].n != vca[v].n || memcmp(was[v].on, vca[v].on, sizeof(was[v].on))) vca_jump(v, 0);
}

static void env_times(int k)
{
    adsr_t *a = &env[k].a;
    const env_data_t *d = &env[k].set;
    const int m = env_dst[k];
    const float at = modulated_setting(m, d->attack, 10000), de = modulated_setting(m + 1, d->decay, 10000), re = modulated_setting(m + 3, d->release, 10000);
    a->attack_time = (at < 1.0f ? 1.0f : at) * 44.1f;
    a->decay_time = (de < 1.0f ? 1.0f : de) * 44.1f;
    a->sustain_level = modulated_setting(m + 2, d->sustain, 100) * 0.01f;
    a->release_time = (re < 1.0f ? 1.0f : re) * 44.1f;
    calculate_adsr_phase_increment(a);          // (heard at once, in the stage it is in)
}

// by voice 0 or 1, whose note begins (at: in this block), or by the matrix (2)
static void env_strike(int k, int by, int at)
{
    env[k].held |= 1 << by;
    env[k].by = by;
    if (!env_shut(k))       // from 0 again, also for a voice that sounds on
        for (int v = 0; v < 2; v++)
            for (int i = 0; i < vca[v].n; i++) if (v != by && vca[v].on[i].env == k) vca_jump(v, at);
    update_eg_state(&env[k].a, EV_TRG_DOWN);
}

static void env_let_go(int k, int by)
{
    if (!(env[k].held >> by & 1)) return;
    env[k].held &= ~(1 << by);
    if (!env[k].held && env[k].a.adsr_state != R) update_eg_state(&env[k].a, EV_TRG_UP);
}

static inline bool env_by_voice(int k, int vid) { return env[k].set.trigger == vid || env[k].set.trigger == ENV_BY_BOTH; }

void envs_off(void)
{
    for (int k = 0; k < ENVS; k++) env[k].a.adsr_state = OFF, env[k].held = 0;
}

// a voice's note begins, at frame at of this block
void voice_begins(int vid, int at)
{
    for (int k = 0; k < ENVS; k++) if (env_by_voice(k, vid)) env_strike(k, vid, at);
    adsr_t *a = &voice[vid].adsr;
    update_eg_state(a, EV_TRG_DOWN);
    if (vca[vid].closes) a->adsr_state = S, a->last_val = 1.0f;    // (its envelope opens it)
    vca[vid].xf = 0;
    let_go[vid] = stopped[vid] = false;
    struck_now[vid] = true;
}

static bool voice_goes_on(int vid);

// its trigger ends: its envelopes with it, and the voice if they shut it. Else it goes on, until a trigger
// stops it (On/off) or Rec, which had started it, is done
void voice_up(int vid)
{
    for (int k = 0; k < ENVS; k++) env_let_go(k, vid);
    if (vca[vid].closes) let_go[vid] = true;
    else if (trigModeLatch[vid] || (rec_held[vid] && !(self_start && voice_goes_on(vid))))
    {
        update_eg_state(&voice[vid].adsr, EV_TRG_UP);
        stopped[vid] = true;
    }
}

// what sounds as long as it is let: not a sample played once
static bool voice_goes_on(int vid)
{
    if (voice_engine[vid] != &sampler_engine) return true;
    const int mode = voice[vid].playback_engine.mode;
    return audio_files[vid].fsize > 0 && (mode == LOOP || mode == PIPO);
}

// once a block, before the voice's: it ends when an envelope has shut it; with none that does, or when one
// that is not its own opens, it starts without a trigger
__attribute__((noinline)) void voice_starts_or_ends(int vid)
{
    const bool shut = vca_shut(vid);
    if (struck_now[vid]) plays_shut[vid] = shut, struck_now[vid] = false;
    if (!shut) plays_shut[vid] = false;
    if (voice[vid].adsr.adsr_state != OFF)
    {
        start_wait[vid] = 0;
        // (not in a retrigger's fade: the new note comes after it)
        if (shut && !plays_shut[vid] && vca[vid].xf == 0 && voice[vid].fade[0].state != R) voice[vid].adsr.adsr_state = OFF;
        return;
    }
    if (shut || stopped[vid] || game_wanted || game_on || !voice_goes_on(vid) || (!vca[vid].closes && !self_start))
    {
        start_wait[vid] = 0;
        return;
    }
    if (!vca[vid].closes && ++start_wait[vid] < START_WAIT) return;
    voice_engine[vid]->start(vid);
    vfilter_reset(&vfilter[vid]);
    adsr_t *a = &voice[vid].adsr;
    update_eg_state(a, EV_TRG_DOWN);
    if (vca[vid].closes) a->adsr_state = S, a->last_val = 1.0f;
    vca[vid].xf = 0;
    let_go[vid] = false;
}

// the state of what a voice's sound ends with, for the test harness
int audioVoiceState(int vid)
{
    const int st = voice[vid].adsr.adsr_state;
    for (int i = 0; st != OFF && i < vca[vid].n; i++)
        if (vca[vid].on[i].least <= 0.0f && !env_shut(vca[vid].on[i].env)) return env[vca[vid].on[i].env].a.adsr_state;
    return st;
}

float audioEnvLevel(int k) { return k >= 0 && k < ENVS && env[k].used && !env_shut(k) ? env_buf[k][BUF_SZ / 2 - 1] : 0.0f; }

// their values as the matrix's sources, as an LFO's of one side. (Of the block before: a trigger is taken after this)
IRAM_ATTR void envs_source(uint16_t *cv)
{
    for (int k = 0; k < ENVS; k++)
    {
        src_unipolar[LFOS + k] = true;
        cv_now[MTX_ENVS + k] = cv[MTX_ENVS + k] = 2048.5f + 2047.0f * audioEnvLevel(k);
    }
}

// the envelopes voice vid has just struck, from its note's begin (frame at) on
IRAM_ATTR __attribute__((noinline)) void envs_begin(int vid, int at)
{
    for (int k = 0; k < ENVS; k++)
    {
        if (!env[k].used || env[k].by != vid || env[k].a.adsr_state != A || env[k].a.adsr_phase != 0.0f) continue;
        if (note_waits(vid)) memset(env_buf[k] + at, 0, (BUF_SZ / 2 - at) * sizeof(float));
        else adsr_block(&env[k].a, env_buf[k] + at, BUF_SZ / 2 - at);
    }
}

// all of them, once a block, after the triggers
IRAM_ATTR __attribute__((noinline)) void envs_block(const env_data_t *set)
{
    static uint8_t trig_was;
    const uint8_t trig = matrix_trig >> 2;
    if (voices_anew) voices_anew = false, stopped[0] = stopped[1] = false;
    for (int k = 0; k < ENVS; k++)
    {
        const bool changed = memcmp(&env[k].set, &set[k], sizeof(set[k])) != 0;
        if (changed) env[k].set = set[k];
        if (changed || env[k].moved || env[k].a.attack_time == 0.0f) env_times(k);
        if ((trig & ~trig_was) >> k & 1) env_strike(k, 2, 0);
        if ((trig_was & ~trig) >> k & 1) env_let_go(k, 2);
        if (!env[k].used) env[k].a.adsr_state = OFF;
        else if (env_waits(k)) memset(env_buf[k], 0, sizeof(env_buf[k]));
        else adsr_block(&env[k].a, env_buf[k], BUF_SZ / 2);
    }
    trig_was = trig;
}

// a voice's level but for Volume, for n frames from frame start of the block on: whether it sounds, times its envelopes
IRAM_ATTR __attribute__((noinline, optimize("Os"))) void voice_gain(int vid, float *eg, int start, int n)
{
    if (vca[vid].xf <= 0)           // (no fade from one gain to another: the usual case)
    {
        float last = 1.0f;
        adsr_block(&voice[vid].adsr, eg, n);
        for (int c = 0; c < vca[vid].n; c++)
        {
            const float *e = env_buf[vca[vid].on[c].env] + start, least = vca[vid].on[c].least, by = vca[vid].on[c].by;
            for (int i = 0; i < n; i++) eg[i] *= least + by * e[i];
            last *= least + by * e[n - 1];
        }
        vca[vid].last = last;
        return;
    }
    float g[BUF_SZ / 2];
    for (int i = 0; i < n; i++) g[i] = 1.0f;
    for (int c = 0; c < vca[vid].n; c++)
    {
        const float *e = env_buf[vca[vid].on[c].env] + start, least = vca[vid].on[c].least, by = vca[vid].on[c].by;
        for (int i = 0; i < n; i++) g[i] *= least + by * e[i];
    }
    if (vca[vid].xf > 0)
    {
        const float from = vca[vid].from;
        int left = vca[vid].xf;
        for (int i = 0; i < n && left > 0; i++, left--)
        {
            const float w = left < VCA_XF ? left * (1.0f / VCA_XF) : 1.0f;
            g[i] += w * (from - g[i]);
        }
        vca[vid].xf = left;
    }
    vca[vid].last = g[n - 1];
    adsr_block(&voice[vid].adsr, eg, n);
    for (int i = 0; i < n; i++) eg[i] *= g[i];
}

// its envelopes shut it: it ends with them
bool voice_closes(int vid) { return vca[vid].closes; }
