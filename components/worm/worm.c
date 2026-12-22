// license:GPL-2.0+
// The WORM (Martin Howse, https://github.com/microresearch/WORM) as a voice engine: what its
// audio.c and samplerate.c do around the speech cores in third_party/, without the STM32.
// The mode table is audio.c's; Compost is written after it.
#include "worm.h"

#include <math.h>
#include <stdint.h>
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
void sam_newsay_TTS(void);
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

typedef struct {
    const char *name;
    uint8_t extent;             // the last of the values X chooses from (xy modes)
    float ratio;                // its sample rate, of 32 kHz
    int16_t (*sample)(void);
    void (*newsay)(void);       // a trigger: from the start of the phrase or phoneme
    uint8_t xy;                 // 1: a trigger freezes the values, 2: it starts the phrase again
    uint8_t text;               // speaks the text
} worm_mode_t;

static const worm_mode_t modes[WORM_MODES] = {
    {"Speak&Spell", 0, 0.25f, tms_get_sample, tms_newsay, 0, 0},
    {"S&S Low Bit", 0, 0.25f, tms_get_sample_lowbit, tms_newsay_lowbit, 0, 0},
    {"S&S Sing", 0, 0.25f, tms_get_sample_sing, tms_newsay, 0, 0},
    {"S&S Length", 0, 0.25f, tms_get_sample_bendlength, tms_newsay, 0, 0},
    {"S&S Phoneme", 0, 0.25f, tms_get_sample_allphon, tms_newsay_allphon, 0, 0},
    {"S&S Phon Sing", 0, 0.25f, tms_get_sample_allphon_sing, tms_newsay_allphon, 0, 0},
    {"S&S Text", 0, 0.25f, tms_get_sample_TTS, tms_retriggerTTS, 0, 1},
    {"S&S Raw 5100", 10, 0.25f, tms_get_sample_raw5100, tms_newsay_raw5100, 2, 0},
    {"S&S Raw 5200", 10, 0.25f, tms_get_sample_raw5200, tms_newsay_raw5200, 2, 0},
    {"S&S Raw 5220", 10, 0.25f, tms_get_sample_raw5220, tms_newsay_raw5220, 2, 0},
    {"S&S Bend 5100", 11, 0.25f, tms_get_sample_bend5100w, tms_newsay_specific5100, 2, 0},
    {"S&S Bend 5200", 11, 0.25f, tms_get_sample_bend5200a, tms_newsay_specifica, 2, 0},
    {"S&S Bend Words", 11, 0.25f, tms_get_sample_bend5200x, tms_newsay_specificx, 2, 0},
    {"S&S Pitch 5100", 31, 0.25f, tms_get_sample_5100pitchtablew, tms_newsay_specific5100, 2, 0},
    {"S&S Pitch 5200", 63, 0.25f, tms_get_sample_5200pitchtablea, tms_newsay_specifica, 2, 0},
    {"S&S Pitch Wrds", 63, 0.25f, tms_get_sample_5200pitchtablex, tms_newsay_specificx, 2, 0},
    {"S&S Coef 5100", 167, 0.25f, tms_get_sample_5100ktablew, tms_newsay_specific5100, 2, 0},
    {"S&S Coef 5200", 167, 0.25f, tms_get_sample_5200ktablea, tms_newsay_specifica, 2, 0},
    {"S&S C+P 5100", 199, 0.25f, tms_get_sample_5100kandpitchtablew, tms_newsay_specific5100, 2, 0},
    {"S&S C+P 5200", 231, 0.25f, tms_get_sample_5200kandpitchtablea, tms_newsay_specifica, 2, 0},
    {"S&S C+P Words", 231, 0.25f, tms_get_sample_5200kandpitchtablex, tms_newsay_specificx, 2, 0},
    {"Intelli Phon", 0, 0.3125f, sp0256_get_sample, sp0256_newsay, 0, 0},
    {"Intelli Sing", 0, 0.3125f, sp0256_get_sample_sing, sp0256_newsay, 0, 0},
    {"Intelli Text", 0, 0.3125f, sp0256_get_sampleTTS, sp0256_retriggerTTS, 0, 1},
    {"Intelli Bank 1", 0, 0.3125f, sp0256_get_samplevocabbankone, sp0256_newsayvocabbankonea, 0, 0},
    {"Intelli Bank 2", 0, 0.3125f, sp0256_get_samplevocabbanktwo, sp0256_newsayvocabbanktwoa, 0, 0},
    {"Intelli Words", 0, 0.3125f, sp0256_get_sample1219, sp0256_newsay1219, 0, 0},
    {"Intelli Bend", 14, 0.3125f, sp0256_get_samplebend, sp0256_newsaybend, 1, 0},
    {"Votrax Phon", 0, 0.8f, votrax_get_sample, votrax_newsay, 0, 0},
    {"Votrax Text", 0, 1.25f, votrax_get_sampleTTS, votrax_retriggerTTS, 0, 1},
    {"Votrax Gorf", 0, 1.25f, votrax_get_samplegorf, votrax_newsaygorfr, 0, 0},
    {"Votrax Wow", 0, 1.25f, votrax_get_samplewow, votrax_newsaywowr, 0, 0},
    {"Votrax Filter", 0, 1.25f, votrax_get_samplewow_bendfilter, votrax_newsaywow_bendfilterr, 0, 0},
    {"Votrax Bend", 8, 1.25f, votrax_get_sample_bend, votrax_newsay_bendr, 2, 0},
    {"Votrax Raw", 6, 1.25f, votrax_get_sample_rawparam, votrax_rawparam_newsay, 1, 0},
    {"Votrax Sing", 0, 1.25f, votrax_get_sample_sing, votrax_newsay_sing, 0, 0},
    {"SAM Bank 1", 0, 1.0f, sam_get_sample_banks0a, sam_newsay_banks0, 0, 0},
    {"SAM Bank 2", 0, 1.0f, sam_get_sample_banks1a, sam_newsay_banks0, 0, 0},
    {"SAM Text", 0, 1.0f, sam_get_sample_TTSa, sam_newsay_TTS, 0, 1},
    {"SAM Text Spd", 0, 1.0f, sam_get_sample_TTSsa, sam_newsay_TTS, 0, 1},
    {"SAM Phoneme", 0, 1.0f, sam_get_sample_phona, sam_newsay_phon, 0, 0},
    {"SAM Phon Spd", 0, 1.0f, sam_get_sample_phonsa, sam_newsay_phon, 0, 0},
    {"SAM Phon Sing", 0, 1.0f, sam_get_sample_phonsinga, sam_newsay_phonsing, 0, 0},
    {"SAM Words", 0, 1.0f, sam_get_sample_xya, sam_newsay_xy, 0, 0},
    {"SAM Raw", 3, 1.0f, sam_get_sample_parama, sam_newsay_param, 2, 0},
    {"SAM Bend", 239, 1.0f, sam_get_sample_benda, sam_newsay_xy, 2, 0},
    {"Digitalker", 0, 1.0f, digitalk_get_sample, digitalk_newsay, 0, 0},
    {"Digi Sing", 0, 1.0f, digitalk_get_sample_sing, digitalk_newsay, 0, 0},
    {"Digi Bend", 31, 1.0f, digitalk_get_sample_bendpitchvals, digitalk_newsay, 2, 0},
    {"Rsynth", 0, 0.25f, rsynth_get_sample, rsynth_newsay, 0, 0},
    {"Rsynth List", 0, 0.25f, rsynth_get_sample_elm, rsynth_newsay_elm, 0, 0},
    {"Rsynth Phon", 0, 0.25f, rsynth_get_sample_single, rsynth_newsay_singlex, 0, 0},
    {"Rsynth Sing", 0, 0.25f, rsynth_get_sample_sing, rsynth_newsay, 0, 0},
    {"Klatt List", 0, 1.0f, klatt_get_sample, klatt_newsay, 0, 0},
    {"Klatt Phon", 0, 1.0f, klatt_get_sample_single, klatt_newsay_single, 0, 0},
    {"Klatt Ph Sing", 0, 1.0f, klatt_get_sample_single_sing, klatt_newsay_single, 0, 0},
    {"Klatt Words", 0, 1.0f, klatt_get_sample_vocab, klatt_newsay_vocab, 0, 0},
    {"Klatt Wd Sing", 0, 1.0f, klatt_get_sample_vocab_sing, klatt_newsay_vocab, 0, 0},
    {"Klatt Raw", 38, 0.5f, simpleklatt_get_sample, simpleklatt_newsay, 2, 0},
    {"NVP Phoneme", 0, 0.5f, nvp_get_sample, nvp_newsay, 0, 0},
    {"NVP Words", 0, 0.5f, nvp_get_sample_vocab, nvp_newsay_vocab_trigger, 0, 0},
    {"NVP Sing", 0, 0.5f, nvp_get_sample_vocab_sing, nvp_newsay_vocab_trigger, 0, 0},
    {"Compost", 0, 1.0f, compost_sample, compost_trigger, 0, 0},
    {"Compost Frzn", 0, 1.0f, compost_sample, compost_trigger_frozen, 0, 0},
};

