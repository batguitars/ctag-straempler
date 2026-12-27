// license:GPL-2.0+
// The WORM (Martin Howse, https://github.com/microresearch/WORM) as a voice engine: what its
// audio.c and samplerate.c do around the speech cores in third_party/, without the STM32.
// The mode table is audio.c's; Compost is written after it.
#include "worm.h"
#include "worm_two.h"
#include "third_party/worm_each.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_attr.h"

int16_t digitalk_get_sample(void);
int16_t digitalk_get_sample_bendpitchvals(void);
int16_t digitalk_get_sample_sing(void);
int16_t klatt_get_sample(void);
int16_t klatt_get_sample_single(void);
int16_t klatt_get_sample_single_sing(void);
int16_t klatt_get_sample_vocab(void);
int16_t klatt_get_sample_vocab_sing(void);
int16_t nvp_get_sample(void);
int16_t nvp_get_sample_vocab(void);
int16_t nvp_get_sample_vocab_sing(void);
int16_t rsynth_get_sample(void);
int16_t rsynth_get_sample_elm(void);
int16_t rsynth_get_sample_sing(void);
int16_t rsynth_get_sample_single(void);
int16_t sam_get_sample_TTSa(void);
int16_t sam_get_sample_TTSsa(void);
int16_t sam_get_sample_banks0a(void);
int16_t sam_get_sample_banks1a(void);
int16_t sam_get_sample_benda(void);
int16_t sam_get_sample_parama(void);
int16_t sam_get_sample_phona(void);
int16_t sam_get_sample_phonsa(void);
int16_t sam_get_sample_phonsinga(void);
int16_t sam_get_sample_xya(void);
int16_t simpleklatt_get_sample(void);
int16_t sp0256_get_sample(void);
int16_t sp0256_get_sample1219(void);
int16_t sp0256_get_sampleTTS(void);
int16_t sp0256_get_sample_sing(void);
int16_t sp0256_get_samplebend(void);
int16_t sp0256_get_samplevocabbankone(void);
int16_t sp0256_get_samplevocabbanktwo(void);
int16_t tms_get_sample(void);
int16_t tms_get_sample_5100kandpitchtablew(void);
int16_t tms_get_sample_5100ktablew(void);
int16_t tms_get_sample_5100pitchtablew(void);
int16_t tms_get_sample_5200kandpitchtablea(void);
int16_t tms_get_sample_5200kandpitchtablex(void);
int16_t tms_get_sample_5200ktablea(void);
int16_t tms_get_sample_5200pitchtablea(void);
int16_t tms_get_sample_5200pitchtablex(void);
int16_t tms_get_sample_TTS(void);
int16_t tms_get_sample_allphon(void);
int16_t tms_get_sample_allphon_sing(void);
int16_t tms_get_sample_bend5100w(void);
int16_t tms_get_sample_bend5200a(void);
int16_t tms_get_sample_bend5200x(void);
int16_t tms_get_sample_bendlength(void);
int16_t tms_get_sample_lowbit(void);
int16_t tms_get_sample_raw5100(void);
int16_t tms_get_sample_raw5200(void);
int16_t tms_get_sample_raw5220(void);
int16_t tms_get_sample_sing(void);
int16_t votrax_get_sample(void);
int16_t votrax_get_sampleTTS(void);
int16_t votrax_get_sample_bend(void);
int16_t votrax_get_sample_rawparam(void);
int16_t votrax_get_sample_sing(void);
int16_t votrax_get_samplegorf(void);
int16_t votrax_get_samplewow(void);
int16_t votrax_get_samplewow_bendfilter(void);
void digitalk_newsay(void);
void klatt_newsay(void);
void klatt_newsay_single(void);
void klatt_newsay_vocab(void);
void nvp_newsay(void);
void nvp_newsay_vocab_trigger(void);
void rsynth_newsay(void);
void rsynth_newsay_elm(void);
void rsynth_newsay_singlex(void);
void sam_retriggerTTS(void);
void sam_newsay_banks0(void);
void sam_newsay_param(void);
void sam_newsay_phon(void);
void sam_newsay_phonsing(void);
void sam_newsay_xy(void);
void simpleklatt_newsay(void);
void sp0256_newsay(void);
void sp0256_newsay1219(void);
void sp0256_newsaybend(void);
void sp0256_newsayvocabbankonea(void);
void sp0256_newsayvocabbanktwoa(void);
void sp0256_retriggerTTS(void);
void tms_newsay(void);
void tms_newsay_allphon(void);
void tms_newsay_lowbit(void);
void tms_newsay_raw5100(void);
void tms_newsay_raw5200(void);
void tms_newsay_raw5220(void);
void tms_newsay_specific5100(void);
void tms_newsay_specifica(void);
void tms_newsay_specificx(void);
void tms_retriggerTTS(void);
void votrax_newsay(void);
void votrax_newsay_bendr(void);
void votrax_newsay_sing(void);
void votrax_newsaygorfr(void);
void votrax_newsaywow_bendfilterr(void);
void votrax_newsaywowr(void);
void votrax_rawparam_newsay(void);
void votrax_retriggerTTS(void);
// (their set-up)
void sp0256_init(void);
void sp0256_initbend(void);
void votrax_init(void);
void tms_init(void);
void sam_init(void);
void digitalk_init(void);
void simpleklatt_init(void);
void nvp_init(void);
void klatt_init(void);
void parwave_init(void *globals);
void rsynth_init(long sr, float ms_per_frame);
extern char klatt_global[];     // (a struct of theirs; only its address here)

