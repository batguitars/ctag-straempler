/*
 * Simulator: the audio engine's hardware.
 *
 * - I2S: i2s_write() puts the engine's output into a ring buffer, which the sound card
 *   (SDL audio callback) or, without one, a real-time clock drains. i2s_write() blocks
 *   while the buffer is full, so the audio task runs at 44.1 kHz as on the module.
 * - ADC (initSpiPer): on the module the ULP coprocessor reads the 8 ADC channels and an
 *   interrupt queues them; here a task queues the simulated values every millisecond.
 * - Trigger inputs: gpio_get_level() on the trigger pins.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include <SDL.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "driver/i2s.h"
#include "driver/gpio.h"
#include "pin_defs.h"
#include "audio_sim.h"

static const char *TAG = "SIM-AUDIO";

#define SAMPLE_RATE 44100
#define RING_FRAMES 8192      /* power of two */
#define TARGET_FRAMES 2048    /* how far the engine may run ahead: ~46 ms */

static int32_t ring[RING_FRAMES][2];
static unsigned long long ring_wr, ring_rd;   /* frame counters */
static pthread_mutex_t ring_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ring_c = PTHREAD_COND_INITIALIZER;
static unsigned underruns;
static int started;
/* for the playback speed: when the first second had been played (device start-up excluded) */
static struct timespec mark_time;
static unsigned long long mark_frames;

static FILE *wav;
static unsigned long long wav_frames;

/* --audio-in: the WAV file's frames as the codec delivers them (24 bit left-justified in
 * int32), played in a loop; without one the input is silence */
static int32_t (*in_frames)[2];
static size_t in_count, in_pos;   /* in_pos: only the audio task (i2s_read) moves it */

/* ------------------------------------------------------------------ WAV recording */