#define WORM_RATE 32000.0f
#define OUT_RATE 44100.0f
#define LIMIT 32000
#define COMPOST (WORM_MODES - 2)

// what the cores read: X, Y and Z, reversed as the module's knobs were, and the bend values
float _selx, _sely, _selz;
float exy[240];
char TTSinarray[17] = "worm speech worm";
// what main.c starts with, spoken by two list modes
uint8_t test_elm[51] = {44, 8, 0, 54, 16, 0, 20, 8, 0, 1, 6, 0, 1, 6, 0, 25, 12, 0, 2, 8, 0, 3, 1, 0, 4, 2, 0,
    53, 9, 0, 8, 8, 0, 9, 1, 0, 10, 4, 0, 46, 7, 0, 22, 8, 0, 1, 6, 0, 1, 6, 0};
uint8_t test_elm_rsynthy[108]={30, 4, 72, 4, 1, 6, 41, 8, 75, 16, 21, 8, 1, 6, 41, 8, 82, 6, 32, 4, 1, 6, 27, 12, 82, 6, 26, 10, 1, 6, 72, 4, 1, 6, 38, 8, 82, 6, 23, 8, 1, 6, 8, 6, 9, 1, 10, 2, 47, 6, 45, 6, 21, 8, 1, 6, 11, 8, 12, 1, 13, 1, 45, 6, 32, 4, 47, 6, 45, 6, 25, 11, 72, 4, 31, 12, 1, 6, 8, 6, 9, 1, 10, 2, 62, 9, 1, 6, 31, 12, 2, 8, 3, 1, 4, 2, 57, 7, 14, 8, 15, 1, 16, 4, 1, 6, 1, 6};