void worm_controls(void);
static int16_t compost_sample(void);
static void compost_trigger(void);
static void compost_trigger_frozen(void);
static void own_cores(int m);
static __attribute__((noinline)) void worm_render_now(int vid, const worm_params_t *p, bool trigger, float *out, int frames);
static __attribute__((noinline)) bool worm_silent_now(void);

typedef struct {
    const char *name;
    uint8_t extent;             // the last of the values X chooses from (xy modes)
    float ratio;                // its sample rate, of 32 kHz
    int16_t (*sample)(void);
    void (*newsay)(void);       // a trigger: from the start of the phrase or phoneme
    uint8_t xy;                 // 1: a trigger freezes the values, 2: it starts the phrase again
    uint8_t text;               // speaks the text
    float gain;                 // the modes about equally loud (their median over many settings)
    float max_speed;            // what the module can render in time (measured, README.md)
} worm_mode_t;

static const worm_mode_t modes[WORM_MODES] = {
    {"Speak&Spell", 0, 0.25f, tms_get_sample, tms_newsay, 0, 0, 2.4f, 4},
    {"S&S Low Bit", 0, 0.25f, tms_get_sample_lowbit, tms_newsay_lowbit, 0, 0, 1.3f, 4},
    {"S&S Sing", 0, 0.25f, tms_get_sample_sing, tms_newsay, 0, 0, 2.8f, 4},
    {"S&S Length", 0, 0.25f, tms_get_sample_bendlength, tms_newsay, 0, 0, 4.4f, 4},
    {"S&S Phoneme", 0, 0.25f, tms_get_sample_allphon, tms_newsay_allphon, 0, 0, 4.0f, 4},
    {"S&S Phon Sing", 0, 0.25f, tms_get_sample_allphon_sing, tms_newsay_allphon, 0, 0, 3.7f, 4},
    {"S&S Text", 0, 0.25f, tms_get_sample_TTS, tms_retriggerTTS, 0, 1, 2.2f, 4},
    {"S&S Raw 5100", 10, 0.25f, tms_get_sample_raw5100, tms_newsay_raw5100, 2, 0, 6.0f, 4},
    {"S&S Raw 5200", 10, 0.25f, tms_get_sample_raw5200, tms_newsay_raw5200, 2, 0, 6.0f, 4},
    {"S&S Raw 5220", 10, 0.25f, tms_get_sample_raw5220, tms_newsay_raw5220, 2, 0, 4.3f, 4},
    {"S&S Bend 5100", 11, 0.25f, tms_get_sample_bend5100w, tms_newsay_specific5100, 2, 0, 1.6f, 4},
    {"S&S Bend 5200", 11, 0.25f, tms_get_sample_bend5200a, tms_newsay_specifica, 2, 0, 1.8f, 4},
    {"S&S Bend Words", 11, 0.25f, tms_get_sample_bend5200x, tms_newsay_specificx, 2, 0, 1.6f, 4},
    {"S&S Pitch 5100", 31, 0.25f, tms_get_sample_5100pitchtablew, tms_newsay_specific5100, 2, 0, 1.8f, 4},
    {"S&S Pitch 5200", 63, 0.25f, tms_get_sample_5200pitchtablea, tms_newsay_specifica, 2, 0, 6.0f, 4},
    {"S&S Pitch Wrds", 63, 0.25f, tms_get_sample_5200pitchtablex, tms_newsay_specificx, 2, 0, 3.1f, 4},
    {"S&S Coef 5100", 167, 0.25f, tms_get_sample_5100ktablew, tms_newsay_specific5100, 2, 0, 1.2f, 4},
    {"S&S Coef 5200", 167, 0.25f, tms_get_sample_5200ktablea, tms_newsay_specifica, 2, 0, 1.6f, 4},
    {"S&S C+P 5100", 199, 0.25f, tms_get_sample_5100kandpitchtablew, tms_newsay_specific5100, 2, 0, 2.1f, 4},
    {"S&S C+P 5200", 231, 0.25f, tms_get_sample_5200kandpitchtablea, tms_newsay_specifica, 2, 0, 6.0f, 4},
    {"S&S C+P Words", 231, 0.25f, tms_get_sample_5200kandpitchtablex, tms_newsay_specificx, 2, 0, 4.2f, 4},
    {"Intelli Phon", 0, 0.3125f, sp0256_get_sample, sp0256_newsay, 0, 0, 4.2f, 4},
    {"Intelli Sing", 0, 0.3125f, sp0256_get_sample_sing, sp0256_newsay, 0, 0, 3.9f, 4},
    {"Intelli Text", 0, 0.3125f, sp0256_get_sampleTTS, sp0256_retriggerTTS, 0, 1, 1.4f, 4},
    {"Intelli Bank 1", 0, 0.3125f, sp0256_get_samplevocabbankone, sp0256_newsayvocabbankonea, 0, 0, 2.2f, 4},
    {"Intelli Bank 2", 0, 0.3125f, sp0256_get_samplevocabbanktwo, sp0256_newsayvocabbanktwoa, 0, 0, 2.3f, 4},
    {"Intelli Words", 0, 0.3125f, sp0256_get_sample1219, sp0256_newsay1219, 0, 0, 1.8f, 4},
    {"Intelli Bend", 14, 0.3125f, sp0256_get_samplebend, sp0256_newsaybend, 1, 0, 6.0f, 4},
    {"Votrax Phon", 0, 0.8f, votrax_get_sample, votrax_newsay, 0, 0, 3.3f, 4},
    {"Votrax Text", 0, 1.25f, votrax_get_sampleTTS, votrax_retriggerTTS, 0, 1, 2.3f, 3},
    {"Votrax Gorf", 0, 1.25f, votrax_get_samplegorf, votrax_newsaygorfr, 0, 0, 2.2f, 3},
    {"Votrax Wow", 0, 1.25f, votrax_get_samplewow, votrax_newsaywowr, 0, 0, 2.2f, 3},
    {"Votrax Filter", 0, 1.25f, votrax_get_samplewow_bendfilter, votrax_newsaywow_bendfilterr, 0, 0, 2.3f, 3},
    {"Votrax Bend", 8, 1.25f, votrax_get_sample_bend, votrax_newsay_bendr, 2, 0, 3.5f, 3},
    {"Votrax Raw", 6, 1.25f, votrax_get_sample_rawparam, votrax_rawparam_newsay, 1, 0, 5.3f, 3},
    {"Votrax Sing", 0, 1.25f, votrax_get_sample_sing, votrax_newsay_sing, 0, 0, 3.3f, 3},
    {"SAM Bank 1", 0, 1.0f, sam_get_sample_banks0a, sam_newsay_banks0, 0, 0, 1.0f, 4},
    {"SAM Bank 2", 0, 1.0f, sam_get_sample_banks1a, sam_newsay_banks0, 0, 0, 1.0f, 4},
    {"SAM Text", 0, 1.0f, sam_get_sample_TTSa, sam_retriggerTTS, 0, 1, 1.4f, 4},
    {"SAM Text Spd", 0, 1.0f, sam_get_sample_TTSsa, sam_retriggerTTS, 0, 1, 1.4f, 4},
    {"SAM Phoneme", 0, 1.0f, sam_get_sample_phona, sam_newsay_phon, 0, 0, 0.9f, 4},
    {"SAM Phon Spd", 0, 1.0f, sam_get_sample_phonsa, sam_newsay_phon, 0, 0, 0.9f, 4},
    {"SAM Phon Sing", 0, 1.0f, sam_get_sample_phonsinga, sam_newsay_phonsing, 0, 0, 1.0f, 4},
    {"SAM Words", 0, 1.0f, sam_get_sample_xya, sam_newsay_xy, 0, 0, 1.1f, 4},
    {"SAM Raw", 3, 1.0f, sam_get_sample_parama, sam_newsay_param, 2, 0, 1.2f, 4},
    {"SAM Bend", 239, 1.0f, sam_get_sample_benda, sam_newsay_xy, 2, 0, 1.0f, 4},
    {"Digitalker", 0, 1.0f, digitalk_get_sample, digitalk_newsay, 0, 0, 0.9f, 2},
    {"Digi Sing", 0, 1.0f, digitalk_get_sample_sing, digitalk_newsay, 0, 0, 0.9f, 2},
    {"Digi Bend", 31, 1.0f, digitalk_get_sample_bendpitchvals, digitalk_newsay, 2, 0, 1.0f, 3.5f},
    {"Rsynth", 0, 0.25f, rsynth_get_sample, rsynth_newsay, 0, 0, 1.3f, 2},
    {"Rsynth List", 0, 0.25f, rsynth_get_sample_elm, rsynth_newsay_elm, 0, 0, 1.0f, 2},
    {"Rsynth Phon", 0, 0.25f, rsynth_get_sample_single, rsynth_newsay_singlex, 0, 0, 1.7f, 2},
    {"Rsynth Sing", 0, 0.25f, rsynth_get_sample_sing, rsynth_newsay, 0, 0, 1.3f, 2},
    {"Klatt List", 0, 1.0f, klatt_get_sample, klatt_newsay, 0, 0, 1.7f, 4},
    {"Klatt Phon", 0, 1.0f, klatt_get_sample_single, klatt_newsay_single, 0, 0, 4.6f, 4},
    {"Klatt Ph Sing", 0, 1.0f, klatt_get_sample_single_sing, klatt_newsay_single, 0, 0, 4.4f, 4},
    {"Klatt Words", 0, 1.0f, klatt_get_sample_vocab, klatt_newsay_vocab, 0, 0, 1.9f, 4},
    {"Klatt Wd Sing", 0, 1.0f, klatt_get_sample_vocab_sing, klatt_newsay_vocab, 0, 0, 1.8f, 4},
    {"Klatt Raw", 38, 0.5f, simpleklatt_get_sample, simpleklatt_newsay, 2, 0, 6.0f, 4},
    {"NVP Phoneme", 0, 0.5f, nvp_get_sample, nvp_newsay, 0, 0, 1.3f, 2},
    {"NVP Words", 0, 0.5f, nvp_get_sample_vocab, nvp_newsay_vocab_trigger, 0, 0, 1.2f, 2},
    {"NVP Sing", 0, 0.5f, nvp_get_sample_vocab_sing, nvp_newsay_vocab_trigger, 0, 0, 1.2f, 2},
    {"Compost", 0, 1.0f, compost_sample, compost_trigger, 0, 0, 1.3f, 4},
    {"Compost Frzn", 0, 1.0f, compost_sample, compost_trigger_frozen, 0, 0, 1.3f, 4},
};

