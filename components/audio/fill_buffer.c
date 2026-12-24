#include "fill_buffer.h"
#include "esp_log.h"
#include <math.h>

// FatFS's fast seek on a file just opened: a table of its fragments (SZ_TBL: up to 127). Without
// room for all of them it is not used: seeking follows the file's clusters, slower but right
// (the table left in place, a seek behind its last fragment read past its end).
void fast_seek_on(audio_f_t *file)
{
    file->fil.cltbl = file->clmt;
    file->clmt[0] = SZ_TBL;
    const FRESULT fr = f_lseek(&file->fil, CREATE_LINKMAP);
    if (fr == FR_OK) return;
    file->fil.cltbl = NULL;
    ESP_LOGW("AUDIO", "%s: no fast seek (error %d, %lu table entries needed)", file->fname, (int)fr, (unsigned long)file->clmt[0]);
}

// A voice's card read. One failed read (FR_DISK_ERR, ...) leaves FatFS's error flag set on
// the file, so every later read of it failed too: the voice went silent until the module
// was restarted or another sound chosen (seen on the module, about once in 85 runs with
// both voices at speed 4). The file is reopened instead (its fast-seek table built again,
// as open_voice_file does), the position restored, and the read tried once more. Called
// holding the voice's file_mutex (or from open_voice_file, which holds it).
static FRESULT fb_read(audio_f_t *file, void *buf, UINT len, UINT *n)
{
    FSIZE_t pos = f_tell(&file->fil);
    FRESULT fr = f_read(&file->fil, buf, len, n);
    if (fr != FR_OK)
    {
        file->read_errors++;
        FRESULT first = fr;
        f_close(&file->fil);
        fr = f_open(&file->fil, file->fname, FA_READ);
        if (fr == FR_OK)
        {
            fast_seek_on(file);
            fr = f_lseek(&file->fil, pos);
            if (fr == FR_OK)
                fr = f_read(&file->fil, buf, len, n);
        }
        if (fr == FR_OK)
            file->reopens++;
        else
            *n = 0;
        ESP_LOGW("AUDIO", "Reading %s at %lu failed (error %d): %s", file->fname, (unsigned long)pos,
                 (int)first, fr == FR_OK ? "reopened, read again" : "reopening did not help");
    }
    file->last_fr = fr;
    file->last_n = *n;
    file->reads++;
    return fr;
}


void fill_audio_buffer(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file, SemaphoreHandle_t* mutex){
    // ESP_LOGE("Audio Buffer", "start sample: %ud, loop start: %ud, loop end: %d, rpos %ud", playback_engine->sample_start, playback_engine->loop_start, playback_engine->loop_end, file->fpos);
    if(mutex != NULL)
    {
        xSemaphoreTake(*mutex, portMAX_DELAY);
        playback_engine->play_mode(playback_engine, buffer, file);
        xSemaphoreGive(*mutex);
    }
    else
    {
        playback_engine->play_mode(playback_engine, buffer, file);
    }

    
}

void fill_buffer_one_shot(void* _playback_engine, void* _buffer, void* _file){
    UINT n = 0;
    voice_play_mode_t* playback_engine = (voice_play_mode_t*) _playback_engine;
    bool play_dir = playback_engine->is_playback_direction_forward;
    int samps_to_read = SD_BUF_SZ;
    audio_b_t* buffer = (audio_b_t*) _buffer;
    audio_f_t* file = (audio_f_t*) _file;
    
    if(play_dir){ // Playback is forward
        if(file->fpos >= playback_engine->loop_end){ // if file reached the end just load zeros to buffer
            memset(buffer->buf, 0, samps_to_read);
            n = samps_to_read;
        }
        else
        {
            // don't read past the end marker
            uint32_t remain = playback_engine->loop_end - file->fpos;
            if(remain < (uint32_t)samps_to_read) samps_to_read = remain;
            f_lseek(&(file->fil), file->fpos);
            fb_read(file, buffer->buf, samps_to_read, &n);
            file->fpos += n;
        }
    }
    else // Playback is backwards
    {
        if(file->fpos <= playback_engine->sample_start){ // if file reached the beginning just load zeros to buffer
            memset(buffer->buf, 0, samps_to_read);
            n = samps_to_read;
        }
        else{
            // read at most back to the start marker: fpos is unsigned, reading a full
            // buffer near the start used to wrap it around and replay the first 8 KB
            uint32_t remain = file->fpos - playback_engine->sample_start;
            if(remain < (uint32_t)samps_to_read) samps_to_read = remain;
            f_lseek(&(file->fil), file->fpos - samps_to_read);
            fb_read(file, buffer->buf, samps_to_read, &n);
            reverseBuffer32((n / 4), buffer->buf); // reverse buffer in place
            file->fpos -= n;
        }
    }

    //ESP_LOGE("TAG", "fpos: %ud, fsize: %d", file->fpos, file->fsize);

    buffer->rpos = 0;
    buffer->len = n; // amount of bytes read from buffer
}