static float ctl[3];            // X, Y and Z as set, reversed
static int mode = -1;
static float phase;             // between the last two samples of the core, 0..1
static int16_t last[2];
static bool frozen;             // xy 1: the values stand still

// Compost: plays between two places in what was spoken before
#define HEARD 32768
static int16_t heard[HEARD];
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
        if (m != compost_mode) modes[compost_mode = m].newsay();
        heard[heard_at++ % HEARD] = between(compost_last, compost_phase);
        for (compost_phase += modes[m].ratio; compost_phase >= 1.0f; compost_phase -= 1.0f)
        {
            compost_last[0] = compost_last[1];
            compost_last[1] = modes[m].sample();
        }
        worm_controls();
    }
    const unsigned from = (1.0f - _selx) * (HEARD - 1), to = (1.0f - _sely) * (HEARD - 1);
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

const char *worm_mode_name(int m) { return m >= 0 && m < WORM_MODES ? modes[m].name : ""; }

void worm_init(void)
{
    worm_controls();
    for (int i = 0; i < 240; i++) exy[i] = 0.4f;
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
}

void worm_render(const worm_params_t *p, bool trigger, float *out, int frames)
{
    const float in[3] = {p->x, p->y, p->z};
    for (int i = 0; i < 3; i++)
        ctl[i] = 1.0f - (in[i] < 0.0f ? 0.0f : in[i] > 1.0f ? 1.0f : in[i]);
    worm_controls();
    const bool changed = p->mode != mode;
    mode = p->mode < 0 ? 0 : p->mode >= WORM_MODES ? WORM_MODES - 1 : p->mode;
    const worm_mode_t *m = &modes[mode];
    if (changed)
    {
        frozen = false;
        if (mode == WORM_MODES - 1) compost_writes = false;     // (the last one never starts by a trigger)
        else m->newsay();
    }
    else if (trigger)
    {
        if (m->xy == 1) frozen = !frozen;
        else m->newsay();
    }
    if (m->xy && !frozen)
    {
        const int i = (int)(ctl[0] * (m->extent + 4.0f));
        exy[m->extent - (i > m->extent ? m->extent : i)] = ctl[1];
    }

    const float step = p->speed * m->ratio * (WORM_RATE / OUT_RATE);
    for (int i = 0; i < frames; i++)
    {
        const int16_t y = between(last, phase);
        out[i] = y * (1.0f / 32768.0f);
        if (mode < COMPOST) heard[heard_at++ % HEARD] = y;
        for (phase += step; phase >= 1.0f; phase -= 1.0f)
        {
            worm_controls();         // (some cores change them)
            last[0] = last[1];
            last[1] = m->sample();
        }
    }
}