#define WORM_RATE 32000.0f
#define OUT_RATE 44100.0f
#define LIMIT 32000
#define END_FADE 256             // frames (5.8 ms)
#define BLOCK 32                 // frames at one go
#define CORE_MOST 128            // the core's samples for them: 117 at 4 times and a ratio of 1.25, the two before
#define COMPOST (WORM_MODES - 2)

// what the cores read: X, Y and Z, reversed as the module's knobs were, and the bend values
float _selx, _sely, _selz;
char TTSinarray[WORM_TEXT + 1] = WORM_TEXT_DEFAULT;

static float ctl[3];            // X, Y and Z as set, reversed
static int mode = -1;
static float phase;             // between the last two samples of the core, 0..1
static int16_t last[2];
int worm_want;                  // samples of the core this block needs yet: it may make them at one go
static float offset;            // of what plays (the cores' levels are not centred)
static bool said, ended;        // the core starts its phrase again; Play: Once: fades, then silent until a trigger
static int fade;                // frames left of that
static bool frozen;             // xy 1: the values stand still
static float xy_at[2];          // xy modes: X and Y set a value when they are moved, not over
static bool xy_pending;         // an edited one; pending: once without that

// Compost: plays between two places in what was spoken before
#define HEARD WORM_HEARD
#define SHORTEST 320
static int16_t *heard;          // the voice's
static unsigned heard_at, compost_at;
static bool compost_writes;
static int compost_mode = -1;
static float compost_phase;
static int16_t compost_last[2];