// Ping-pong turns round wherever the loop ends, mostly while the sound rises or falls: a corner
// in the wave, heard as a tick (even at 18 of 32768 a step, in a pure tone). What the reversed
// sound lacks to go on as it was going is a sine, for a sine: one that starts at 0 with the
// slope that is missing. It is added after the turn and faded out within TURN_FADE frames (or
// half the loop, if that is shorter). Its pitch is that of the sound before the turn, so it is
// no louder than the sound; at a peak, where nothing is missing, it is nothing.
#define TURN_FADE 128

// the last frames of what a buffer plays: a turn may be the next one's first frame
static void keep_tail(voice_play_mode_t *pe, const void *buf, uint32_t bytes)
{
    const int n = bytes / 4 < TURN_TAIL ? bytes / 4 : TURN_TAIL;
    const int old = pe->tail_n < TURN_TAIL - n ? pe->tail_n : TURN_TAIL - n;
    memmove(pe->tail, pe->tail + pe->tail_n - old, old * 4);
    memcpy(pe->tail + old, (const uint8_t *)buf + (bytes / 4 - n) * 4, n * 4);
    pe->tail_n = old + n;
}

// a turn, before frame at of buf
static void turn_begins(voice_play_mode_t *pe, const int16_t (*buf)[2], int at, uint32_t loop_frames)
{
    const int n = at + pe->tail_n < TURN_TAIL ? at + pe->tail_n : TURN_TAIL;    // the frames to go by
    pe->turn_at = pe->turn_len = 0;
    if (n < 3 || loop_frames < 4) return;
    for (int c = 0; c < 2; c++)
    {
        float steps = 0, bends = 0;
        int last = 0, step = 0, before = 0;
        for (int i = at - n; i < at; i++)
        {
            const int x = i >= 0 ? buf[i][c] : pe->tail[pe->tail_n + i][c];
            const int d = x - last;
            if (i > at - n) steps += (float)d * d;
            if (i > at - n + 1) bends += (float)(d - step) * (d - step);
            last = x;
            before = step;
            step = d;
        }
        // for a sine of w radians a frame bends / steps is (2 sin(w / 2))^2
        float half = steps > 0 ? 0.5f * sqrtf(bends / steps) : 1.0f;
        half = half > 1.0f ? 1.0f : half < 1.0f / TURN_FADE ? 1.0f / TURN_FADE : half;
        pe->turn_w[c] = 2.0f * asinf(half);
        // the step it would have made next, had it gone on
        const float next = (2.0f - 4.0f * half * half) * step - before;
        pe->turn_amp[c] = next / half;
    }
    pe->turn_len = loop_frames / 2 < (uint32_t)pe->turn_fade ? (int)(loop_frames / 2) : pe->turn_fade;
}

// the next n frames after it
static void turn_round(voice_play_mode_t *pe, int16_t (*x)[2], int n)
{
    if (n > pe->turn_len - pe->turn_at) n = pe->turn_len - pe->turn_at;
    if (n <= 0) return;
    for (int c = 0; c < 2; c++)
    {
        const float w = pe->turn_w[c], turn = 2.0f * cosf(w);
        float now = pe->turn_amp[c] * sinf(w * (pe->turn_at + 0.5f));
        float before = pe->turn_amp[c] * sinf(w * (pe->turn_at - 0.5f));
        for (int i = 0; i < n; i++)
        {
            const float t = (float)(pe->turn_at + i) / pe->turn_len;
            const int y = x[i][c] + (int)lroundf(now * (1.0f - t * t * (3.0f - 2.0f * t)));
            const float next = turn * now - before;
            x[i][c] = y > INT16_MAX ? INT16_MAX : y < INT16_MIN ? INT16_MIN : y;
            before = now;
            now = next;
        }
    }
    pe->turn_at += n;
}