static void put_le(uint8_t *p, uint32_t v, int n)
{
    for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void wav_header(FILE *f, unsigned long long frames)
{
    uint8_t h[44];
    uint32_t data = (uint32_t)(frames * 4);
    memcpy(h, "RIFF", 4); put_le(h + 4, 36 + data, 4); memcpy(h + 8, "WAVEfmt ", 8);
    put_le(h + 16, 16, 4); put_le(h + 20, 1, 2); put_le(h + 22, 2, 2);
    put_le(h + 24, SAMPLE_RATE, 4); put_le(h + 28, SAMPLE_RATE * 4, 4);
    put_le(h + 32, 4, 2); put_le(h + 34, 16, 2);
    memcpy(h + 36, "data", 4); put_le(h + 40, data, 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, sizeof(h), f);
    fseek(f, 0, SEEK_END);
}

/* ------------------------------------------------------------------ output */

/* takes up to n frames out of the ring; missing frames are silence */
static void ring_take(int32_t (*dst)[2], unsigned n)
{
    pthread_mutex_lock(&ring_m);
    unsigned avail = (unsigned)(ring_wr - ring_rd);
    unsigned k = avail < n ? avail : n;
    for (unsigned i = 0; i < k; i++) {
        memcpy(dst[i], ring[(ring_rd + i) & (RING_FRAMES - 1)], sizeof(dst[i]));
    }
    ring_rd += k;
    if (k < n && started) underruns++;
    if (!mark_frames && ring_rd >= SAMPLE_RATE) {
        clock_gettime(CLOCK_MONOTONIC, &mark_time);
        mark_frames = ring_rd;
    }
    pthread_cond_broadcast(&ring_c);
    pthread_mutex_unlock(&ring_m);
    if (k < n) memset(dst[k], 0, (n - k) * sizeof(dst[0]));
}

/* set when the sound card runs at another rate: converts 44.1 kHz to it */
static SDL_AudioStream *resampler;

static void sdl_callback(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    if (!resampler) {
        ring_take((int32_t(*)[2])stream, (unsigned)len / 8);
        return;
    }
    static int32_t chunk[256][2];
    while (SDL_AudioStreamAvailable(resampler) < len) {
        ring_take(chunk, 256);
        SDL_AudioStreamPut(resampler, chunk, sizeof(chunk));
    }
    SDL_AudioStreamGet(resampler, stream, len);
}

/* without a sound card: drain at the sample rate, every millisecond (44 or 45 frames), so
 * the audio task runs a block or two at a time, as on the module (I2S DMA: 4 x 32 frames).
 * A drain of 10 ms let it run 14 blocks back to back, faster than a voice's file reader
 * refills an 8 KB buffer at speed 8. */
static void *clock_thread(void *arg)
{
    (void)arg;
    static int32_t sink[64][2];
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    unsigned long long ms = 0, taken = 0;
    for (;;) {
        t.tv_nsec += 1000 * 1000;
        if (t.tv_nsec >= 1000000000L) { t.tv_nsec -= 1000000000L; t.tv_sec++; }
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {}
        ms++;
        unsigned long long due = ms * SAMPLE_RATE / 1000;
        while (taken < due) {           /* more than 64 after a late wake-up */
            unsigned n = due - taken < 64 ? (unsigned)(due - taken) : 64;
            ring_take(sink, n);
            taken += n;
        }
    }
    return NULL;
}

void sim_audio_start(int sdl_audio, const char *wav_path)
{
    if (wav_path) {
        wav = fopen(wav_path, "wb");
        if (wav) wav_header(wav, 0);
        else ESP_LOGE(TAG, "Cannot write %s", wav_path);
    }
    /* SDL 2 tries PulseAudio first; through PipeWire's PulseAudio server it can play slower
     * than real time (seen in a VM: 43 %), which slows the whole audio engine down. Prefer
     * the native backends; SDL_AUDIODRIVER in the environment still decides. */
    SDL_SetHintWithPriority(SDL_HINT_AUDIODRIVER, "pipewire,alsa,pulseaudio", SDL_HINT_DEFAULT);
    if (sdl_audio && SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        SDL_AudioSpec want = { 0 }, have;
        want.freq = SAMPLE_RATE;
        want.format = AUDIO_S32SYS;
        want.channels = 2;
        /* 2048 frames (46 ms): smaller device buffers made a VM's virtio sound card under
         * PipeWire overrun constantly, and the output then ran at 92 % speed */
        want.samples = 2048;
        want.callback = sdl_callback;
        /* Let the device keep its own rate and convert here: SDL's conversion inside the
         * device (44.1 kHz on a 48 kHz PipeWire server) played at 92 % speed. */
        SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
        if (dev && have.freq != SAMPLE_RATE) {
            resampler = SDL_NewAudioStream(AUDIO_S32SYS, 2, SAMPLE_RATE, AUDIO_S32SYS, 2, have.freq);
            if (!resampler) {
                ESP_LOGW(TAG, "Cannot convert to %d Hz: %s", have.freq, SDL_GetError());
                SDL_CloseAudioDevice(dev);
                dev = 0;
            }
        }
        if (dev) {
            ESP_LOGI(TAG, "Sound output: %s, %d Hz%s", SDL_GetCurrentAudioDriver(), have.freq,
                     resampler ? " (converted from 44.1 kHz)" : "");
            SDL_PauseAudioDevice(dev, 0);
            return;
        }
        ESP_LOGW(TAG, "No sound output (%s): running silently", SDL_GetError());
    } else if (sdl_audio) {
        ESP_LOGW(TAG, "No sound output (%s): running silently", SDL_GetError());
    }
    pthread_t th;
    pthread_create(&th, NULL, clock_thread, NULL);
    pthread_detach(th);
}

void sim_audio_stop(void)
{
    free(in_frames);
    in_frames = NULL;
    in_count = 0;
    pthread_mutex_lock(&ring_m);
    if (wav) {
        wav_header(wav, wav_frames);
        fclose(wav);
        wav = NULL;
        ESP_LOGI(TAG, "Recorded %.1f s of audio", wav_frames / (double)SAMPLE_RATE);
    }
    pthread_mutex_unlock(&ring_m);
}

void sim_audio_stats(unsigned long long *frames, unsigned *n_underruns, double *speed)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    pthread_mutex_lock(&ring_m);
    if (frames) *frames = ring_rd;
    if (n_underruns) *n_underruns = underruns;
    if (speed) {
        double secs = (now.tv_sec - mark_time.tv_sec) + (now.tv_nsec - mark_time.tv_nsec) * 1e-9;
        *speed = mark_frames && secs > 1.0 ? (ring_rd - mark_frames) / (double)SAMPLE_RATE / secs : 1.0;
    }
    pthread_mutex_unlock(&ring_m);
}

/* --loopback: the outputs patched into the inputs; i2s_read gets the last block written */
int sim_loopback;
static int32_t loop_last[64][2];
static unsigned loop_n;