void worm_controls(void)
{
    _selx = ctl[0];
    _sely = ctl[1];
    _selz = ctl[2];
}

void worm_said(void) { said = true; }       // (the cores call it)

static inline int16_t between(const int16_t *x, float at)
{
    const float y = x[0] + (x[1] - x[0]) * at;
    return y > LIMIT ? LIMIT : y < -LIMIT ? -LIMIT : (int16_t)y;
}

static int compost_choice(void)
{
    const int m = (int)((1.0f - ctl[2]) * WORM_MODES);
    return m < 0 ? 0 : m > COMPOST - 1 ? COMPOST - 1 : m;
}

static int16_t compost_sample(void)
{
    if (compost_writes)
    {
        const int m = compost_choice();
        worm_controls();
        _selz = 0.5f;
        own_cores(m);
        if (m != compost_mode) modes[compost_mode = m].newsay();
        heard[heard_at++ % HEARD] = between(compost_last, compost_phase);
        for (compost_phase += modes[m].ratio; compost_phase >= 1.0f; compost_phase -= 1.0f)
        {
            compost_last[0] = compost_last[1];
            compost_last[1] = modes[m].sample();
        }
        worm_controls();
    }
    // at least 10 ms: X and Y in the same place would be one sample, silence
    unsigned from = (1.0f - _selx) * (HEARD - 1), to = (1.0f - _sely) * (HEARD - 1);
    if (from <= to && to - from < SHORTEST)
    {
        if (from > HEARD - 1 - SHORTEST) from = HEARD - 1 - SHORTEST;
        to = from + SHORTEST;
    }
    else if (from > to && from - to < SHORTEST) from = to + SHORTEST < HEARD ? to + SHORTEST : HEARD - 1;
    if (from > to)
    {
        if (compost_at <= to || compost_at > from) compost_at = from;
    }
    else if (compost_at >= to || compost_at < from) compost_at = from;
    const int16_t y = heard[compost_at % HEARD];
    compost_at += from > to ? -1 : 1;
    return y;
}