// Where the sound starts, and how much of it the first buffer plays before the file goes on
typedef struct { bool backward, loops; uint32_t at, len; } sound_start_t;

// (most: no more of it than that)
static sound_start_t sound_start(const voice_play_mode_t *pe, uint32_t most)
{
    sound_start_t s = {.backward = !pe->is_playback_direction_forward, .loops = pe->mode == LOOP || pe->mode == PIPO};
    // not past the end: a short slice would play what follows it, a short loop what is outside
    // it. Backwards the sound starts at loop_end and ends at its start (or its loop's)
    uint32_t from = s.backward && s.loops ? pe->loop_start : pe->sample_start, end = pe->loop_end;
    if (end < from) end = from;
    s.len = (end - from) < most ? (end - from) : most;
    s.at = s.backward ? end : from;
    return s;
}

// (one card read of it is enough to start with)
static bool holds_start(const audio_b_t *b, const sound_start_t *s)
{
    return b->held > 0 && b->held >= (s->len < SD_BUF_SZ ? s->len : SD_BUF_SZ) && b->held_at == s->at && b->held_backward == s->backward;
}

// The first buffer from the card, as it is in the file (its play position stays)
static void load_first(audio_b_t *b, audio_f_t *file, const sound_start_t *s)
{
    uint32_t len = SD_BUF_SZ;
    UINT n = 0;
    if (s->backward && s->at < len) len = s->at;
    b->held = 0;
    f_lseek(&(file->fil), s->backward ? s->at - len : s->at);
    if (fb_read(file, b->buf, len, &n) != FR_OK || (s->backward && n < len)) return;
    if (s->backward) reverseBuffer32(n / 4, b->buf);
    b->held_at = s->at;
    b->held_backward = s->backward;
    b->held = n;
}

// The sound's start again. The first buffer plays at once if it holds the start (cached: it is
// a slice's start); otherwise (Start was moved, by a CV for instance) the second one starts the
// sound, a card read later. True: the first buffer should be loaded again (refill_first_buf),
// best when there is time for it.
bool jump_to_start(voice_play_mode_t* playback_engine, audio_b_t* first_buffer,audio_b_t* second_buffer, audio_f_t* file, SemaphoreHandle_t* mutex, bool cached, uint32_t most){
    xSemaphoreTake(*mutex, portMAX_DELAY);
    const sound_start_t s = sound_start(playback_engine, cached ? SD_BUF_SZ : most);
    // (cached: the pointer is on the slice's start; held says what the voice's own buffer has)
    const bool ready = cached ? !s.backward : holds_start(first_buffer, &s);
    // a very short loop: less in the first buffer than the card may need for the second, a
    // gap just after the attack. The second buffer starts it as well
    const uint32_t have = cached || first_buffer->held > s.len ? s.len : first_buffer->held;
    const uint32_t len = ready && !(s.loops && s.len < SD_BUF_SZ / 4) ? have : 0;
    first_buffer->rpos = 0;
    first_buffer->len = len;
    file->fpos = s.backward ? s.at - len : s.at + len;
    playback_engine->turn_at = playback_engine->turn_len = playback_engine->tail_n = 0;
    keep_tail(playback_engine, first_buffer->buf, len);
    playback_engine->play_mode(playback_engine, second_buffer, file);
    xSemaphoreGive(*mutex);
    return !ready;
}

void refill_first_buf(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file, SemaphoreHandle_t* mutex){
    xSemaphoreTake(*mutex, portMAX_DELAY);
    const sound_start_t s = sound_start(playback_engine, SD_BUF_SZ);
    if (!holds_start(buffer, &s)) load_first(buffer, file, &s);
    xSemaphoreGive(*mutex);
}

// One card read more of the sound's start behind what the first buffer has of it, up to most bytes
// (the note that plays from it has its length already). True: there is still more to read
bool extend_first_buf(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file, SemaphoreHandle_t* mutex, uint32_t most){
    xSemaphoreTake(*mutex, portMAX_DELAY);
    const sound_start_t s = sound_start(playback_engine, most);
    bool more = false;
    if (holds_start(buffer, &s) && buffer->held < s.len)
    {
        const uint32_t left = s.len - buffer->held, len = left < SD_BUF_SZ ? left : SD_BUF_SZ;
        uint8_t *to = (uint8_t *)buffer->buf + buffer->held;
        UINT n = 0;
        f_lseek(&(file->fil), s.backward ? s.at - buffer->held - len : s.at + buffer->held);
        if (fb_read(file, to, len, &n) == FR_OK && n == len)
        {
            if (s.backward) reverseBuffer32(n / 4, (int32_t *)to);
            buffer->held += n;
            more = buffer->held < s.len;
        }
    }
    xSemaphoreGive(*mutex);
    return more;
}