esp_err_t i2s_write(i2s_port_t port, const void *src, size_t size, size_t *bytes_written, TickType_t ticks)
{
    (void)port; (void)ticks;
    const int32_t (*in)[2] = src;
    unsigned n = (unsigned)(size / 8);
    if (sim_loopback) {
        loop_n = n < 64 ? n : 64;
        memcpy(loop_last, in, loop_n * sizeof(loop_last[0]));
    }
    pthread_mutex_lock(&ring_m);
    while (ring_wr - ring_rd + n > TARGET_FRAMES) pthread_cond_wait(&ring_c, &ring_m);
    /* as on the ESP32, each pair holds the codec's right channel first (i2s_per.h) */
    for (unsigned i = 0; i < n; i++) {
        ring[(ring_wr + i) & (RING_FRAMES - 1)][0] = in[i][1];
        ring[(ring_wr + i) & (RING_FRAMES - 1)][1] = in[i][0];
    }
    ring_wr += n;
    started = 1;
    if (wav) {
        int16_t s[2 * 64];
        for (unsigned i = 0; i < n; i += 64) {
            unsigned k = n - i < 64 ? n - i : 64;
            for (unsigned j = 0; j < k; j++) {
                s[2 * j] = (int16_t)(in[i + j][1] >> 16);
                s[2 * j + 1] = (int16_t)(in[i + j][0] >> 16);
            }
            fwrite(s, 4, k, wav);
        }
        wav_frames += n;
    }
    pthread_mutex_unlock(&ring_m);
    if (bytes_written) *bytes_written = n * 8;
    return ESP_OK;
}

/* ------------------------------------------------------------------ input (codec ADC) */

static uint32_t get_le(const uint8_t *p, int n)
{
    uint32_t v = 0;
    for (int i = n - 1; i >= 0; i--) v = (v << 8) | p[i];
    return v;
}

int sim_audio_in_open(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "--audio-in %s: %s\n", path, strerror(errno)); return -1; }
    uint8_t h[12], ck[8];
    unsigned channels = 0, bits = 0, rate = 0, format = 0;
    long data_at = -1;
    uint32_t data_len = 0;
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        fprintf(stderr, "--audio-in %s: not a WAV file\n", path); fclose(f); return -1;
    }
    while (fread(ck, 1, 8, f) == 8) {      /* the chunks: "fmt " and "data" */
        uint32_t len = get_le(ck + 4, 4);
        long next = ftell(f) + (long)len + (len & 1);
        if (!memcmp(ck, "fmt ", 4) && len >= 16) {
            uint8_t fm[40] = {0};
            if (fread(fm, 1, len < sizeof(fm) ? len : sizeof(fm), f) < 16) break;
            format = get_le(fm, 2); channels = get_le(fm + 2, 2);
            rate = get_le(fm + 4, 4); bits = get_le(fm + 14, 2);
            if (format == 0xFFFE && len >= 26) format = get_le(fm + 24, 2);   /* EXTENSIBLE: the sub-format */
        } else if (!memcmp(ck, "data", 4)) {
            data_at = ftell(f); data_len = len;
            break;
        }
        fseek(f, next, SEEK_SET);
    }
    if (format != 1 || (bits != 16 && bits != 24 && bits != 32) || channels < 1 || channels > 2
        || data_at < 0) {
        fprintf(stderr, "--audio-in %s: needs PCM WAV, 16, 24 or 32 bit, mono or stereo "
                        "(format %u, %u bit, %u channels)\n", path, format, bits, channels);
        fclose(f); return -1;
    }
    if (rate != SAMPLE_RATE) {
        fprintf(stderr, "--audio-in %s: %u Hz; the codec runs at %d Hz, convert it first\n",
                path, rate, SAMPLE_RATE);
        fclose(f); return -1;
    }
    unsigned bps = bits / 8, frame = bps * channels;
    size_t n = data_len / frame;
    uint8_t *raw = malloc(n * frame + 1);
    in_frames = calloc(n ? n : 1, sizeof(*in_frames));
    if (!raw || !in_frames || fread(raw, frame, n, f) != n || n == 0) {
        fprintf(stderr, "--audio-in %s: cannot read the audio data\n", path);
        free(raw); free(in_frames); in_frames = NULL; fclose(f); return -1;
    }
    for (size_t i = 0; i < n; i++)
        for (unsigned c = 0; c < 2; c++) {
            const uint8_t *p = raw + i * frame + (channels == 2 ? c : 0) * bps;
            in_frames[i][c] = (int32_t)(get_le(p, (int)bps) << (32 - bits));
            if (bits == 32) in_frames[i][c] &= ~0xFF;   /* the codec has 24 bits */
        }
    free(raw);
    fclose(f);
    in_count = n;
    ESP_LOGI(TAG, "Audio input: %s, %u bit %s, %.2f s, in a loop", path, bits,
             channels == 2 ? "stereo" : "mono (both channels)", (double)n / SAMPLE_RATE);
    return 0;
}