static void compost_trigger(void)
{
    compost_writes = true;
    compost_mode = -1;
}

static void compost_trigger_frozen(void) { compost_writes = !compost_writes; }

// what X, Y and Z do in each mode (its modetable.org)
static const char knobs[WORM_MODES][4] = {
    "PBH", "PBH", "PBH", "LBH", "PLN", "PLN", "P--", "XVP", "XVP", "XVP", "XDH", "XDN",
    "XDN", "XDH", "XDN", "XDN", "XDH", "XDN", "XDH", "XDN", "XDN", "PLN", "PLN", "P--",
    "PLH", "PLH", "PLH", "XDH", "PLN", "P--", "PLH", "PLH", "PDH", "XDH", "XVP", "PLN",
    "PBH", "LBH", "P--", "L--", "PON", "LON", "PON", "PLH", "XVH", "XDH", "PLH", "PLH",
    "XDH", "PLH", "OLN", "PLN", "PLH", "OLN", "PLN", "PLN", "PLH", "PLH", "XVL", "PLN",
    "PLH", "PLH", "SEM", "SEM",
};

const char *worm_knob(int m, int k)
{
    if (m < 0 || m >= WORM_MODES || k < 0 || k > 2) return "";
    switch (knobs[m][k])
    {
    case 'P': return "Pitch";
    case 'L': return "Length";
    case 'B': return "Bank";
    case 'H': return "Phrase";
    case 'N': return "Phoneme";
    case 'O': return "Position";
    case 'X': return "Number";      // of the value that Y sets
    case 'V': return "Value";
    case 'D': return "Bend";
    case 'S': return "Start";
    case 'E': return "End";
    case 'M': return "Mode";
    default: return "";             // nothing
    }
}