void open_first_buf(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file){
    const sound_start_t s = sound_start(playback_engine, SD_BUF_SZ);
    load_first(buffer, file, &s);
    buffer->rpos = 0;
    buffer->len = buffer->held < s.len ? buffer->held : s.len;
    file->fpos = s.backward ? s.at - buffer->len : s.at + buffer->len;
    playback_engine->turn_at = playback_engine->turn_len = playback_engine->tail_n = 0;
    keep_tail(playback_engine, buffer->buf, buffer->len);
}


void init_play_mode(voice_play_mode_t* pm){
    pm->is_pipo_playback_forward = 0;
    pm->is_playback_direction_forward = 1;
    pm->loop_end = 0;
    pm->loop_start = 0;
    pm->sample_start = 0;
    pm->play_mode = &fill_buffer_one_shot;
    pm->phase = 0;
    pm->pitch_increment = 1.0f;
    pm->last_cummulated_sample = 0;
    pm->mode = SINGLE;
    pm->turn_fade = TURN_FADE;
    pm->turn_at = pm->turn_len = pm->tail_n = 0;
}


// Fills a buffer in the loop modes: the loop is walked piece by piece, each piece read from
// the card in its order and, when played backwards, reversed on its own. So the pieces join
// up whatever the loop's length and wherever the buffer ends (they used to be read in one
// go around the turn: a jump at most turns, and loops under one buffer played past their end).
// A loop that fits in the buffer more than once is read once and copied from then on: a very
// short one would otherwise be thousands of card reads.
static void fill_buffer_looped(voice_play_mode_t *pe, audio_b_t *buffer, audio_f_t *file, bool pipo)
{
    const uint32_t start = pe->loop_start;      // the audio task may move these meanwhile
    uint32_t end = pe->loop_end;
    if (end < start + 4) end = start + 4;       // (the audio task keeps at least one frame)
    const uint32_t round = (end - start) * (pipo ? 2 : 1);  // bytes until the loop repeats
    uint8_t *buf = buffer->buf;
    uint32_t pos = file->fpos, done = 0, from = UINT32_MAX; // from: where the loop itself begins in buf
    bool fwd = pipo ? pe->is_pipo_playback_forward : pe->is_playback_direction_forward;

    while (done < SD_BUF_SZ)
    {
        // at an end (or outside the loop, behind it): the other end, or turn round
        if (fwd ? pos >= end : pos <= start)
        {
            if (pipo)
            {
                fwd = !fwd;
                turn_begins(pe, (const int16_t (*)[2])buf, done / 4, (end - start) / 4);
            }
            pos = fwd ? start : end;
            if (from == UINT32_MAX) from = done;
        }
        uint32_t len = fwd ? end - pos : pos - start;
        if (len > SD_BUF_SZ - done) len = SD_BUF_SZ - done;
        if (from != UINT32_MAX && done - from >= round)
        {
            memcpy(buf + done, buf + done - round, len);    // (its turn rounded already)
            if (pe->turn_at < pe->turn_len) pe->turn_at += len / 4;
        }
        else
        {
            UINT n = 0;
            f_lseek(&(file->fil), fwd ? pos : pos - len);
            fb_read(file, buf + done, len, &n);
            if (n < len) break;                 // the card failed: what there is so far
            if (!fwd) reverseBuffer32(len / 4, (int32_t *)(buf + done));
            if (pipo) turn_round(pe, (int16_t (*)[2])(buf + done), len / 4);
        }
        done += len;
        pos = fwd ? pos + len : pos - len;
    }

    file->fpos = pos;
    if (pipo) pe->is_pipo_playback_forward = fwd;
    keep_tail(pe, buf, done);
    buffer->rpos = 0;
    buffer->len = done;
}

void fill_buffer_loop(void* _playback_engine, void* _buffer, void* _file){
    fill_buffer_looped(_playback_engine, _buffer, _file, false);
}

// ping-pong: the direction is is_pipo_playback_forward, which a change of the voice's
// direction turns round
void fill_buffer_pipo(void* _playback_engine, void* _buffer, void* _file){
    fill_buffer_looped(_playback_engine, _buffer, _file, true);
}
