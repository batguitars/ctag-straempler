#include "fill_buffer.h"
#include "esp_log.h"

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
            file->fil.cltbl = file->clmt;
            file->clmt[0] = SZ_TBL;
            f_lseek(&file->fil, CREATE_LINKMAP);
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

// Where the sound starts, and how much of it the first buffer plays before the file goes on
typedef struct { bool backward, loops; uint32_t at, len; } sound_start_t;

static sound_start_t sound_start(const voice_play_mode_t *pe)
{
    sound_start_t s = {.backward = !pe->is_playback_direction_forward, .loops = pe->mode == LOOP || pe->mode == PIPO};
    // not past the end: a short slice would play what follows it, a short loop what is outside
    // it. Backwards the sound starts at loop_end and ends at its start (or its loop's)
    uint32_t from = s.backward && s.loops ? pe->loop_start : pe->sample_start, end = pe->loop_end;
    if (end < from) end = from;
    s.len = (end - from) < SD_BUF_SZ ? (end - from) : SD_BUF_SZ;
    s.at = s.backward ? end : from;
    return s;
}

static bool holds_start(const audio_b_t *b, const sound_start_t *s)
{
    return b->held > 0 && b->held >= s->len && b->held_at == s->at && b->held_backward == s->backward;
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
bool jump_to_start(voice_play_mode_t* playback_engine, audio_b_t* first_buffer,audio_b_t* second_buffer, audio_f_t* file, SemaphoreHandle_t* mutex, bool cached){
    xSemaphoreTake(*mutex, portMAX_DELAY);
    const sound_start_t s = sound_start(playback_engine);
    const bool ready = (cached && !s.backward) || holds_start(first_buffer, &s);
    // a very short loop: less in the first buffer than the card may need for the second, a
    // gap just after the attack. The second buffer starts it as well
    const uint32_t len = ready && !(s.loops && s.len < SD_BUF_SZ / 4) ? s.len : 0;
    first_buffer->rpos = 0;
    first_buffer->len = len;
    file->fpos = s.backward ? s.at - len : s.at + len;
    playback_engine->play_mode(playback_engine, second_buffer, file);
    xSemaphoreGive(*mutex);
    return !ready;
}

void refill_first_buf(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file, SemaphoreHandle_t* mutex){
    xSemaphoreTake(*mutex, portMAX_DELAY);
    const sound_start_t s = sound_start(playback_engine);
    if (!holds_start(buffer, &s)) load_first(buffer, file, &s);
    xSemaphoreGive(*mutex);
}

void open_first_buf(voice_play_mode_t* playback_engine, audio_b_t* buffer, audio_f_t* file){
    const sound_start_t s = sound_start(playback_engine);
    load_first(buffer, file, &s);
    buffer->rpos = 0;
    buffer->len = buffer->held < s.len ? buffer->held : s.len;
    file->fpos = s.backward ? s.at - buffer->len : s.at + buffer->len;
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
            if (pipo) fwd = !fwd;
            pos = fwd ? start : end;
            if (from == UINT32_MAX) from = done;
        }
        uint32_t len = fwd ? end - pos : pos - start;
        if (len > SD_BUF_SZ - done) len = SD_BUF_SZ - done;
        if (from != UINT32_MAX && done - from >= round)
        {
            memcpy(buf + done, buf + done - round, len);
        }
        else
        {
            UINT n = 0;
            f_lseek(&(file->fil), fwd ? pos : pos - len);
            fb_read(file, buf + done, len, &n);
            if (n < len) break;                 // the card failed: what there is so far
            if (!fwd) reverseBuffer32(len / 4, (int32_t *)(buf + done));
        }
        done += len;
        pos = fwd ? pos + len : pos - len;
    }

    file->fpos = pos;
    if (pipo) pe->is_pipo_playback_forward = fwd;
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