bool worm_speaks_text(int m) { return m >= 0 && m < WORM_MODES && modes[m].text; }
int worm_values(int m) { return m >= 0 && m < WORM_MODES && modes[m].xy ? modes[m].extent + 1 : 0; }

static int value_at(int m, float reversed)
{
    const int i = (int)(reversed * (modes[m].extent + 4.0f));
    return modes[m].extent - (i > modes[m].extent ? modes[m].extent : i);
}

// Not where nothing ends (S&S Raw, Votrax Raw, Klatt Raw), a trigger does not start it again
// (Intelli Bend, Votrax Raw) or it is no phrase (Compost)
bool worm_plays_once(int m)
{
    return m >= 0 && m < COMPOST && modes[m].xy != 1 && !(m >= 7 && m <= 9) && m != 58;
}

int worm_value_at(int m, float x) { return worm_values(m) ? value_at(m, 1.0f - x) : 0; }

void worm_value_name(int m, int i, char *s, int size)
{
    static const char klatt[][5] = {"F0", "AV", "F1", "B1", "F2", "B2", "F3", "B3", "F4", "B4", "F5", "B5", "F6",
        "B6", "FNZ", "BNZ", "FNP", "BNP", "ASP", "Open", "Turb", "Tilt", "AF", "Skew", "A1", "B1P", "A2", "B2P",
        "A3", "B3P", "A4", "B4P", "A5", "B5P", "A6", "B6P", "ANP", "AB", "AVP"};
    static const char votrax[][7] = {"Pitch", "Voice", "F1", "F2", "F3", "F2 Q", "Fric.F", "Fric.", "Length"};
    static const char sam[][7] = {"Pitch", "Speed", "Mouth", "Throat"};
    s[0] = 0;
    if (i < 0 || i >= worm_values(m)) return;
    if (m <= 9)                             // S&S Raw
        i ? snprintf(s, size, "K%d", i) : snprintf(s, size, "Energy");
    else if (m <= 12)                       // S&S Bend
        i > 1 ? snprintf(s, size, "K%d", i - 1) : snprintf(s, size, "%s", i ? "Pitch" : "Energy");
    else if (m <= 20)                       // tables: pitches, the filter's coefficients
    {
        const int pitches = m == 13 || m == 18 ? 32 : m == 16 || m == 17 ? 0 : 64;
        if (i < pitches)
        {
            snprintf(s, size, "Pitch %d", i + 1);
            return;
        }
        static const uint8_t n[10] = {32, 32, 16, 16, 16, 16, 16, 8, 8, 8};
        int k = 0;
        for (i -= pitches; k < 9 && i >= n[k]; k++) i -= n[k];
        snprintf(s, size, "K%d %d", k + 1, i + 1);
    }
    else if (m == 27)                       // Intelli Bend
        i < 2 || i == 14 ? snprintf(s, size, "%s", i == 14 ? "Length" : i ? "Level" : "Pitch")
                         : snprintf(s, size, "%c%d", i & 1 ? 'F' : 'B', i / 2);
    else if (m == 33) snprintf(s, size, "%s", votrax[i]);
    else if (m == 34) snprintf(s, size, "%s", votrax[i + 1]);
    else if (m == 44) snprintf(s, size, "%s", sam[i]);
    else if (m == 45) snprintf(s, size, "F%d %d", i / 80 + 1, i % 80 + 1);
    else if (m == 58) snprintf(s, size, "%s", klatt[i]);
    else snprintf(s, size, "Pitch %d", i + 1);      // Digi Bend
}

static float value_of(int percent) { return percent == WORM_VALUE_DEFAULT ? 0.4f : 1.0f - percent * 0.01f; }