esp_err_t i2s_read(i2s_port_t port, void *dest, size_t size, size_t *bytes_read, TickType_t ticks)
{
    (void)port; (void)ticks;
    int32_t (*out)[2] = dest;
    size_t n = size / sizeof(*out);
    if (sim_loopback) {
        memset(dest, 0, size);
        memcpy(dest, loop_last, (n < loop_n ? n : loop_n) * sizeof(*out));
    } else if (!in_count) memset(dest, 0, size);
    else for (size_t i = 0; i < n; i++) {
        out[i][0] = in_frames[in_pos][1];   /* right first, as on the ESP32 */
        out[i][1] = in_frames[in_pos][0];
        if (++in_pos == in_count) in_pos = 0;
    }
    if (bytes_read) *bytes_read = size;
    return ESP_OK;
}

void init_i2s(void) { }
QueueHandle_t i2sPerEvents(void) { return NULL; }   /* no events in the simulator */

/* ------------------------------------------------------------------ ADC: CV inputs and pots */

static const char *const cv_names[SIM_CV_CHANNELS] = {
    /* the pots (dsp_lib.c set_cutoff_values): filter cutoff and shift for each voice */
    "CV in 1", "CV in 2", "CV in 3", "CV in 4",
    "outer left pot: voice 0 filter", "inner right pot: voice 1 filter",
    "inner left pot: voice 0 filter shift", "outer right pot: voice 1 filter shift",
};
static atomic_int cv[SIM_CV_CHANNELS];

int sim_cv_default(int ch) { (void)ch; return 2048; }   /* CV 0 V, pots centred */
const char *sim_cv_name(int ch) { return ch >= 0 && ch < SIM_CV_CHANNELS ? cv_names[ch] : "?"; }

void sim_cv_set(int ch, int value)
{
    if (ch < 0 || ch >= SIM_CV_CHANNELS) return;
    cv[ch] = value < 0 ? 0 : value > SIM_CV_MAX ? SIM_CV_MAX : value;
}

int sim_cv_get(int ch) { return ch >= 0 && ch < SIM_CV_CHANNELS ? cv[ch] : 0; }

static __attribute__((constructor)) void cv_init(void)
{
    for (int i = 0; i < SIM_CV_CHANNELS; i++) cv[i] = sim_cv_default(i);
}

static void adc_task(void *arg)
{
    QueueHandle_t q = arg;
    for (;;) {
        uint16_t v[SIM_CV_CHANNELS];
        for (int i = 0; i < SIM_CV_CHANNELS; i++) v[i] = (uint16_t)cv[i];
        xQueueOverwrite(q, v);
        usleep(1000);
    }
}

/* no I2S peripheral here: the bits are only kept, to be read back */
static int sim_format_bits[6] = {1, 1, 1, 1, 0, 0};   /* as ESP-IDF v5.5 sets them */
void i2sPerSetFormatBits(const int bits[6])
{
    for (int i = 0; i < 6; i++) if (bits[i] >= 0) sim_format_bits[i] = bits[i] != 0;
}

void i2sPerGetFormatBits(int bits[6])
{
    for (int i = 0; i < 6; i++) bits[i] = sim_format_bits[i];
}

/* the codec has no registers here: the word is only logged */
int spiPerCodecWrite(uint16_t word)
{
    fprintf(stderr, "sim: codec word 0x%04x (register %d, data 0x%03x)\n", word, word >> 9, word & 0x1ff);
    return word ? 0 : -1;
}

int spiPerCodecSetup(void) { return 0; }

void initSpiPer(QueueHandle_t queue)
{
    xTaskCreate(adc_task, "sim_adc", 2048, queue, 10, NULL);
}

/* ------------------------------------------------------------------ trigger inputs */

static atomic_int trig[2];

void sim_trig_set(int n, int pressed)
{
    if (n >= 0 && n < 2) trig[n] = pressed != 0;
}

int sim_trig_get(int n) { return n >= 0 && n < 2 ? trig[n] : 0; }

/* the inputs are inverted on the board: a high gate reads 0 */
int gpio_get_level(gpio_num_t pin)
{
    if (pin == TRIG0_PIN) return !trig[0];
    if (pin == TRIG1_PIN) return !trig[1];
    return 1;
}