static __attribute__((noinline)) void worm_take_now(const worm_extras_t *e)
{
    const bool all = e->load != worm_extras[worm_now].load || e->mode != worm_extras[worm_now].mode;
    if (strcmp(e->text, worm_extras[worm_now].text) != 0) snprintf(TTSinarray, sizeof(TTSinarray), "%s", e->text);
    const int n = worm_values(mode);
    if (n && (all || e->mode == mode))
    {
        const bool edited = e->mode == mode;
        for (int i = 0; i < n; i++)
            if (all || e->value[i] != worm_extras[worm_now].value[i]) exy[i] = edited ? value_of(e->value[i]) : 0.4f;
        xy_pending = edited;
        if (!edited) xy_at[0] = -1.0f;
    }
    worm_extras[worm_now] = *e;
}

// Two voices: what fits at 4 times on the module with both the same (`wormbench`, 2026-12-23) but
// for these, Speak & Spell's 12 and 13 and Klatt's 54 to 58: at twice
IRAM_ATTR float worm_max_speed(int m, bool two)
{
    if (m < 0 || m >= WORM_MODES) return 1.0f;
    const bool heavy = m == 11 || m == 12 || (m >= 53 && m <= 57);
    return two && heavy ? 2.0f : modes[m].max_speed;
}

const char *worm_mode_name(int m) { return m >= 0 && m < WORM_MODES ? modes[m].name : ""; }

static int family_of(int m)
{
    static const uint8_t last_of[] = {20, 27, 35, 45, 48, 52, 57, 58, 61};      // each family's last mode
    int f = 0;
    while (m > last_of[f]) f++;
    return WORM_FAMILY_tms + f;
}

static void own_cores(int m) { if (m < COMPOST) worm_own(family_of(m)); }

// (the bench's: what two voices of this mode exchange, there and back; Compost's core is not fixed)
void worm_two_there_and_back(int m)
{
    for (int v = 0; v < 2; v++)
    {
        worm_be(v);
        own_cores(m);
    }
}

void worm_init(void)
{
    heard = worm_heard[0];
    worm_each_init();
    worm_controls();
    sp0256_init();
    sp0256_initbend();
    votrax_init();
    tms_init();
    sam_init();
    digitalk_init();
    simpleklatt_init();
    simpleklatt_newsay();
    nvp_init();
    klatt_init();
    parwave_init(klatt_global);
    rsynth_init(8000, 10.0f);
    mode = -1;
    worm_two_init();
}

bool worm_silent(int vid)
{
    worm_be(vid);
    return worm_silent_now();
}

void worm_render(int vid, const worm_params_t *p, bool trigger, float *out, int frames)
{
    worm_be(vid);           // (not in worm_render_now: it changes this file's variables)
    for (; frames > 0; frames -= BLOCK, out += BLOCK, trigger = false)
        worm_render_now(vid, p, trigger, out, frames < BLOCK ? frames : BLOCK);
}

void worm_take(int vid, const worm_extras_t *e)
{
    worm_be(vid);
    worm_take_now(e);
}

// From silence: at the level the core starts at, not where the last phrase was cut off, and without what its sound left in
// the core's filters, which rang on into the new one
static void from_start(const worm_mode_t *m)
{
#ifndef NO_FRESH
    if (mode < COMPOST) worm_fresh(family_of(mode));
#endif
    m->newsay();
    // (the level it rests at is not heard either)
    worm_controls();
    last[0] = last[1] = m->sample();
    said = ended = false;
    offset = last[0] * (1.0f / 32768.0f);
}

static void worm_render_now(int vid, const worm_params_t *p, bool trigger, float *out, int frames)
{
    const float in[3] = {p->x, p->y, p->z};
    for (int i = 0; i < 3; i++)
        ctl[i] = 1.0f - (in[i] < 0.0f ? 0.0f : in[i] > 1.0f ? 1.0f : in[i]);
    worm_controls();
    worm_want = 1;
    const bool changed = p->mode != mode;
    mode = p->mode < 0 ? 0 : p->mode >= WORM_MODES ? WORM_MODES - 1 : p->mode;
    const worm_mode_t *m = &modes[mode];
    heard = worm_heard[vid];
    own_cores(mode);
    if (changed)
    {
        frozen = false;
        // (the values mean something else in each mode)
        const bool edited = worm_extras[worm_now].mode == mode;
        for (int i = 0; i < WORM_VALUES; i++)
            exy[i] = edited && i < worm_values(mode) ? value_of(worm_extras[worm_now].value[i]) : 0.4f;
        xy_pending = edited;
        xy_at[0] = -1.0f;
        // (nothing heard yet: the frozen one would stay silent)
        if (mode == WORM_MODES - 1)
        {
            compost_writes = heard_at < HEARD;
            compost_mode = -1;      // (another mode may have set its core up anew in between: it has no phrase then)
        }
        else from_start(m);
    }
    else if (trigger)
    {
        if (m->xy == 1) frozen = !frozen;
        else from_start(m);
    }
    if (m->xy && !frozen && (xy_pending || ctl[0] != xy_at[0] || ctl[1] != xy_at[1]))
    {
        if (!xy_pending) exy[value_at(mode, ctl[0])] = ctl[1];
        xy_pending = false;
        xy_at[0] = ctl[0];
        xy_at[1] = ctl[1];
    }

    const float speed = p->speed > m->max_speed ? m->max_speed : p->speed > 0.0f ? p->speed : 0.0f;
    const float step = speed * m->ratio * (WORM_RATE / OUT_RATE);
    const bool once = p->once && worm_plays_once(mode);
    if (!once) ended = false;
    if (!ended) said = false;
    if (ended && fade <= 0)
    {
        memset(out, 0, frames * sizeof(*out));
        return;
    }
    // Which of the core's samples each frame lies between; then these samples; then the frames, with nothing
    // called in between: this is a third of what a light mode takes
    float at[BLOCK];
    uint8_t before[BLOCK];
    int16_t core[CORE_MOST];
    int need = 0;
    float a = phase;
    for (int i = 0; i < frames; i++)
    {
        at[i] = a;
        before[i] = need;
        for (a += step; a >= 1.0f; a -= 1.0f) need++;
    }
    core[0] = last[0];
    core[1] = last[1];
    int have = 0, fades = ended ? 0 : frames;           // the frame from which on it fades
    if (!ended)
    {
        int16_t (*const sample)(void) = m->sample;
        worm_want = need;
        for (; have < need; have++)
        {
            const int16_t y = sample();
            if (once && said)
            {
                ended = true;        // (a phoneme ends at full level: it is held and faded out;
                fade = END_FADE;     // that sample is the next round's, which may start with a burst)
                for (fades = 0; fades < frames && before[fades] <= have; fades++) { }
                break;
            }
            core[2 + have] = y;
        }
    }
    for (; have < need; have++) core[2 + have] = core[1 + have];
    int stop = fades + fade - 1;                        // the frame where it has faded
    if (!ended || stop >= frames) stop = frames;

    const float gain = m->gain;
    const int last_frame = stop < frames ? stop : frames - 1;
    float off = offset;
    int16_t spoken[BLOCK];
    for (int i = 0; i <= last_frame; i++)
    {
        const int16_t *c = core + before[i];
        float f = c[0] + (c[1] - c[0]) * at[i];
        if (f > LIMIT) f = LIMIT;
        else if (f < -LIMIT) f = -LIMIT;
        const int y = (int)f;
        // its offset taken out (it would click with the envelope), the mode's gain, and what
        // is above 0.75 rounded off below 1
        const float v = y * (1.0f / 32768.0f);
        off += (v - off) * 0.0007f;
        const float w = (v - off) * gain, loud = fabsf(w);
        if (loud <= 0.75f) out[i] = w;
        else
        {
            const float over = (loud - 0.75f) * 4.0f, x = 0.75f + 0.25f * over / (1.0f + over);
            out[i] = w < 0.0f ? -x : x;
        }
        spoken[i] = y;
    }
    if (mode < COMPOST)
        for (int i = 0; i < stop; i++) heard[(heard_at + i) % HEARD] = spoken[i];
    if (mode < COMPOST) heard_at += stop;
    for (int i = fades; i <= last_frame; i++)
    {
        const float g = fade * (1.0f / END_FADE);
        out[i] *= g * g * (3.0f - 2.0f * g);
        if (--fade <= 0) memset(out + i, 0, (frames - i) * sizeof(*out));
    }
    offset = off;
    phase = stop < frames ? at[stop] : a;
    const int16_t *c = core + (stop < frames ? before[stop] : need);
    last[0] = c[0];
    last[1] = c[1];
}

static bool worm_silent_now(void) { return ended && fade <= 0; }
